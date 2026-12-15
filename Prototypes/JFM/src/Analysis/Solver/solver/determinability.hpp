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
    bool profiled=false, lowerClosed=false, upperClosed=false, physicalLower=false;
    bool nuisanceBoundary=false;
    std::array<double,2> interval68={NAN,NAN}, interval95={NAN,NAN};
    std::array<double,2> bound95={NAN,NAN}; // One-sided 95 % profile crossings (G/G2 for shunts); NaN = open side.
};
struct Determinability {
    std::array<ParameterDiagnostic,8> parameters;
    double fisher[64]={}, singularValues[8]={}, directions[64]={};
    double screeningMilliseconds=0, profileMilliseconds=0, minimumProfileDelta=0;
    int profileSolves=0, inconclusiveSides=0, boundBasinSolves=0; // boundBasinSolves: fitfix9 subset of profileSolves
    bool lowerMinimum=false, profileFailed=false, supported=false;
    // fitfix8: the lowest constrained solution seen (free coordinates, layout order) and how many times the wrapper
    // replaced the accepted point by a refit from it. point/pointChi/pointMinimum describe the point the result refers to.
    double lowerPoint[8]={}, lowerChi=inf;
    int adoptedLowerMinima=0;
    double point[8]={}, pointChi=NAN;
    JfmMinimumStatus pointMinimum=JfmMinimumStatus::Unchecked;
    FitOutcome pointOutcome; // Full outcome of the last adopted refit; meaningful only if adoptedLowerMinima>0.
};
// fitfix8: bounded number of times a lower profile minimum may replace the point fit (then class 3 stays).
constexpr int maxLowerMinimumAdoptions=3;
constexpr double profileDelta95=3.841458820694124; // Nominal chi-square(1) 95%; boundary coverage remains a separate gate.
// fitdiag4 cells4..7, pilotc1 seeds0..63: conservative null candidate, not independent certification.
constexpr double profileDelta99=6.6348966010212145;
// Minimum empirical coverage across the twelve fitted truth-null groups (64/cell); not a population guarantee.
constexpr double profileConfidence=61./64.;
inline bool profileStationary(const Result& result) {
    // At a nuisance bound, parameter motion can persist after chi-square has settled below the endpoint resolution.
    return result.status==1 || result.chi<=1e-12 || (result.gradient<=1e-6 && result.relative_change<=1e-12);
}

inline ParameterDiagnostic profileParameter(GpuModelType model, const GpuParamLayout& layout,
    const double* accepted, const double* v, const double* y, int count, double reference,
    int j, double relativeCrb, double absoluteInformation, double threshold, int budget,
    Determinability& out, void (*checkpoint)(void*), void* context) {
    const int n=layout.n_free, physical=layout.free_to_total[j];
    const bool conductance=physical==3 || physical==5;
    const double centre=conductance?1/accepted[j]:accepted[j];
    const double lo=conductance?0:layout.min_bounds[j];
    const double hi=conductance?1/layout.min_bounds[j]:layout.max_bounds[j];
    const double sd=std::abs(centre)*relativeCrb;
    ParameterDiagnostic diagnostic;diagnostic.relativeCrb=relativeCrb;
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
        const double zeroScale=centre==0 && absoluteInformation>0 ? .5/std::sqrt(absoluteInformation):0;
        // Start on the Fisher scale so twelve bisections also resolve tightly determined nuisance-coupled parameters.
        double step=logarithmic?(isfinite(relativeCrb) && relativeCrb>0?std::min(.25,relativeCrb*.5):.25):
            isfinite(sd) && sd>0?sd*.5:std::max(std::abs(centre)*.25,zeroScale);
        if(absoluteInformation==0)step=std::abs(end-start);
        if(!(step>0))step=std::max((hi-lo)*1e-6,1e-30);
        double inside=start,outside=start;
        bool closed=false,failed=false,inconclusive=false;
        const auto solveAt=[&](double value) {
            if(checkpoint)checkpoint(context);
            constrained.fixed_values[physical]=conductance?(value==0?inf:1/value):value;
            auto result=fit_variant(model,constrained,nuisance,v,y,count,budget);
            ++out.profileSolves;
            // A stationary continuation can enter a worse basin: verify every putative crossing from the accepted fit.
            if(!profileStationary(result) || result.chi-reference>=threshold) {
                double initial[8];for(int q=0,z=0;q<n;++q)if(q!=j)initial[z++]=accepted[q];
                auto retry=fit_variant(model,constrained,initial,v,y,count,budget);
                ++out.profileSolves;
                if(retry.chi<result.chi || (profileStationary(retry) && retry.chi<=result.chi+1e-9*std::max(1.,std::abs(result.chi))))result=retry;
            }
            // fitfix9: a profile is a min over nuisances; a continuation can miss the basin where a shunt conductance nuisance
            // sits at its lower bound (Rsh at max) (cell 98: equal chi2, G1 at bound vs interior). Also solve from that start, keep it only
            // if clearly lower. One extra solve per interior conductance nuisance (none when the accepted fit is already at the bound).
            // Only for putative crossings (chi above the threshold): below it the point is inside either way.
            if(result.chi-reference>=threshold)for(int q=0;q<n;++q) {
                const int tq=layout.free_to_total[q];
                if(q==j || (tq!=3 && tq!=5) || accepted[q]>=layout.max_bounds[q]*(1-1e-6))continue;
                double initial[8];for(int r=0,z=0;r<n;++r)if(r!=j)initial[z++]=accepted[r];
                initial[q<j?q:q-1]=layout.max_bounds[q]; // native Rsh at its upper bound = G at its lower bound
                const auto atBound=fit_variant(model,constrained,initial,v,y,count,budget);
                ++out.profileSolves;++out.boundBasinSolves;
                if(profileStationary(atBound) && atBound.chi<result.chi-1e-9*std::max(1.,std::abs(result.chi)))result=atBound;
            }
            if(!profileStationary(result)) {
                GpuNmConfig config;config.max_iter=budget;config.check_minimum=false;
                auto recovery=fitSample(model,constrained,config,v,y,count,0,0,0,false,checkpoint,context);
                ++out.profileSolves;
                if(recovery.result.chi<=result.chi+1e-9*std::max(1.,std::abs(result.chi)))result=recovery.result;
            }
            if(isfinite(result.chi)) {
                const double tolerance=1e-9*std::max(1.,std::abs(reference));
                double test=result.chi-reference;
                Result lowest=result;
                // fitfix8: the profile's G=0 end lies outside the point fit's feasible set (Rsh<=max bound), where chi is lower by ~3e-9
                // relative for any point sitting at that bound (T_4p_huge_Rsh: 46% of replicas wrongly class 3). A lower objective only
                // counts as a missed minimum if it survives at the feasible bound.
                if(conductance && value<1/layout.max_bounds[j] && test<-tolerance) {
                    constrained.fixed_values[physical]=layout.max_bounds[j];
                    double initial[8];for(int q=0,z=0;q<n;++q)if(q!=j)initial[z++]=accepted[q];
                    const auto bounded=fit_variant(model,constrained,initial,v,y,count,budget);
                    ++out.profileSolves;
                    if(isfinite(bounded.chi)) {test=bounded.chi-reference;lowest=bounded;}
                }
                out.minimumProfileDelta=std::min(out.minimumProfileDelta,test);
                if(test<-tolerance) {
                    out.lowerMinimum=true;
                    if(lowest.chi<out.lowerChi) {
                        out.lowerChi=lowest.chi;
                        const double fixedValue=conductance?(value<1/layout.max_bounds[j]?layout.max_bounds[j]:1/value):value;
                        for(int q=0,z=0;q<n;++q)
                            out.lowerPoint[q]=q==j?std::clamp(fixedValue,layout.min_bounds[j],layout.max_bounds[j])
                                :std::clamp(lowest.p[z++],layout.min_bounds[q],layout.max_bounds[q]);
                    }
                }
            }
            if(!isfinite(result.chi)) {failed=true;return inf;}
            // A non-stationary constrained solve still bounds the profile from above: below the threshold the point is inside.
            // Above it nothing is known, so that side stays open (never a measured crossing) instead of condemning the whole fit.
            if(!profileStationary(result) && result.chi-reference>=threshold) {inconclusive=true;return inf;}
            std::copy_n(result.p,constrained.n_free,nuisance);
            return result.chi-reference;
        };
        // Finite search limits are never reported as a measured crossing.
        for(int scan=0;scan<96;++scan) {
            outside=side==0?std::max(end,start-step):std::min(end,start+step);
            const double delta=solveAt(outside==end?bound:physicalValue(outside));
            if(failed || inconclusive || out.lowerMinimum)break;
            if(delta>=threshold) {closed=true;break;}
            inside=outside;
            if(outside==end)break;
            step*=2;
        }
        if(!closed && inside!=end && !inconclusive && !out.lowerMinimum)failed=true;
        if(closed) {
            for(int refine=0;refine<12;++refine) {
                const double middle=(inside+outside)/2;
                const double delta=solveAt(physicalValue(middle));
                if(failed || out.lowerMinimum)break;
                // Unverified point above the threshold: keep the last verified crossing (a wider, conservative endpoint).
                if(inconclusive) {inconclusive=false;break;}
                if(delta>=threshold)outside=middle;else inside=middle;
            }
            if(!failed) {
                if(side==0) {diagnostic.lowerClosed=true;diagnostic.lower=physicalValue(outside);}
                else {diagnostic.upperClosed=true;diagnostic.upper=physicalValue(outside);}
            }
        }
        out.inconclusiveSides+=inconclusive;
        if(!closed && !failed && !inconclusive && inside==end && side==0 && lo==0) {
            diagnostic.lower=0;diagnostic.physicalLower=true;
        }
        out.profileFailed|=failed;
        if(failed || out.lowerMinimum)break;
    }
    diagnostic.classification=diagnostic.lowerClosed && diagnostic.upperClosed ? ParameterClass::Determined :
        diagnostic.lowerClosed || diagnostic.upperClosed ? ParameterClass::OneSidedLimit:ParameterClass::NotDeterminable;
    return diagnostic;
}

inline Determinability determinabilityAtPoint(GpuModelType model, const GpuParamLayout& layout,
    const double* accepted, const double* v, const double* y, int count, double reference,
    JfmMinimumStatus minimum, int budget, void (*checkpoint)(void*), void* context) {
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
        if(!conductance && physical!=4 && diagnostic.relativeCrb<=.5 && !nearBound) {
            diagnostic.classification=ParameterClass::Determined;
            continue;
        }
        diagnostic=profileParameter(model,layout,accepted,v,y,count,reference,j,diagnostic.relativeCrb,
            absoluteInformation[j],profileDelta99,budget,out,checkpoint,context);
        if(out.profileFailed || out.lowerMinimum)break;
    }
    if(!out.lowerMinimum && !out.profileFailed)for(int j=0;j<n;++j) {
        auto& diagnostic=out.parameters[j];
        if(diagnostic.classification!=ParameterClass::Determined)continue;
        for(int k=0;k<n;++k)if(k!=j && (layout.free_to_total[k]==3 || layout.free_to_total[k]==5)
            && out.parameters[k].profiled && out.parameters[k].physicalLower)diagnostic.nuisanceBoundary=true;
        // fitfix6: LR sets for every determined parameter (fitdiag5: MC percentiles under-cover, e.g. pilotc2 cell 3 Rs 60.9/88.3% vs LR 65.6/93.0%).
        for(int level=0;level<2;++level) {
            Determinability intervalDiagnostic;
            auto interval=profileParameter(model,layout,accepted,v,y,count,reference,j,diagnostic.relativeCrb,
                absoluteInformation[j],level==0?1.:profileDelta95,budget,intervalDiagnostic,checkpoint,context);
            out.profileSolves+=intervalDiagnostic.profileSolves;out.boundBasinSolves+=intervalDiagnostic.boundBasinSolves;
            out.minimumProfileDelta=std::min(out.minimumProfileDelta,intervalDiagnostic.minimumProfileDelta);
            out.lowerMinimum|=intervalDiagnostic.lowerMinimum;
            if(intervalDiagnostic.lowerChi<out.lowerChi) {
                out.lowerChi=intervalDiagnostic.lowerChi;std::copy_n(intervalDiagnostic.lowerPoint,8,out.lowerPoint);
            }
            auto& endpoints=level==0?diagnostic.interval68:diagnostic.interval95;
            if(!out.lowerMinimum && !intervalDiagnostic.profileFailed && (interval.lowerClosed || interval.physicalLower) && interval.upperClosed)
                endpoints={interval.lower,interval.upper};
        }
        if(out.lowerMinimum || out.profileFailed)break;
    }
    // Unidentified shunt: the one-sided 95 % crossings of the same profile replace the MC spread (no two-sided interval).
    if(!out.lowerMinimum && !out.profileFailed)for(int j=0;j<n;++j) {
        auto& diagnostic=out.parameters[j];
        const int physical=layout.free_to_total[j];
        if((physical!=3 && physical!=5) || !diagnostic.profiled || diagnostic.classification==ParameterClass::Determined)continue;
        Determinability boundDiagnostic;
        const auto bound=profileParameter(model,layout,accepted,v,y,count,reference,j,diagnostic.relativeCrb,
            absoluteInformation[j],profileDelta95,budget,boundDiagnostic,checkpoint,context);
        out.profileSolves+=boundDiagnostic.profileSolves;out.boundBasinSolves+=boundDiagnostic.boundBasinSolves;
        out.minimumProfileDelta=std::min(out.minimumProfileDelta,boundDiagnostic.minimumProfileDelta);
        out.lowerMinimum|=boundDiagnostic.lowerMinimum;
        if(boundDiagnostic.lowerChi<out.lowerChi) {
            out.lowerChi=boundDiagnostic.lowerChi;std::copy_n(boundDiagnostic.lowerPoint,8,out.lowerPoint);
        }
        if(!out.lowerMinimum && !boundDiagnostic.profileFailed) {
            if(bound.lowerClosed)diagnostic.bound95[0]=bound.lower;
            if(bound.upperClosed)diagnostic.bound95[1]=bound.upper;
        }
        if(out.lowerMinimum || boundDiagnostic.profileFailed)break;
    }
    // A lower constrained objective is evidence about the fit, never about identifiability.
    if(out.lowerMinimum || out.profileFailed)for(int j=0;j<n;++j)out.parameters[j].classification=ParameterClass::FitUnreliable;
    out.profileMilliseconds=std::chrono::duration<double,std::milli>(now()-profileStarted).count();
    return out;
}

// fitfix8: a profile solve that finds a lower objective means the point fit stopped short of the true minimum (class 3
// on 46% of T_4p_huge_Rsh replicas). Refit the full model from that constrained solution through the normal point-fit path
// (with its minimum check), adopt it if lower, and redo the analysis there. Bounded by maxAdoptions; if a lower minimum is
// still found afterwards, or the refit's minimum check fails, the fit stays unreliable. maxAdoptions=0 is the old behaviour.
inline Determinability determinability(GpuModelType model, const GpuParamLayout& layout,
    const double* accepted, const double* v, const double* y, int count, double reference,
    JfmMinimumStatus minimum, int budget=2500, void (*checkpoint)(void*)=nullptr, void* context=nullptr,
    int maxAdoptions=maxLowerMinimumAdoptions, const GpuNmConfig* refit=nullptr, bool refitLm=true) {
    const int n=layout.n_free;
    double point[8]={};std::copy_n(accepted,std::max(0,std::min(n,8)),point);
    double chi=reference;JfmMinimumStatus status=minimum;
    int adopted=0,solves=0,boundSolves=0;double screening=0,profile=0;FitOutcome outcome;
    for(;;) {
        auto out=determinabilityAtPoint(model,layout,point,v,y,count,chi,status,budget,checkpoint,context);
        screening+=out.screeningMilliseconds;profile+=out.profileMilliseconds;solves+=out.profileSolves;boundSolves+=out.boundBasinSolves;
        out.screeningMilliseconds=screening;out.profileMilliseconds=profile;out.profileSolves=solves;out.boundBasinSolves=boundSolves;
        out.adoptedLowerMinima=adopted;out.pointChi=chi;out.pointMinimum=status;std::copy_n(point,8,out.point);out.pointOutcome=outcome;
        if(!out.lowerMinimum || adopted>=maxAdoptions || !(out.lowerChi<chi))return out;
        const auto started=std::chrono::steady_clock::now();
        auto start=layout;
        for(int q=0;q<n;++q)start.fixed_values[layout.free_to_total[q]]=out.lowerPoint[q];
        GpuNmConfig config;config.max_iter=budget;config.reduced_chi2_tol=-1;
        if(refit)config=*refit;
        const auto refitted=fitSample(model,start,config,v,y,count,0,0,0,refitLm,checkpoint,context);
        profile+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
        if(!finiteResult(refitted.result,n) || !(refitted.result.chi<chi-1e-9*std::max(1.,std::abs(chi)))) {
            out.profileMilliseconds=profile;return out;
        }
        std::copy_n(refitted.result.p,n,point);chi=refitted.result.chi;status=refitted.minimumStatus;++adopted;outcome=refitted;
    }
}
}
