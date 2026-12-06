#include <gtest/gtest.h>
#include "fixtures/Fitclass1.hpp"
#include "fixtures/Fitfix5.hpp"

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
TEST(JFMDeterminability, LowerProfilePointInvalidatesFitAndUnresolvedProfileIsNotNonidentifiability) {
    auto c=LinearShunt();const auto lower=fitclass1::diagnose(c,100);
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
