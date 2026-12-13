#include <gtest/gtest.h>
#include <bit>
#include <cstdint>
#include "fixtures/Fitclass1.hpp"
#include "fixtures/Fitfix5.hpp"
#include "fixtures/Fitfix9.hpp"

namespace {
fitclass1::Input LinearShunt() {
    auto c=fitclass1::input(7);
    c.model=GpuModelType::SDRsh;c.layout.n_free=1;c.layout.free_to_total[0]=3;
    c.layout.min_bounds[0]=1e-6;c.layout.max_bounds[0]=1e15;
    c.accepted[0]=c.layout.fixed_values[3]=1e15;
    for(std::size_t i=0;i<c.current.size();++i) {
        c.current[i]=lm::current(c.model,c.voltage[i],c.layout.fixed_values,c.layout.T,nullptr,true);
        c.sigma[i]=1e-7;
    }
    return c;
}
}
TEST(JFMDeterminability, PilotTruthScreeningAndCost) {
    for(int cell=0;cell<8;++cell) {
        SCOPED_TRACE(cell);auto c=fitclass1::input(cell);const auto d=fitclass1::diagnose(c);
        ASSERT_TRUE(d.supported);EXPECT_FALSE(d.lowerMinimum);
        EXPECT_FALSE(d.profileFailed);
        for(int j=0;j<c.layout.n_free;++j) {
            if(cell<4)EXPECT_EQ(d.parameters[j].classification,lm::ParameterClass::Determined);
            EXPECT_GE(d.parameters[j].relativeCrb,0);
        }
        if(cell>=4)EXPECT_GT(d.parameters[3].relativeCrb,1);
        if(cell>=4)EXPECT_EQ(d.parameters[3].classification,lm::ParameterClass::OneSidedLimit);
        if(cell==5) {
            EXPECT_EQ(d.parameters[4].classification,lm::ParameterClass::NotDeterminable);
            EXPECT_EQ(d.parameters[5].classification,lm::ParameterClass::OneSidedLimit);
        }
        if(cell==7)EXPECT_TRUE(d.parameters[3].profiled);
        std::printf("fitclass1 cell=%d screening_ms=%.6f profile_ms=%.6f solves=%d failed=%d classes=",cell,d.screeningMilliseconds,d.profileMilliseconds,d.profileSolves,d.profileFailed);
        for(int j=0;j<c.layout.n_free;++j)std::printf(" %d(%.5g)",int(d.parameters[j].classification),d.parameters[j].relativeCrb);
        std::printf("\n");
    }
}
TEST(JFMDeterminability, FisherWeightsAndProfileThresholdHaveIndependentOracles) {
    auto c=LinearShunt();const auto d=fitclass1::diagnose(c);
    double information=0;
    for(std::size_t i=0;i<c.voltage.size();++i)information+=std::pow(c.voltage[i]/c.sigma[i],2);
    const double sd=1/std::sqrt(information),g=1/c.accepted[0];
    EXPECT_NEAR(d.fisher[0],information*g*g,information*g*g*1e-13);
    EXPECT_NEAR(d.parameters[0].relativeCrb,sd/g,sd/g*1e-12);
    EXPECT_EQ(d.parameters[0].classification,lm::ParameterClass::OneSidedLimit);
    EXPECT_FALSE(d.parameters[0].lowerClosed);ASSERT_TRUE(d.parameters[0].upperClosed);
    // Independent normal linear-model endpoint: catches changing the chi-square threshold.
    EXPECT_NEAR(d.parameters[0].upper,g+2.5758293035489004*sd,sd*.002);
    auto noisyWeights=c;for(auto& s:noisyWeights.sigma)s*=2;
    const auto wider=fitclass1::diagnose(noisyWeights);
    EXPECT_NEAR(wider.parameters[0].upper/g,d.parameters[0].upper/g*2,1.);
}
TEST(JFMDeterminability, UnidentifiedShuntGetsOneSidedNinetyFivePercentBound) {
    // jfmmc2: an open shunt profile keeps its closed side at 95 %; the open side stays NaN (no fake two-sided interval).
    auto c=LinearShunt();const auto d=fitclass1::diagnose(c);
    double information=0;
    for(std::size_t i=0;i<c.voltage.size();++i)information+=std::pow(c.voltage[i]/c.sigma[i],2);
    const double sd=1/std::sqrt(information),g=1/c.accepted[0];
    ASSERT_EQ(d.parameters[0].classification,lm::ParameterClass::OneSidedLimit);
    EXPECT_TRUE(std::isnan(d.parameters[0].bound95[0]));
    // Linear model: 95 % chi-square(1) endpoint is 1.96 sd on the conductance axis.
    EXPECT_NEAR(d.parameters[0].bound95[1],g+1.959963984540054*sd,sd*.002);
    EXPECT_LT(d.parameters[0].bound95[1],d.parameters[0].upper);
}
TEST(JFMDeterminability, IdentifiedShuntHasTwoSidedProfileAndNoOneSidedBound) {
    // jfmmc2: a shunt whose profile closes on both sides is Determined: no unidentified flag, no one-sided bound.
    auto c=fitclass1::input(7);
    c.model=GpuModelType::SDRsh;c.layout.n_free=1;c.layout.free_to_total[0]=3;
    c.layout.min_bounds[0]=1e-6;c.layout.max_bounds[0]=1e15;
    c.accepted[0]=c.layout.fixed_values[3]=1e3;
    for(std::size_t i=0;i<c.current.size();++i) {
        c.current[i]=lm::current(c.model,c.voltage[i],c.layout.fixed_values,c.layout.T,nullptr,true);
        c.sigma[i]=std::abs(c.current[i])*1e-3+1e-12;
    }
    const auto d=fitclass1::diagnose(c);
    ASSERT_EQ(d.parameters[0].classification,lm::ParameterClass::Determined);
    EXPECT_TRUE(std::isnan(d.parameters[0].bound95[0]));EXPECT_TRUE(std::isnan(d.parameters[0].bound95[1]));
}
TEST(JFMDeterminability, LowerProfilePointInvalidatesFitAndUnresolvedProfileIsNotNonidentifiability) {
    // fitfix8: with adoption off (the pre-fitfix8 contract) a lower profile point still condemns the fit; adoption is tested below.
    auto c=LinearShunt();const auto lower=fitclass1::diagnose(c,100,JfmMinimumStatus::Passed,0);
    EXPECT_TRUE(lower.lowerMinimum);EXPECT_LT(lower.minimumProfileDelta,-90);
    EXPECT_EQ(lower.parameters[0].classification,lm::ParameterClass::FitUnreliable);
    const auto unchecked=fitclass1::diagnose(c,0,JfmMinimumStatus::Unchecked);
    EXPECT_EQ(unchecked.parameters[0].classification,lm::ParameterClass::FitUnreliable);
    c.layout.objective=JfmObjective::LogLegacy;
    const auto legacy=fitclass1::diagnose(c);EXPECT_FALSE(legacy.supported);
    EXPECT_EQ(legacy.parameters[0].classification,lm::ParameterClass::FitUnreliable);
    auto difficult=fitclass1::input(5);difficult.layout.point_sigma=difficult.sigma.data();
    const auto unresolved=lm::determinability(difficult.model,difficult.layout,difficult.accepted,difficult.voltage.data(),difficult.current.data(),int(difficult.voltage.size()),0,JfmMinimumStatus::Passed,1);
    // fitfix6: an unconverged constrained solve is an upper bound on the profile. Above the threshold it leaves that side open;
    // it is evidence about the profile solver, not about the accepted fit (fitdiag5: 92 noiseless truth classes were FitUnreliable).
    EXPECT_FALSE(unresolved.profileFailed);EXPECT_FALSE(unresolved.lowerMinimum);
    EXPECT_GT(unresolved.inconclusiveSides,0);
    EXPECT_NE(unresolved.parameters[3].classification,lm::ParameterClass::Determined);
    EXPECT_NE(unresolved.parameters[3].classification,lm::ParameterClass::FitUnreliable);
}
TEST(JFMDeterminability, FlatProfileIsOpenAndSingularDirectionHasNoPseudoinverseCrb) {
    auto c=LinearShunt();
    for(std::size_t i=0;i<c.current.size();++i) {
        c.voltage[i]=0;c.current[i]=lm::current(c.model,0,c.layout.fixed_values,c.layout.T,nullptr,true);
    }
    const auto d=fitclass1::diagnose(c);
    EXPECT_FALSE(std::isfinite(d.parameters[0].relativeCrb));
    EXPECT_EQ(d.parameters[0].classification,lm::ParameterClass::NotDeterminable);
    EXPECT_FALSE(d.parameters[0].lowerClosed);EXPECT_FALSE(d.parameters[0].upperClosed);
}
TEST(JFMDeterminability, ZeroSeriesResistanceUsesAbsoluteSensitivityForTheProfileStep) {
    auto c=fitclass1::input(3);c.layout.n_free=1;c.layout.free_to_total[0]=2;
    c.layout.min_bounds[0]=0;c.layout.max_bounds[0]=1e9;
    c.layout.fixed_values[2]=c.accepted[0]=0;
    for(std::size_t i=0;i<c.current.size();++i) {
        c.current[i]=lm::current(c.model,c.voltage[i],c.layout.fixed_values,c.layout.T,nullptr,true);
        c.sigma[i]=.01*std::abs(c.current[i])+1e-12;
    }
    const auto d=fitclass1::diagnose(c);
    ASSERT_FALSE(d.profileFailed);EXPECT_EQ(d.parameters[0].classification,lm::ParameterClass::OneSidedLimit);
    EXPECT_FALSE(d.parameters[0].lowerClosed);ASSERT_TRUE(d.parameters[0].upperClosed);
    EXPECT_GT(d.parameters[0].upper,0);EXPECT_LT(d.parameters[0].upper,1.);
    double p[8];std::copy_n(c.layout.fixed_values,7,p);p[2]=d.parameters[0].upper;
    double chi=0;
    for(std::size_t i=0;i<c.current.size();++i)chi+=std::pow((lm::current(c.model,c.voltage[i],p,c.layout.T,nullptr,true)-c.current[i])/c.sigma[i],2);
    EXPECT_NEAR(chi,6.6348966010212145,.005);
}

TEST(JFMDeterminability, Fitdiag4FalseDeterminedShuntsRequireNuisanceProfile) {
    for(const auto& f:fitfix5::profiles()) {
        SCOPED_TRACE(std::to_string(f.cell)+"/"+std::to_string(f.replica));
        GpuParamLayout l;l.n_total=7;l.n_free=f.n;l.T=f.T;l.dof=int(f.v.size())-f.n;
        l.objective=JfmObjective::SignedSigma;l.point_sigma=f.sigma.data();
        std::copy_n(f.p.data(),7,l.fixed_values);
        for(int j=0;j<f.n;++j){l.free_to_total[j]=j;l.min_bounds[j]=f.lo[j];l.max_bounds[j]=f.hi[j];}
        const auto d=lm::determinability(f.n==7?GpuModelType::SDRsRshAlphaRsh2Iph:GpuModelType::SDRsRshAlphaRsh2,
            l,f.p.data(),f.v.data(),f.y.data(),int(f.v.size()),f.chi,JfmMinimumStatus::Passed);
        EXPECT_TRUE(d.parameters[3].profiled);EXPECT_FALSE(d.parameters[3].lowerClosed);
        EXPECT_NE(d.parameters[3].classification,lm::ParameterClass::Determined);
        EXPECT_TRUE(d.parameters[4].profiled);EXPECT_TRUE(d.parameters[5].profiled);
        EXPECT_DOUBLE_EQ(lm::profileConfidence,61./64.);EXPECT_DOUBLE_EQ(lm::profileDelta99,6.6348966010212145);
    }
}

TEST(JFMDeterminability, BoundaryNuisanceUsesTwoLrLevelsAndKeepsPhysicalZero) {
    auto c=fitclass1::input(7);const auto d=fitclass1::diagnose(c);
    ASSERT_FALSE(d.profileFailed);ASSERT_FALSE(d.lowerMinimum);
    EXPECT_TRUE(d.parameters[3].physicalLower);EXPECT_FALSE(d.parameters[3].lowerClosed);
    ASSERT_EQ(d.parameters[4].classification,lm::ParameterClass::Determined);
    ASSERT_TRUE(d.parameters[4].nuisanceBoundary);
    EXPECT_LT(d.parameters[4].interval95[0],d.parameters[4].interval68[0]);
    EXPECT_GT(d.parameters[4].interval95[1],d.parameters[4].interval68[1]);
    for(int physical:{3,5}) {
        auto zero=LinearShunt();zero.layout.free_to_total[0]=physical;
        zero.model=GpuModelType::SDRsRshAlphaRsh2;zero.layout.fixed_values[4]=2;
        zero.layout.fixed_values[physical]=1e15;zero.accepted[0]=1e15;
        for(std::size_t i=0;i<zero.current.size();++i) {
            auto full=zero.layout;full.fixed_values[physical]=lm::inf;
            zero.current[i]=lm::current(zero.model,zero.voltage[i],full.fixed_values,full.T,nullptr,true);
        }
        const auto z=fitclass1::diagnose(zero);
        ASSERT_FALSE(z.profileFailed);EXPECT_TRUE(z.parameters[0].physicalLower);EXPECT_FALSE(z.parameters[0].lowerClosed);
        EXPECT_EQ(z.parameters[0].classification,lm::ParameterClass::OneSidedLimit);
    }
}

TEST(JFMDeterminability, StationaryContinuationCannotCloseLrInAWorseBasin) {
    const auto f=fitfix5::endpoint();GpuParamLayout l;l.n_total=l.n_free=f.n;l.T=f.T;l.dof=int(f.v.size())-f.n;
    l.objective=JfmObjective::SignedSigma;l.point_sigma=f.sigma.data();std::copy_n(f.p.data(),7,l.fixed_values);
    for(int j=0;j<f.n;++j){l.free_to_total[j]=j;l.min_bounds[j]=f.lo[j];l.max_bounds[j]=f.hi[j];}
    const auto d=lm::determinability(GpuModelType::SDRsRshAlphaRsh2Iph,l,f.p.data(),f.v.data(),f.y.data(),int(f.v.size()),f.chi,JfmMinimumStatus::Passed);
    ASSERT_FALSE(d.lowerMinimum);ASSERT_FALSE(d.profileFailed);const auto& a=d.parameters[1];
    ASSERT_TRUE(a.nuisanceBoundary);EXPECT_LE(a.interval95[0],1.5);EXPECT_GE(a.interval95[1],1.5);
    auto constrained=l;constrained.n_free=0;constrained.fixed_values[1]=a.interval95[1];double initial[8]={};
    for(int j=0;j<f.n;++j)if(j!=1){int z=constrained.n_free++;constrained.free_to_total[z]=j;constrained.min_bounds[z]=f.lo[j];constrained.max_bounds[z]=f.hi[j];initial[z]=f.p[j];}
    const auto endpoint=lm::fit_variant(GpuModelType::SDRsRshAlphaRsh2Iph,constrained,initial,f.v.data(),f.y.data(),int(f.v.size()),2500);
    ASSERT_TRUE(lm::profileStationary(endpoint));EXPECT_NEAR(endpoint.chi-f.chi,lm::profileDelta95,.02);
}

namespace {
// fitfix8: closure case truth_4p_huge_Rsh (I0 1e-10, A 1.5, Rs 10, Rsh 1e15 = the upper bound, T 300 K, 0.02..0.85 V, 1% + floor).
struct HugeRsh {GpuParamLayout layout;std::vector<double> v,y,sigma;double truth[7]={1e-10,1.5,10,1e15,2,1e5,1e-5};};
void BuildHugeRsh(HugeRsh& c,int replica,double percent=1.) {
    auto& l=c.layout;l=GpuParamLayout{};l.n_total=7;l.n_free=4;l.T=300;l.objective=JfmObjective::SignedSigma;
    constexpr double lower[]={1e-30,.3,0,1e-6},upper[]={1,5,1e9,1e15};
    for(int k=0;k<7;++k)l.fixed_values[k]=c.truth[k];
    for(int j=0;j<4;++j){l.free_to_total[j]=j;l.min_bounds[j]=lower[j];l.max_bounds[j]=upper[j];}
    c.v.clear();c.y.clear();c.sigma.clear();
    for(int i=0;i<84;++i)c.v.push_back(.02+.01*i);
    std::vector<double> ideal,magnitude;
    for(double v:c.v){ideal.push_back(lm::current(GpuModelType::SDRsRsh,v,c.truth,l.T,nullptr,true));magnitude.push_back(std::abs(ideal.back()));}
    auto sorted=magnitude;std::nth_element(sorted.begin(),sorted.begin()+sorted.size()/2,sorted.end());
    const double floor=1e-4*std::max(sorted[sorted.size()/2],*std::max_element(magnitude.begin(),magnitude.end())*1e-12);
    for(std::size_t i=0;i<ideal.size();++i)
        c.y.push_back(ideal[i]+(replica<0?0:lm::normal(1234,replica,int(i))*(magnitude[i]*percent/100+floor)));
    for(double y:c.y)c.sigma.push_back(std::abs(y)*percent/100+floor);
    l.dof=int(c.v.size())-4;l.point_sigma=c.sigma.data();
}
bool Same(double a,double b){return std::bit_cast<std::uint64_t>(a)==std::bit_cast<std::uint64_t>(b);}
}

TEST(JFMDeterminability, LowerProfileMinimumIsAdoptedByRefitInsteadOfCondemningTheFit) {
    HugeRsh c;BuildHugeRsh(c,-1);const auto model=GpuModelType::SDRsRsh;
    // A point fit that stopped short: nuisance fit with the shunt held at 1e6 ohm, then handed over as if it were the accepted minimum.
    auto held=c.layout;held.n_free=3;held.fixed_values[3]=1e6;
    const double start[8]={5e-11,1.4,13};
    const auto worse=lm::fit_variant(model,held,start,c.v.data(),c.y.data(),int(c.v.size()),2500);
    ASSERT_TRUE(std::isfinite(worse.chi));
    double accepted[8]={worse.p[0],worse.p[1],worse.p[2],1e6};
    auto layout=c.layout;for(int j=0;j<4;++j)layout.fixed_values[j]=accepted[j];
    const auto plain=lm::determinability(model,layout,accepted,c.v.data(),c.y.data(),int(c.v.size()),worse.chi,JfmMinimumStatus::Passed,2500,nullptr,nullptr,0);
    EXPECT_TRUE(plain.lowerMinimum);EXPECT_EQ(plain.adoptedLowerMinima,0);
    for(int j=0;j<4;++j)EXPECT_EQ(plain.parameters[j].classification,lm::ParameterClass::FitUnreliable);
    const auto d=lm::determinability(model,layout,accepted,c.v.data(),c.y.data(),int(c.v.size()),worse.chi,JfmMinimumStatus::Passed);
    ASSERT_GE(d.adoptedLowerMinima,1);EXPECT_LE(d.adoptedLowerMinima,lm::maxLowerMinimumAdoptions);
    EXPECT_FALSE(d.lowerMinimum);EXPECT_EQ(d.pointMinimum,JfmMinimumStatus::Passed);
    EXPECT_LT(d.pointChi,worse.chi*1e-3);EXPECT_TRUE(Same(d.pointOutcome.result.chi,d.pointChi));
    EXPECT_GT(d.point[3],1e12);
    for(int j=0;j<4;++j)EXPECT_NE(d.parameters[j].classification,lm::ParameterClass::FitUnreliable);
    EXPECT_EQ(d.parameters[3].classification,lm::ParameterClass::OneSidedLimit);
    EXPECT_GT(d.profileSolves,plain.profileSolves);
}

TEST(JFMDeterminability, ShuntAtItsFeasibleBoundIsNotALowerMinimum) {
    // fitfix8 root cause: the profile's G=0 end lies outside the point fit's Rsh<=1e15 bound and is lower by ~3e-9 relative.
    // closure5 diag1: 46% of T_4p_huge_Rsh replicas were class 3 for that reason alone.
    int atBound=0;
    for(int replica=0;replica<12;++replica) {
        SCOPED_TRACE(replica);HugeRsh c;BuildHugeRsh(c,replica);
        auto layout=c.layout;layout.fixed_values[0]=5e-11;layout.fixed_values[1]=1.4;layout.fixed_values[2]=13;layout.fixed_values[3]=1e15;
        GpuNmConfig config;config.max_iter=2500;config.reduced_chi2_tol=-1;
        const auto fit=lm::fitSample(GpuModelType::SDRsRsh,layout,config,c.v.data(),c.y.data(),int(c.v.size()),0,0,0,true);
        if(fit.minimumStatus!=JfmMinimumStatus::Passed)continue;
        atBound+=fit.result.p[3]>=1e15*(1-1e-12);
        auto at=layout;for(int j=0;j<4;++j)at.fixed_values[j]=fit.result.p[j];
        const auto d=lm::determinability(GpuModelType::SDRsRsh,at,fit.result.p,c.v.data(),c.y.data(),int(c.v.size()),fit.result.chi,fit.minimumStatus);
        EXPECT_FALSE(d.lowerMinimum);EXPECT_EQ(d.adoptedLowerMinima,0);EXPECT_GE(d.minimumProfileDelta,-1e-9*std::max(1.,fit.result.chi));
        for(int j=0;j<4;++j)EXPECT_NE(d.parameters[j].classification,lm::ParameterClass::FitUnreliable);
    }
    EXPECT_GE(atBound,1);
}

TEST(JFMDeterminability, WithoutLowerMinimumTheResultIsBitIdenticalToThePlainAnalysis) {
    for(int cell=0;cell<8;++cell) {
        SCOPED_TRACE(cell);auto c=fitclass1::input(cell);
        const auto plain=fitclass1::diagnose(c,0,JfmMinimumStatus::Passed,0);
        const auto adopting=fitclass1::diagnose(c);
        ASSERT_FALSE(plain.lowerMinimum);EXPECT_EQ(adopting.adoptedLowerMinima,0);
        EXPECT_EQ(adopting.profileSolves,plain.profileSolves);EXPECT_TRUE(Same(adopting.minimumProfileDelta,plain.minimumProfileDelta));
        EXPECT_TRUE(Same(adopting.pointChi,0));
        for(int j=0;j<c.layout.n_free;++j) {
            const auto &a=adopting.parameters[j],&b=plain.parameters[j];
            EXPECT_EQ(a.classification,b.classification);EXPECT_TRUE(Same(a.relativeCrb,b.relativeCrb));
            EXPECT_TRUE(Same(a.lower,b.lower));EXPECT_TRUE(Same(a.upper,b.upper));
            for(int k=0;k<2;++k){EXPECT_TRUE(Same(a.interval68[k],b.interval68[k]));EXPECT_TRUE(Same(a.interval95[k],b.interval95[k]));}
            EXPECT_EQ(a.nuisanceBoundary,b.nuisanceBoundary);EXPECT_EQ(a.physicalLower,b.physicalLower);
        }
    }
}

namespace {
// fitfix9: harness replica (HZB 6p, shunts G1,G2) as a determinability input; bounds as in the pilot cases.
fitclass1::Input Fitfix9Input(const double* v,const double* y,const double* s,const double* p,int n,int count,double T) {
    fitclass1::Input out;auto& l=out.layout;out.model=GpuModelType::SDRsRshAlphaRsh2;
    l.n_total=7;l.n_free=n;l.T=T;l.dof=count-n;l.objective=JfmObjective::SignedSigma;
    constexpr double lower[]={1e-30,.3,0,1e-6,.1,1e-6,0},upper[]={1.,5.,1e9,1e15,10.,1e15,1e6};
    for(int k=0;k<7;++k) {l.fixed_values[k]=k<n?p[k]:0;if(k<n) {l.free_to_total[k]=k;l.min_bounds[k]=lower[k];l.max_bounds[k]=upper[k];out.accepted[k]=p[k];}}
    out.voltage.assign(v,v+count);out.current.assign(y,y+count);out.sigma.assign(s,s+count);
    return out;
}
}
TEST(JFMDeterminability, ShuntAtBoundBasinIsSeenByTheRsh2Profile) {
    // fitfix9: cell 98 style replica with the interior-G1 basin; Rsh2 (G2 index 5) 95% set used to stay local (upper 7.64e-5 < truth 1.2254e-4).
    using namespace fitfix9;
    auto c=Fitfix9Input(basin_v,basin_y,basin_s,basin_p,basin_n,basin_count,basin_T);
    ASSERT_LT(c.accepted[3],1e14);ASSERT_GT(c.accepted[3],1.);
    const auto d=fitclass1::diagnose(c,basin_chi);
    ASSERT_FALSE(d.lowerMinimum);ASSERT_FALSE(d.profileFailed);
    EXPECT_GT(d.boundBasinSolves,0);EXPECT_LE(d.boundBasinSolves,d.profileSolves);
    const auto& iv=d.parameters[5].interval95;
    ASSERT_TRUE(std::isfinite(iv[1]));
    EXPECT_GE(iv[1],basinTruthG2*.99);   // reaches the bound-basin value (fitfix8: 7.64e-5)
    EXPECT_GT(iv[1],basin_interval[5*4+3]*1.5);
}
TEST(JFMDeterminability, WithoutAShuntBasinTheFitfix8ResultIsBitIdentical) {
    using namespace fitfix9;
    auto c=Fitfix9Input(control_v,control_y,control_s,control_p,control_n,control_count,control_T);
    const auto d=fitclass1::diagnose(c,control_chi);
    for(int j=0;j<control_n;++j) {
        EXPECT_EQ(int(d.parameters[j].classification),control_classes[j]-'0');
        for(int k=0;k<4;++k) {
            const double got=k<2?d.parameters[j].interval68[k]:d.parameters[j].interval95[k-2],want=control_interval[j*4+k];
            EXPECT_TRUE((std::isnan(got) && std::isnan(want)) || Same(got,want)) << j << ' ' << k;
        }
    }
}
