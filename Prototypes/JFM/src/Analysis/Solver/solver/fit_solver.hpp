#pragma once
#include "lm_policy425.hpp"
#include "nm_real.hpp"

namespace lm {
struct FitOutcome {
    Result result;
    int lm_status = -1;
    bool fallback = false;
    bool flat = false;
    int restartCount = 0;
    JfmMinimumStatus minimumStatus = JfmMinimumStatus::Unchecked;
};

// Local identifiability in relative physical coordinates: sigma_min/sigma_max <= 1e-8.
JFM_HD inline bool flatDirections(GpuModelType model, const GpuParamLayout& l,
    const double* p, const double* v, const double* y, int count) {
    if (l.n_free == 0) return false;
    double h[64], g[8], scale[8];
    if (!isfinite(objective(model, l, p, v, y, count, h, g, true, true))) return false;
    for (int j = 0; j < l.n_free; ++j) {
        const int k = l.free_to_total[j];
        const double nominal = fabs(l.fixed_values[k]);
        scale[j] = fmax(fabs(p[j]), fmax(nominal*1e-12, 1e-30));
        if (k == 6) scale[j] = fmax(nominal, 1e-12);
        if (k == 2 && fabs(p[j]) < nominal*1e-6) scale[j] = nominal;
    }
    for (int j = 0; j < l.n_free; ++j)
        for (int k = 0; k < l.n_free; ++k) h[j*8+k] *= scale[j]*scale[k];
    // Symmetric Jacobi diagonalization of Jrel'Jrel (at most seven columns).
    for (int sweep = 0; sweep < 40; ++sweep)
        for (int j = 0; j < l.n_free; ++j)
            for (int k = j+1; k < l.n_free; ++k) {
                const double b = h[j*8+k];
                if (b == 0) continue;
                const double tau = (h[k*8+k]-h[j*8+j])/(2*b);
                const double t = copysign(1.0, tau)/(fabs(tau)+sqrt(1+tau*tau));
                const double c = 1/sqrt(1+t*t), s = t*c;
                h[j*8+j] -= t*b; h[k*8+k] += t*b; h[j*8+k] = h[k*8+j] = 0;
                for (int q = 0; q < l.n_free; ++q) if (q != j && q != k) {
                    const double a = h[q*8+j], d = h[q*8+k];
                    h[q*8+j] = h[j*8+q] = c*a-s*d;
                    h[q*8+k] = h[k*8+q] = s*a+c*d;
                }
            }
    double maximum = 0;
    for (int j = 0; j < l.n_free; ++j) maximum = fmax(maximum, h[j*8+j]);
    for (int j = 0; j < l.n_free; ++j) if (h[j*8+j] <= maximum*1e-16) return true;
    return false;
}

// Fixed recovery starts are versioned and consume no noise RNG draws.
JFM_HD inline double shuntScale(const GpuParamLayout& l, const double* v, const double* y, int count) {
    double amplitude=1e-30, voltage=1e-3;
    for(int i=0;i<count;++i) {
        if(isfinite(y[i])) amplitude=fmax(amplitude,fabs(y[i]+l.fixed_values[6]));
        if(v && isfinite(v[i])) voltage=fmax(voltage,fabs(v[i]));
    }
    return amplitude/mpow(voltage,fmax(1.,l.fixed_values[4]),true);
}

JFM_HD inline void recoveryStart(const GpuParamLayout& l, const double* y, int count,
    int restart, double* p, const double* v=nullptr) {
    constexpr int lhs[7][4] = {{0,2,1,3},{1,3,0,2},{2,0,3,1},{3,1,2,0},
        {0,3,2,1},{2,1,0,3},{1,0,3,2}};
    for (int j=0;j<l.n_free;++j) {
        const int k=l.free_to_total[j];
        double centre=fmin(fmax(l.fixed_values[k],l.min_bounds[j]),l.max_bounds[j]);
        double lo=l.min_bounds[j], hi=l.max_bounds[j], width=0;
        const bool local=restart<2;
        if (k==0 || k==2) {
            const double c=logfloor(l,j);
            centre=mlog(centre+c,true);lo=mlog(lo+c,true);hi=mlog(hi+c,true);
            width=k==0 ? mlog(local?10.:1e6,true) : mlog(local?2.:100.,true);
        } else if (k==3 || k==5) {
            centre=1/centre;lo=1/l.max_bounds[j];hi=1/l.min_bounds[j];
            width=(local?.25:4.)/fmax(fabs(l.fixed_values[k]),1e-30);
            // Cover disabled and overestimated branches independently of the prefit resistance.
            if(k==5 && !local) {
                const double scale=shuntScale(l,v,y,count);
                const double fraction=(lhs[k][restart-2]+.5)/4.;
                const double conductance=fmin(fmax(scale*mpow(10.,-6.+8.*fraction,true),lo),hi);
                p[j]=1/conductance;continue;
            }
        } else if (k==6) {
            double currentScale=fmax(fabs(l.fixed_values[6]),1e-30);
            for(int i=0;i<count;++i) if(isfinite(y[i])) currentScale=fmax(currentScale,fabs(y[i]));
            width=(local?.1:1.)*currentScale;
        } else width=local?.25:hi-lo;
        const double left=fmax(lo,centre-width), right=fmin(hi,centre+width);
        const double fraction=local ? (((k+restart)%2)==0?1.:0.) : (lhs[k][restart-2]+.5)/4.;
        double q=left+(right-left)*fraction;
        if (k==0 || k==2) q=mexp(q,true)-logfloor(l,j);
        else if (k==3 || k==5) q=1/q;
        p[j]=fmin(fmax(q,l.min_bounds[j]),l.max_bounds[j]);
    }
}

JFM_HD inline bool finiteResult(const Result& r, int n) {
    if (!isfinite(r.chi)) return false;
    for (int j=0;j<n;++j) if (!isfinite(r.p[j])) return false;
    return true;
}

JFM_HD inline void keepBetter(FitOutcome& out, const Result& candidate, int n) {
    const int work=out.result.iterations+candidate.iterations;
    // fitdiag4 polish gaps up to 5.9e-11: 1e-12 relative to chi-square covers roundoff, not a new basin.
    const double tolerance=1e-12*fmax(1.,fmax(fabs(out.result.chi),fabs(candidate.chi)));
    const bool tie=fabs(candidate.chi-out.result.chi)<=tolerance;
    if (finiteResult(candidate,n) && (!finiteResult(out.result,n)
        || (tie && candidate.status==1 && out.result.status!=1)
        || (candidate.chi<out.result.chi && !(tie && out.result.status==1 && candidate.status!=1))))
        out.result=candidate;
    out.result.iterations=work;
}

JFM_HD inline bool nonlinearShuntDisabled(const GpuParamLayout& l, const double* p) {
    bool alphaLower = false, shuntUpper = false;
    for (int j=0;j<l.n_free;++j) {
        if (l.free_to_total[j]==4) alphaLower = p[j]<=l.min_bounds[j]+fabs(l.min_bounds[j])*1e-12;
        if (l.free_to_total[j]==5) shuntUpper = p[j]>=l.max_bounds[j]-fabs(l.max_bounds[j])*1e-12;
    }
    return alphaLower && shuntUpper;
}

// Constrained nuisance solves test the weak shunt/alpha direction without truth-valued starts.
JFM_HD inline void checkMinimum(FitOutcome& out, GpuModelType model, const GpuParamLayout& l,
    GpuNmConfig config, const double* v, const double* y, int count,
    void (*checkpoint)(void*), void* context) {
    out.minimumStatus=JfmMinimumStatus::Failed;
    if(!finiteResult(out.result,l.n_free)) return;
    for(int pass=0;pass<2;++pass) {
        if(out.result.status!=1 && config.max_iter>=300)
            keepBetter(out,fit_variant(model,l,out.result.p,v,y,count,300),l.n_free);
        const double before=out.result.chi;
        bool collapsedDiode=false;
        for(int q=0;q<l.n_free;++q)if(l.free_to_total[q]==1)
            collapsedDiode=out.result.p[q]>=l.max_bounds[q]-fabs(l.max_bounds[q])*1e-12;
        for(int j=0;j<l.n_free;++j) {
            const int k=l.free_to_total[j];
            if(k!=1 && k!=3 && k!=4 && k!=5) continue;
            if(k==1 && !collapsedDiode)continue;
            const int probes=(k==3 || k==5)?1:k==1?5:3;
            for(int probe=0;probe<probes;++probe) {
#if !defined(__CUDA_ARCH__)
                if(checkpoint)checkpoint(context);
#endif
                auto constrained=l;
                double fullPoint[8];full(l,out.result.p,fullPoint);
                constrained.fixed_values[k]=(k==3 || k==5)?l.max_bounds[j]:l.min_bounds[j]+(l.max_bounds[j]-l.min_bounds[j])*probe/(probes-1.);
                if(k==5)constrained.fixed_values[4]=fullPoint[4];
                if(k==1)for(int q=0;q<l.n_free;++q) {
                    if(l.free_to_total[q]==5)constrained.fixed_values[5]=l.max_bounds[q];
                    if(l.free_to_total[q]==4)constrained.fixed_values[4]=(l.min_bounds[q]+l.max_bounds[q])/2;
                }
                constrained.n_free=0;
                double initial[8]={};
                for(int q=0;q<l.n_free;++q) if(q!=j && !(k==1 && (l.free_to_total[q]==4 || l.free_to_total[q]==5)) && !(k==5 && l.free_to_total[q]==4)) {
                    int z=constrained.n_free++;
                    constrained.free_to_total[z]=l.free_to_total[q];
                    constrained.min_bounds[z]=l.min_bounds[q];constrained.max_bounds[z]=l.max_bounds[q];
                    initial[z]=k==1?fmin(fmax(l.fixed_values[l.free_to_total[q]],l.min_bounds[q]),l.max_bounds[q]):out.result.p[q];
                }
                constrained.dof=l.dof+l.n_free-constrained.n_free;
                const int budget=k==1?300:100;
                auto candidate=fit_variant(model,constrained,initial,v,y,count,config.max_iter<budget?config.max_iter:budget);
                out.result.iterations+=candidate.iterations;
                if(!finiteResult(candidate,constrained.n_free) || candidate.chi>=out.result.chi-1e-9*fmax(1.,fabs(out.result.chi)))continue;
                full(constrained,candidate.p,fullPoint);
                for(int q=0;q<l.n_free;++q)initial[q]=fullPoint[l.free_to_total[q]];
                auto polished=fit_variant(model,l,initial,v,y,count,config.max_iter<300?config.max_iter:300);
                // Keep the constrained point too if the unconstrained polish fails.
                for(int q=0;q<l.n_free;++q)candidate.p[q]=initial[q];
                candidate.iterations=0;candidate.status=0;
                keepBetter(out,candidate,l.n_free);keepBetter(out,polished,l.n_free);
            }
        }
        if(out.result.chi>=before-1e-9*fmax(1.,fabs(before))) {
            double h[64],g[8];
            objective(model,l,out.result.p,v,y,count,h,g,true,true);
            out.result.gradient=gradient(l,out.result.p,out.result.chi,h,g);
            if(out.result.gradient<=gtol && (out.result.relative_change<=ftol || out.result.step<=xtol))out.result.status=1;
            out.minimumStatus=out.result.status==1?JfmMinimumStatus::Passed:JfmMinimumStatus::Failed;
            return;
        }
    }
}

JFM_HD inline FitOutcome finishSample(FitOutcome out, GpuModelType model, const GpuParamLayout& l,
    GpuNmConfig config, const double* v, const double* y, int count,
    uint64_t seed, int sample, double perturbPercent, bool useLm,
    void (*checkpoint)(void*) = nullptr, void* context = nullptr) {
    if (!useLm || out.result.status != 1) {
        out.fallback = useLm;
        auto nm = gpu3b_nm::fit(model, l, config, v, y, nullptr, nullptr, count, seed, perturbPercent, 0, sample, true);
        if (!useLm) out.result=nm;
        else keepBetter(out,nm,l.n_free);
        // NM and LM fallback share the same terminal stationarity refinement.
        if (isfinite(nm.chi)) {
            auto polish = fit_variant(model, l, nm.p, v, y, count, config.max_iter < 300 ? config.max_iter : 300);
            keepBetter(out,polish,l.n_free);
        }
    }
    // Keep the full recovery budget even if a local start revives the disabled branch.
    bool disabledShunt = nonlinearShuntDisabled(l, out.result.p);
    for(int j=0;j<l.n_free;++j) {
        if(l.free_to_total[j]==5)
            disabledShunt=disabledShunt || 1/out.result.p[j]<shuntScale(l,v,y,count)*1e-6;
        if(l.free_to_total[j]==4)
            disabledShunt=disabledShunt || out.result.p[j]>=l.max_bounds[j]-fabs(l.max_bounds[j])*1e-12;
    }
    if (l.n_free>0 && (out.result.status!=1 || disabledShunt) && config.recovery!=JfmRecovery::SingleStart) {
        const int limit=config.recovery==JfmRecovery::Local2V1?2:6;
        for (int restart=0;restart<limit;++restart) {
            if (restart==2 && out.result.status==1 && !disabledShunt) break;
#if !defined(__CUDA_ARCH__)
            if (checkpoint) checkpoint(context);
#endif
            double initial[8]={};recoveryStart(l,y,count,restart,initial,v);
            auto candidate=fit_variant(model,l,initial,v,y,count,config.max_iter<300?config.max_iter:300);
            ++out.restartCount;
            keepBetter(out,candidate,l.n_free);
        }
    }
    if(config.check_minimum)
        checkMinimum(out,model,l,config,v,y,count,checkpoint,context);
    // Only failed draws spend the longer warm budgets; deterministic probes and noise counters stay intact.
    if(config.check_minimum && out.minimumStatus==JfmMinimumStatus::Failed && config.max_iter>=300) {
        const int budgets[]={300,1500,2500};
        for(int budget : budgets) {
#if !defined(__CUDA_ARCH__)
            if(checkpoint)checkpoint(context);
#endif
            keepBetter(out,fit_variant(model,l,out.result.p,v,y,count,budget),l.n_free);
            checkMinimum(out,model,l,config,v,y,count,checkpoint,context);
            if(out.minimumStatus==JfmMinimumStatus::Passed)break;
        }
    }
    out.flat = flatDirections(model, l, out.result.p, v, y, count);
    return out;
}

JFM_HD inline FitOutcome fitSample(GpuModelType model, const GpuParamLayout& l,
    GpuNmConfig config, const double* v, const double* y, int count,
    uint64_t seed, int sample, double perturbPercent, bool useLm,
    void (*checkpoint)(void*) = nullptr, void* context = nullptr) {
    FitOutcome out;
    double initial[8]; start(l, seed, sample, perturbPercent, initial);
    if (l.n_free == 0) {
        out.result.chi = objective(model, l, initial, v, y, count, nullptr, nullptr, true, true);
        out.result.status = isfinite(out.result.chi) ? 1 : 2;
        out.minimumStatus=isfinite(out.result.chi)?JfmMinimumStatus::Passed:JfmMinimumStatus::Failed;
        return out;
    }
    if (useLm) {
        out.result = fit_variant(model, l, initial, v, y, count, config.max_iter < 300 ? config.max_iter : 300);
        out.lm_status = out.result.status;
    }
    return finishSample(out,model,l,config,v,y,count,seed,sample,perturbPercent,useLm,checkpoint,context);
}

inline const char* stopReason(int status, bool flat) {
    if (flat && status == 1) return "flat_direction";
    switch (status) {
    case 0: return "max_iter";
    case 1: return "converged";
    case 2: return "non_finite";
    case 3: return "damping_exhausted";
    case 4: return "stall";
    default: return "unknown";
    }
}
}
