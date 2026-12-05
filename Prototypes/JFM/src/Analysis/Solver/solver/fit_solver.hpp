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
JFM_HD inline void recoveryStart(const GpuParamLayout& l, const double* y, int count,
    int restart, double* p) {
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
        } else if (k==6) {
            double currentScale=fmax(fabs(l.fixed_values[6]),1e-30);
            for(int i=0;i<count;++i) if(isfinite(y[i])) currentScale=fmax(currentScale,fabs(y[i]));
            width=(local?.1:1.)*currentScale;
        } else width=local?.25:1.5;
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
    if (finiteResult(candidate,n) && (!finiteResult(out.result,n) || candidate.chi<out.result.chi))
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

JFM_HD inline FitOutcome finishSample(FitOutcome out, GpuModelType model, const GpuParamLayout& l,
    GpuNmConfig config, const double* v, const double* y, int count,
    uint64_t seed, int sample, double perturbPercent, bool useLm,
    void (*checkpoint)(void*) = nullptr, void* context = nullptr) {
    if (!useLm || out.result.status != 1) {
        out.fallback = useLm;
        auto nm = gpu3b_nm::fit(model, l, config, v, y, nullptr, nullptr, count, seed, perturbPercent, 0, sample, true);
        const int work = useLm ? out.result.iterations : 0;
        if (!useLm || nm.chi <= out.result.chi) out.result = nm;
        // NM and LM fallback share the same terminal stationarity refinement.
        if (isfinite(nm.chi)) {
            auto polish = fit_variant(model, l, nm.p, v, y, count, config.max_iter < 300 ? config.max_iter : 300);
            if (polish.chi <= out.result.chi) out.result = polish;
            out.result.iterations = work + nm.iterations + polish.iterations;
        } else out.result.iterations += work;
    }
    // Keep the full recovery budget even if a local start revives the disabled branch.
    const bool disabledShunt = nonlinearShuntDisabled(l, out.result.p);
    if (l.n_free>0 && (out.result.status!=1 || disabledShunt) && config.recovery!=JfmRecovery::SingleStart) {
        const int limit=config.recovery==JfmRecovery::Local2V1?2:6;
        for (int restart=0;restart<limit;++restart) {
            if (restart==2 && out.result.status==1 && !disabledShunt) break;
#if !defined(__CUDA_ARCH__)
            if (checkpoint) checkpoint(context);
#endif
            double initial[8]={};recoveryStart(l,y,count,restart,initial);
            auto candidate=fit_variant(model,l,initial,v,y,count,config.max_iter<300?config.max_iter:300);
            ++out.restartCount;
            keepBetter(out,candidate,l.n_free);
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
