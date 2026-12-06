#include <gtest/gtest.h>
#include "fixtures/Fitclass1.hpp"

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
    EXPECT_NEAR(d.parameters[0].upper,g+1.959963984540054*sd,sd*.002);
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
    EXPECT_TRUE(unresolved.profileFailed);
    EXPECT_EQ(unresolved.parameters[3].classification,lm::ParameterClass::FitUnreliable);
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
    EXPECT_NEAR(chi,3.841458820694124,.005);
}
