#pragma once
#include "solver/determinability.hpp"
#include <vector>
namespace fitclass1 {
struct Case { int n; double temperature, percent, lo, hi; int count; double fullLo, fullHi; int fullCount; bool floor; double p[7]; };
inline const Case cases[]={
    {6,191,0.5,0.11,0.88,78,0.08,0.93,86,true,{1.3211942360074812e-17,1.646969065433174,73.10821692026325,28322.669500044613,2.371956511018089,18381.036952255876,0}},
    {6,217,3.0,0.12,0.94,83,0.09,0.99,91,false,{1.1560260594511444e-14,1.7108293936632126,18.148886952367533,23722.913967972032,2.2677832556804027,16674.70163886141,0}},
    {6,237,1.0,0.13,1.09,97,0.1,1.14,105,false,{7.320130403266623e-13,1.7561249606918017,9.78516312305138,22244.640062208357,1.9042673779509915,17122.66574712054,0}},
    {4,321,5.0,0.2,0.8,61,0.17,0.85,69,true,{4.805857079939415e-09,1.5253086490974122,7.636451173452396,7624.567551758665,2,1000000000000000.0,0}},
    {7,300,0.5,0.11,0.8,70,0.02,0.85,84,false,{1e-10,1.5,10.0,1000000.0,2.0,100000.0,1e-05}},
    {7,300,5.0,0.11,0.8,70,0.02,0.85,84,false,{1e-10,1.5,10.0,1000000.0,2.0,100000.0,1e-05}},
    {7,300,1.0,0.11,0.8,70,0.02,0.85,84,true,{1e-10,1.5,10.0,1000000.0,2.0,100000.0,1e-05}},
    {6,300,1.0,0.11,0.8,70,0.02,0.85,84,true,{1e-10,1.5,10.0,1000000000000000.0,2.0,100000.0,1e-05}},
};
struct Input { GpuParamLayout layout; GpuModelType model; std::vector<double> voltage,current,sigma; double accepted[8]={}; };
inline Input input(int index) {
    const auto& c=cases[index];Input out;auto& l=out.layout;
    out.model=c.n==4?GpuModelType::SDRsRsh:c.n==6?GpuModelType::SDRsRshAlphaRsh2:GpuModelType::SDRsRshAlphaRsh2Iph;
    l.n_total=7;l.n_free=c.n;l.T=c.temperature;l.dof=c.count-c.n;l.objective=JfmObjective::SignedSigma;
    constexpr double lower[]={1e-300,.01,0,1e-6,.1,1e-6,0},upper[]={1.,5.,1e9,1e15,10.,1e15,1e6};
    for(int k=0;k<7;++k) {l.fixed_values[k]=k==6 && c.n<7?0:c.p[k];if(k<c.n) {l.free_to_total[k]=k;l.min_bounds[k]=lower[k];l.max_bounds[k]=upper[k];out.accepted[k]=c.p[k];}}
    std::vector<double> magnitudes;
    for(int i=0;i<c.fullCount;++i) {
        double v=c.fullLo+(c.fullHi-c.fullLo)*i/(c.fullCount-1);
        magnitudes.push_back(std::abs(lm::current(out.model,v,c.p,l.T,nullptr,true)));
    }
    const auto maximum=*std::max_element(magnitudes.begin(),magnitudes.end());
    auto middle=magnitudes.begin()+magnitudes.size()/2;std::nth_element(magnitudes.begin(),middle,magnitudes.end());
    // BuildFitData uses an observed floor even for relative-noise signed_sigma.
    l.sigma_abs=1e-4*std::max(*middle,maximum*1e-12);l.sigma_rel=c.percent/100;
    for(int i=0;i<c.count;++i) {const double v=c.lo+(c.hi-c.lo)*i/(c.count-1);out.voltage.push_back(v);out.current.push_back(lm::current(out.model,v,c.p,l.T,nullptr,true));}
    for(double y:out.current)out.sigma.push_back(std::abs(y)*l.sigma_rel+l.sigma_abs);
    return out;
}
inline lm::Determinability diagnose(Input& c,double reference=0,JfmMinimumStatus minimum=JfmMinimumStatus::Passed,int adoptions=lm::maxLowerMinimumAdoptions) {
    c.layout.point_sigma=c.sigma.data();
    return lm::determinability(c.model,c.layout,c.accepted,c.voltage.data(),c.current.data(),int(c.voltage.size()),reference,minimum,2500,nullptr,nullptr,adoptions);
}
}
