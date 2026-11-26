#pragma once
#include "solver/fit_solver.hpp"
#include <cuda_runtime.h>

// One complete warp owns one fit; lane 0 owns shared state.
namespace warp_fit {
constexpr unsigned mask = 0xffffffffu;
struct State {
    lm::FitOutcome out;
    lm::Result fit, saved;
    double initial[8], h[64], g[8], ch[64], cg[8], a[64], b[8];
    double scale[8], chain[8], candidate[8];
    double vertices[9][8], chi[9], centroid[8], reflected[8];
    int order[9];
    double mu, step, value, reflected_value;
    int polish, iteration;
    bool done, accepted, degenerate, choose;
};
__device__ inline bool leader() { return (threadIdx.x & 31) == 0; }
__device__ inline double reduce(double value) {
    for (int offset=16; offset; offset/=2)
        value += __shfl_down_sync(mask, value, offset);
    return __shfl_sync(mask, value, 0);
}

// Strided point accumulation followed by a 16,8,4,2,1 FP64 tree.
// The physical model, residuals and analytic Jacobian are the existing functions.
__device__ inline double objective(GpuModelType model, const GpuParamLayout& l,
    const double* p, const double* v, const double* y, int count,
    double* h=nullptr, double* g=nullptr) {

    double full[8], sums[45]={};
    lm::full(l,p,full);
    const int lane=threadIdx.x&31;
    for (int i=lane; i<count; i+=32) {
        double dj[8], derivative=0;
        const double predicted=lm::current(model,v[i],full,l.T,g?dj:nullptr,true);
        double r;
        if (l.objective==JfmObjective::LogLegacy) {
            r=lm::relativeLogResidual(predicted,y[i],true,true,g?dj:nullptr);
        } else {
            r=lm::statisticalResidual(predicted,y[i],lm::currentSigma(l,y[i],i),l,&derivative,true);
            if (g) for (int j=0;j<7;++j) dj[j]*=derivative;
        }
        sums[0]+=r*r;
        if (g) {
            int q=1+l.n_free;
            for (int j=0;j<l.n_free;++j) {
                const double a=dj[l.free_to_total[j]];
                sums[1+j]+=a*r;
                for (int k=0;k<=j;++k) sums[q++]+=a*dj[l.free_to_total[k]];
            }
        }
    }
    const double chi=reduce(sums[0]);
    if (g) {
        for (int j=0;j<l.n_free;++j) {
            const double x=reduce(sums[1+j]);
            if (leader()) g[j]=x;
        }
        int q=1+l.n_free;
        for (int j=0;j<l.n_free;++j) for (int k=0;k<=j;++k) {
            const double x=reduce(sums[q++]);
            if (leader()) h[j*8+k]=h[k*8+j]=x;
        }
    }
    __syncwarp(mask);
    return chi;

}

__device__ inline void lmFit(State& s, GpuModelType model, const GpuParamLayout& l,
    const double* initial, const double* v, const double* y, int count, int limit) {
    if (leader()) {
        s.fit=lm::Result{};
        for (int j=0;j<l.n_free;++j) { s.fit.p[j]=initial[j]; s.scale[j]=0; }
        s.mu=1e-3; s.polish=0;
    }
    __syncwarp(mask);
    double chi=objective(model,l,s.fit.p,v,y,count,s.h,s.g);
    if (leader()) { s.fit.chi=chi; if (!isfinite(chi)) s.fit.status=2; }
    __syncwarp(mask);
    if (!isfinite(chi)) return;
    for (int it=0;it<limit;++it) {
        if (leader()) {
            s.fit.iterations=it+1;
            s.fit.gradient=lm::gradient(l,s.fit.p,s.fit.chi,s.h,s.g);
            s.done=s.fit.gradient<=lm::gtol &&
                (s.fit.relative_change<=lm::ftol || s.fit.step<=lm::xtol) &&
                (s.fit.gradient<=1e-13 || ++s.polish>=8);
            if (s.done) s.fit.status=1;
            for (int j=0;j<l.n_free;++j) {
                const int k=l.free_to_total[j];
                s.chain[j]=(k==0 || k==2)?s.fit.p[j]+lm::logfloor(l,j):1;
                if (k==3 || k==5) s.chain[j]=-s.fit.p[j]*s.fit.p[j];
                const double norm=sqrt(fmax(s.h[j*8+j],1e-300))*fabs(s.chain[j]);
                s.scale[j]=fmax(s.scale[j],norm);
            }
            s.accepted=false;
        }
        __syncwarp(mask);
        if (s.done) break;
        for (int retry=0;retry<48;++retry) {
            if (leader()) {
                for (int j=0;j<l.n_free;++j) {
                    const bool active=lm::active(l,s.fit.p,s.g,j);
                    s.b[j]=active?0:-s.g[j]*s.chain[j]/s.scale[j];
                    for (int k=0;k<l.n_free;++k)
                        s.a[j*8+k]=active || lm::active(l,s.fit.p,s.g,k)?(j==k?1:0):
                            s.h[j*8+k]*s.chain[j]/s.scale[j]*s.chain[k]/s.scale[k]+(j==k?s.mu:0);
                }
                s.choose=lm::solve(s.a,s.b,l.n_free);
                if (!s.choose) s.mu*=2;
                s.step=0;
                if (s.choose) for (int j=0;j<l.n_free;++j) {
                    const double delta=s.b[j]/s.scale[j];
                    double p=s.fit.p[j]; const int k=l.free_to_total[j];
                    if (k==3 || k==5) {
                        const double q=1/p+delta;
                        p=q<=1/l.max_bounds[j]?l.max_bounds[j]:q>=1/l.min_bounds[j]?l.min_bounds[j]:1/q;
                    } else if (k==0 || k==2)
                        p=(p+lm::logfloor(l,j))*lm::mexp(fmin(fmax(delta,-4.),4.),true)-lm::logfloor(l,j);
                    else p+=delta;
                    s.candidate[j]=fmin(fmax(p,l.min_bounds[j]),l.max_bounds[j]);
                    const double norm=fmax(fabs(s.fit.p[j]),fmax(fabs(l.fixed_values[k]),1e-30));
                    s.step=fmax(s.step,fabs(s.candidate[j]-s.fit.p[j])/norm);
                }
            }
            __syncwarp(mask);
            const bool solved=s.choose;
            __syncwarp(mask);
            if (!solved) continue;
            chi=objective(model,l,s.candidate,v,y,count,s.ch,s.cg);
            if (leader()) {
                const double gradient=lm::gradient(l,s.candidate,chi,s.ch,s.cg);
                const bool polish=chi<=s.fit.chi*(1+2e-14) && gradient<s.fit.gradient;
                s.accepted=chi<s.fit.chi || polish;
                if (s.accepted) {
                    s.fit.relative_change=fabs(s.fit.chi-chi)/fmax(s.fit.chi,
                        l.objective==JfmObjective::LogLegacy?1e-300:double(l.dof));
                    s.fit.step=s.step;
                    for (int j=0;j<l.n_free;++j) s.fit.p[j]=s.candidate[j];
                } else if (s.fit.gradient<=1e-13 && s.step<=lm::xtol) {
                    s.fit.step=s.step; s.fit.relative_change=0; s.fit.status=1; s.done=true;
                } else s.mu*=2;
            }
            __syncwarp(mask);
            if (s.done) return;
            if (s.accepted) {
                chi=objective(model,l,s.fit.p,v,y,count,s.h,s.g);
                if (leader()) { s.fit.chi=chi; s.mu=fmax(s.mu/10,1e-15); }
                __syncwarp(mask);
                break;
            }
        }
        if (leader() && !s.accepted) {
            s.fit.status=s.fit.gradient<=lm::gtol &&
                (s.fit.relative_change<=lm::ftol || s.fit.step<=lm::xtol)?1:3;
        }
        __syncwarp(mask);
        const bool accepted=s.accepted;
        __syncwarp(mask);
        if (!accepted) break;
    }
    if (leader()) s.fit.gradient=lm::gradient(l,s.fit.p,s.fit.chi,s.h,s.g);
    __syncwarp(mask);
}

__device__ inline void simplex(State& s, GpuModelType model, const GpuParamLayout& l,
    const double* start, const double* v, const double* y, int count) {
    if (leader()) {
        for (int j=0;j<l.n_free;++j) s.candidate[j]=start[j];
        for (int k=0;k<=l.n_free;++k) {
            for (int j=0;j<l.n_free;++j) s.vertices[k][j]=s.candidate[j];
            if (k) {
                const int j=k-1;
                const double d=gpu3b_nm::simplexDelta_d_b(s.candidate[j],l.max_bounds[j]-l.min_bounds[j]);
                s.vertices[k][j]=s.candidate[j]+d>l.max_bounds[j]?s.candidate[j]-d:s.candidate[j]+d;
                gpu3b_nm::clipToBounds_d_b(l,s.vertices[k]);
            }
        }
    }
    __syncwarp(mask);
    for (int k=0;k<=l.n_free;++k) {
        const double chi=objective(model,l,s.vertices[k],v,y,count);
        if (leader()) s.chi[k]=chi;
    }
    __syncwarp(mask);
}

__device__ inline void nmFit(State& s, GpuModelType model, const GpuParamLayout& l,
    GpuNmConfig c, const double* v, const double* y, int count, uint64_t seed, int sample, double perturb) {
    if (leader()) {
        s.fit=lm::Result{};
        // Keep the exact multiplication order of the existing NM start.
        for (int j=0;j<l.n_free;++j) {
            const double start=l.fixed_values[l.free_to_total[j]];
            const double scale=fabs(start)>1e-300?fabs(start):fmax((l.max_bounds[j]-l.min_bounds[j])*1e-12,1e-15);
            const double centered=lm::unit(lm::mix(seed+uint64_t(sample)*0xD1B54A32D192ED03ULL+j))*2-1;
            s.initial[j]=fmin(fmax(start+centered*perturb*.01*scale,l.min_bounds[j]),l.max_bounds[j]);
        }
    }
    __syncwarp(mask);
    simplex(s,model,l,s.initial,v,y,count);
    int iteration=0;
    for (;iteration<c.max_iter;++iteration) {
        if (leader()) gpu3b_nm::sortOrder_d_b(s.chi,l.n_free+1,s.order);
        __syncwarp(mask);
        const int best=s.order[0],worst=s.order[l.n_free],second=s.order[l.n_free-1];
        if (iteration%25==0) {
            const double f=objective(model,l,s.vertices[best],v,y,count,s.h,s.g);
            if (leader()) {
                const double gn=lm::gradient(l,s.vertices[best],f,s.h,s.g);
                double span=0,size=0;
                for (int k=1;k<=l.n_free;++k) {
                    span=fmax(span,fabs(s.chi[s.order[k]]-f)/fmax(f,l.objective==JfmObjective::LogLegacy?1e-300:double(l.dof)));
                    for (int j=0;j<l.n_free;++j) {
                        const double scale=fmax(fabs(s.vertices[best][j]),fmax(fabs(l.fixed_values[l.free_to_total[j]]),1e-30));
                        size=fmax(size,fabs(s.vertices[s.order[k]][j]-s.vertices[best][j])/scale);
                    }
                }
                s.fit.gradient=gn; s.fit.relative_change=span; s.fit.step=size;
                if (gn<=lm::gtol && (span<=lm::ftol || size<=lm::xtol)) s.fit.status=1;
                else if (span<=lm::ftol && size<=lm::xtol) s.fit.status=4;
            }
            __syncwarp(mask);
            if (s.fit.status) break;
        }
        if (leader()) {
            double distance=0;
            for (int a=0;a<=l.n_free;++a) for (int b=a+1;b<=l.n_free;++b) {
                double d2=0;
                for (int j=0;j<l.n_free;++j) { const double d=s.vertices[a][j]-s.vertices[b][j]; d2+=d*d; }
                distance=fmax(distance,d2);
            }
            s.degenerate=sqrt(distance)<c.degenerate_tol;
            if (s.degenerate) for (int j=0;j<l.n_free;++j) s.initial[j]=s.vertices[best][j];
        }
        __syncwarp(mask);
        if (s.degenerate) { simplex(s,model,l,s.initial,v,y,count); continue; }
        if (leader()) {
            for (int j=0;j<l.n_free;++j) {
                s.centroid[j]=0;
                for (int k=0;k<=l.n_free;++k) if (k!=worst) s.centroid[j]+=s.vertices[k][j];
                s.centroid[j]/=l.n_free;
                s.reflected[j]=s.centroid[j]+c.alpha*(s.centroid[j]-s.vertices[worst][j]);
            }
            gpu3b_nm::clipToBounds_d_b(l,s.reflected);
        }
        __syncwarp(mask);
        const double fr=objective(model,l,s.reflected,v,y,count);
        // Snapshot branch decisions before lane 0 updates chi.
        const bool expand=fr<s.chi[best], reflect=fr<s.chi[second];
        __syncwarp(mask);
        if (expand) {
            if (leader()) {
                for (int j=0;j<l.n_free;++j) s.candidate[j]=s.centroid[j]+c.gamma*(s.reflected[j]-s.centroid[j]);
                gpu3b_nm::clipToBounds_d_b(l,s.candidate);
            }
            __syncwarp(mask);
            const double fe=objective(model,l,s.candidate,v,y,count);
            if (leader()) {
                for (int j=0;j<l.n_free;++j) s.vertices[worst][j]=fe<fr?s.candidate[j]:s.reflected[j];
                s.chi[worst]=fe<fr?fe:fr;
            }
        } else if (reflect) {
            if (leader()) {
                for (int j=0;j<l.n_free;++j) s.vertices[worst][j]=s.reflected[j];
                s.chi[worst]=fr;
            }
        } else {
            if (leader()) {
                for (int j=0;j<l.n_free;++j) s.candidate[j]=s.centroid[j]+c.rho*(s.vertices[worst][j]-s.centroid[j]);
                gpu3b_nm::clipToBounds_d_b(l,s.candidate);
            }
            __syncwarp(mask);
            const double fc=objective(model,l,s.candidate,v,y,count);
            const bool accept=fc<s.chi[worst];
            __syncwarp(mask);
            if (accept) {
                if (leader()) {
                    for (int j=0;j<l.n_free;++j) s.vertices[worst][j]=s.candidate[j];
                    s.chi[worst]=fc;
                }
            } else for (int k=0;k<=l.n_free;++k) if (k!=best) {
                if (leader()) {
                    for (int j=0;j<l.n_free;++j) s.vertices[k][j]=s.vertices[best][j]+c.sigma_shrink*(s.vertices[k][j]-s.vertices[best][j]);
                    gpu3b_nm::clipToBounds_d_b(l,s.vertices[k]);
                }
                __syncwarp(mask);
                const double f=objective(model,l,s.vertices[k],v,y,count);
                if (leader()) s.chi[k]=f;
                __syncwarp(mask);
            }
        }
        __syncwarp(mask);
    }
    if (leader()) {
        gpu3b_nm::sortOrder_d_b(s.chi,l.n_free+1,s.order);
        for (int j=0;j<l.n_free;++j) s.fit.p[j]=s.vertices[s.order[0]][j];
        s.fit.chi=s.chi[s.order[0]]; s.fit.iterations=iteration;
    }
    __syncwarp(mask);
    objective(model,l,s.fit.p,v,y,count,s.h,s.g);
    if (leader()) {
        s.fit.gradient=lm::gradient(l,s.fit.p,s.fit.chi,s.h,s.g);
        s.fit.relative_change=0; s.fit.step=0;
        for (int k=1;k<=l.n_free;++k) {
            s.fit.relative_change=fmax(s.fit.relative_change,fabs(s.chi[s.order[k]]-s.fit.chi)/fmax(s.fit.chi,1e-300));
            for (int j=0;j<l.n_free;++j) {
                const double scale=fmax(fabs(s.fit.p[j]),fmax(fabs(l.fixed_values[l.free_to_total[j]]),1e-30));
                s.fit.step=fmax(s.fit.step,fabs(s.vertices[s.order[k]][j]-s.fit.p[j])/scale);
            }
        }
        if (!isfinite(s.fit.chi)) s.fit.status=2;
    }
    __syncwarp(mask);
}

__device__ inline void fit(State& s, GpuModelType model, const GpuParamLayout& l,
    GpuNmConfig c, const double* v, const double* y, int count, uint64_t seed, int sample,
    double perturb, bool useLm) {
    if (leader()) { s.out=lm::FitOutcome{}; lm::start(l,seed,sample,perturb,s.initial); }
    __syncwarp(mask);
    if (!l.n_free) {
        const double chi=objective(model,l,s.initial,v,y,count);
        if (leader()) { s.out.result.chi=chi; s.out.result.status=isfinite(chi)?1:2; }
        __syncwarp(mask); return;
    }
    if (useLm) {
        lmFit(s,model,l,s.initial,v,y,count,min(c.max_iter,300));
        if (leader()) { s.out.result=s.fit; s.out.lm_status=s.fit.status; }
        __syncwarp(mask);
    }
    if (!useLm || s.out.result.status!=1) {
        if (leader()) s.out.fallback=useLm;
        __syncwarp(mask);
        nmFit(s,model,l,c,v,y,count,seed,sample,perturb);
        if (leader()) {
            s.saved=s.fit; s.iteration=useLm?s.out.result.iterations:0;
            if (!useLm || s.fit.chi<=s.out.result.chi) s.out.result=s.fit;
        }
        __syncwarp(mask);
        if (useLm && isfinite(s.saved.chi)) {
            lmFit(s,model,l,s.saved.p,v,y,count,min(c.max_iter,300));
            if (leader()) {
                if (s.fit.chi<=s.out.result.chi) s.out.result=s.fit;
                s.out.result.iterations=s.iteration+s.saved.iterations+s.fit.iterations;
            }
        } else if (leader()) s.out.result.iterations+=s.iteration;
        __syncwarp(mask);
    }
    // Preserve the existing identifiability oracle; this serial tail is timed.
    if (leader()) s.out.flat=lm::flatDirections(model,l,s.out.result.p,v,y,count);
    __syncwarp(mask);
}
} // namespace warp_fit
