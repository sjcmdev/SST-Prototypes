#pragma once
#include "fit_solver.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <vector>

namespace lm {
// Host diagnostic for both CPU and CUDA point results; MC draws keep the original estimator.
enum class ParameterClass { Determined, OneSidedLimit, NotDeterminable, FitUnreliable };
struct ParameterDiagnostic {
    ParameterClass classification=ParameterClass::FitUnreliable;
    double relativeCrb=inf, lower=NAN, upper=NAN;
    bool profiled=false, lowerClosed=false, upperClosed=false;
};
struct Determinability {
    std::array<ParameterDiagnostic,8> parameters;
    double fisher[64]={}, singularValues[8]={}, directions[64]={};
    double screeningMilliseconds=0, profileMilliseconds=0, minimumProfileDelta=0;
    int profileSolves=0;
    bool lowerMinimum=false, profileFailed=false, supported=false;
};
constexpr double profileDelta95=3.841458820694124; // chi-square(1), pointwise 95%; pilot coverage is a separate gate.
inline bool profileStationary(const Result& result) {
    // At a nuisance bound, parameter motion can persist after chi-square has settled below the endpoint resolution.
    return result.status==1 || result.chi<=1e-12 || (result.gradient<=1e-6 && result.relative_change<=1e-12);
}

inline Determinability determinability(GpuModelType model, const GpuParamLayout& layout,
    const double* accepted, const double* v, const double* y, int count, double reference,
    JfmMinimumStatus minimum, int budget=2500, void (*checkpoint)(void*)=nullptr, void* context=nullptr) {
    Determinability out;
    const auto now=[] {return std::chrono::steady_clock::now();};
    const auto started=now();
    const int n=layout.n_free;
    if(count<=n || n<1 || n>7 || !isfinite(reference))return out;
    out.supported=layout.objective==JfmObjective::SignedSigma;
    double fullPoint[8];full(layout,accepted,fullPoint);
    double absoluteInformation[8]={};
    // One workspace for the actual window. One-sided Jacobi SVD avoids squaring the condition number.
    std::vector<double> x(static_cast<std::size_t>(count)*n);
    for(int i=0;i<count;++i) {
        double jac[8];const double predicted=current(model,v[i],fullPoint,layout.T,jac,true);
        const double sigma=currentSigma(layout,y[i],i);
        if(!isfinite(predicted) || !(sigma>0) || !isfinite(sigma)) {out.supported=false;return out;}
        for(int j=0;j<n;++j) {
            x[i*n+j]=jac[layout.free_to_total[j]]*accepted[j]/sigma;
            const double absoluteColumn=jac[layout.free_to_total[j]]/sigma;
            absoluteInformation[j]+=absoluteColumn*absoluteColumn;
            if(!isfinite(x[i*n+j])) {out.supported=false;return out;}
        }
    }
    for(int j=0;j<n;++j) {
        out.directions[j*8+j]=1;
        for(int k=0;k<n;++k)for(int i=0;i<count;++i)out.fisher[j*8+k]+=x[i*n+j]*x[i*n+k];
    }
    for(int sweep=0;sweep<80;++sweep) {
        bool changed=false;
        for(int j=0;j<n;++j)for(int k=j+1;k<n;++k) {
            double a=0,b=0,c=0;
            for(int i=0;i<count;++i) {a+=x[i*n+j]*x[i*n+j];b+=x[i*n+k]*x[i*n+k];c+=x[i*n+j]*x[i*n+k];}
            if(c==0 || std::abs(c)<=2e-15*std::sqrt(a)*std::sqrt(b))continue;
            const double tau=(b-a)/(2*c),t=std::copysign(1.,tau)/(std::abs(tau)+std::hypot(1.,tau));
            const double cs=1/std::sqrt(1+t*t),sn=cs*t;
            for(int i=0;i<count;++i) {const double u=x[i*n+j],w=x[i*n+k];x[i*n+j]=cs*u-sn*w;x[i*n+k]=sn*u+cs*w;}
            for(int i=0;i<n;++i) {const double u=out.directions[i*8+j],w=out.directions[i*8+k];out.directions[i*8+j]=cs*u-sn*w;out.directions[i*8+k]=sn*u+cs*w;}
            changed=true;
        }
        if(!changed)break;
    }
    for(int j=0;j<n;++j)for(int i=0;i<count;++i)out.singularValues[j]=std::hypot(out.singularValues[j],x[i*n+j]);
    // Sort weakest first; retain the full null space instead of a pseudoinverse CRB.
    for(int j=0;j<n;++j)for(int k=j+1;k<n;++k)if(out.singularValues[k]<out.singularValues[j]) {
        std::swap(out.singularValues[j],out.singularValues[k]);
        for(int i=0;i<n;++i)std::swap(out.directions[i*8+j],out.directions[i*8+k]);
    }
    for(int j=0;j<n;++j) {
        double variance=0;bool null=false;
        for(int k=0;k<n;++k) {
            const double component=out.directions[j*8+k],s=out.singularValues[k];
            if(s<=out.singularValues[n-1]*1e-14) {null|=std::abs(component)>1e-8;continue;}
            variance+=(component/s)*(component/s);
        }
        out.parameters[j].relativeCrb=null || accepted[j]==0 ? inf:std::sqrt(variance);
    }
    out.screeningMilliseconds=std::chrono::duration<double,std::milli>(now()-started).count();
    if(!out.supported || minimum!=JfmMinimumStatus::Passed)return out;
    const auto profileStarted=now();
    for(int j=0;j<n;++j) {
        auto& diagnostic=out.parameters[j];
        const int physical=layout.free_to_total[j];
        const bool conductance=physical==3 || physical==5;
        const double centre=conductance?1/accepted[j]:accepted[j];
        const double lo=conductance?0:layout.min_bounds[j];
        const double hi=conductance?1/layout.min_bounds[j]:layout.max_bounds[j];
        const double sd=std::abs(centre)*diagnostic.relativeCrb;
        const bool nearBound=centre-lo<=2*sd || hi-centre<=2*sd;
        if(diagnostic.relativeCrb<=.5 && !nearBound) {
            diagnostic.classification=ParameterClass::Determined;
            continue;
        }
        diagnostic.profiled=true;
        auto constrained=layout;constrained.n_free=0;
        for(int q=0;q<n;++q)if(q!=j) {
            const int z=constrained.n_free++;
            constrained.free_to_total[z]=layout.free_to_total[q];
            constrained.min_bounds[z]=layout.min_bounds[q];constrained.max_bounds[z]=layout.max_bounds[q];
        }
        constrained.dof=layout.dof+1;
        double nuisance[8]={};
        // Each side begins at the accepted minimum, then reuses its previous nuisance solution.
        for(int side=0;side<2;++side) {
            for(int q=0,z=0;q<n;++q)if(q!=j)nuisance[z++]=accepted[q];
            const double bound=side==0?lo:hi;
            const bool logarithmic=!conductance && centre>0 && lo>0 && hi/lo>100;
            const auto coordinate=[&](double value) {return logarithmic?std::log(value):value;};
            const auto physicalValue=[&](double value) {return logarithmic?std::exp(value):value;};
            const double start=coordinate(centre),end=coordinate(bound);
            const double zeroScale=centre==0 && absoluteInformation[j]>0 ? .5/std::sqrt(absoluteInformation[j]):0;
            double step=logarithmic?.25:std::max({std::abs(centre)*.25,isfinite(sd)?sd*.5:0.,zeroScale});
            if(absoluteInformation[j]==0)step=std::abs(end-start);
            if(!(step>0))step=std::max((hi-lo)*1e-6,1e-30);
            double inside=start,outside=start;
            bool closed=false,failed=false;
            const auto solveAt=[&](double value) {
                if(checkpoint)checkpoint(context);
                constrained.fixed_values[physical]=conductance?(value==0?inf:1/value):value;
                auto result=fit_variant(model,constrained,nuisance,v,y,count,budget);
                ++out.profileSolves;
                // Retry from the accepted minimum if continuation stalls or enters a different basin.
                if(!profileStationary(result)) {
                    double initial[8];for(int q=0,z=0;q<n;++q)if(q!=j)initial[z++]=accepted[q];
                    auto retry=fit_variant(model,constrained,initial,v,y,count,budget);
                    ++out.profileSolves;
                    if(retry.chi<result.chi || (profileStationary(retry) && retry.chi<=result.chi+1e-9*std::max(1.,std::abs(result.chi))))result=retry;
                }
                if(!profileStationary(result)) {
                    GpuNmConfig config;config.max_iter=budget;config.check_minimum=false;
                    auto recovery=fitSample(model,constrained,config,v,y,count,0,0,0,false,checkpoint,context);
                    ++out.profileSolves;
                    if(recovery.result.chi<=result.chi+1e-9*std::max(1.,std::abs(result.chi)))result=recovery.result;
                }
                if(isfinite(result.chi)) {
                    const double delta=result.chi-reference;
                    out.minimumProfileDelta=std::min(out.minimumProfileDelta,delta);
                    out.lowerMinimum|=delta < -1e-9*std::max(1.,std::abs(reference));
                }
                if(!profileStationary(result) || !isfinite(result.chi)) {failed=true;return inf;}
                std::copy_n(result.p,constrained.n_free,nuisance);
                return result.chi-reference;
            };
            // Finite search limits are never reported as a measured crossing.
            for(int scan=0;scan<96;++scan) {
                outside=side==0?std::max(end,start-step):std::min(end,start+step);
                const double delta=solveAt(outside==end?bound:physicalValue(outside));
                if(failed || out.lowerMinimum)break;
                if(delta>=profileDelta95) {closed=true;break;}
                inside=outside;
                if(outside==end)break;
                step*=2;
            }
            if(!closed && inside!=end && !out.lowerMinimum)failed=true;
            if(closed) {
                for(int refine=0;refine<12;++refine) {
                    const double middle=(inside+outside)/2;
                    const double delta=solveAt(physicalValue(middle));
                    if(failed || out.lowerMinimum)break;
                    if(delta>=profileDelta95)outside=middle;else inside=middle;
                }
                if(!failed) {
                    if(side==0) {diagnostic.lowerClosed=true;diagnostic.lower=physicalValue(outside);}
                    else {diagnostic.upperClosed=true;diagnostic.upper=physicalValue(outside);}
                }
            }
            out.profileFailed|=failed;
            if(failed || out.lowerMinimum)break;
        }
        diagnostic.classification=diagnostic.lowerClosed && diagnostic.upperClosed ? ParameterClass::Determined :
            diagnostic.lowerClosed || diagnostic.upperClosed ? ParameterClass::OneSidedLimit:ParameterClass::NotDeterminable;
        if(out.profileFailed || out.lowerMinimum)break;
    }
    // A lower constrained objective is evidence about the fit, never about identifiability.
    if(out.lowerMinimum || out.profileFailed)for(int j=0;j<n;++j)out.parameters[j].classification=ParameterClass::FitUnreliable;
    out.profileMilliseconds=std::chrono::duration<double,std::milli>(now()-profileStarted).count();
    return out;
}
}
