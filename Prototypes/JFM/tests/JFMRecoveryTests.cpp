#include <gtest/gtest.h>
#include "solver/fit_solver.hpp"
#include <limits>
#include <vector>
#include "fixtures/Fitfix2DisabledShunt.hpp"
#include "fixtures/Fitfix3Minimum.hpp"
#include "fixtures/Fitfix5.hpp"

namespace {
GpuParamLayout recoveryLayout() {
    GpuParamLayout l; l.n_total=l.n_free=7;
    const double p[]={1e-12,1.5,10,1e4,2,1e4,.02};
    const double lo[]={1e-25,.5,0,1e-6,1,1e-6,0};
    const double hi[]={1e-3,5,1e5,1e15,5,1e15,1};
    for(int j=0;j<7;++j) {l.fixed_values[j]=p[j];l.free_to_total[j]=6-j;l.min_bounds[j]=lo[6-j];l.max_bounds[j]=hi[6-j];}
    return l;
}

TEST(JFMRecovery, DisabledShuntSixStartsReachAllSixteenMissedMinima) {
    for(const auto& f:fitfix2::fixtures()) {
        SCOPED_TRACE(f.replica);
        GpuParamLayout l;l.n_total=l.n_free=7;l.T=300;l.dof=int(f.v.size())-7;
        l.objective=JfmObjective::SignedSigma;l.point_sigma=f.sigma.data();
        for(int j=0;j<7;++j){l.free_to_total[j]=j;l.fixed_values[j]=f.p[j];l.min_bounds[j]=f.lo[j];l.max_bounds[j]=f.hi[j];}
        GpuNmConfig config;config.max_iter=2500;config.reduced_chi2_tol=-1;config.recovery=JfmRecovery::HybridV1;
        const auto fit=lm::fitSample(GpuModelType::SDRsRshAlphaRsh2Iph,l,config,f.v.data(),f.y.data(),int(f.v.size()),f.seed,0,0,true);
        EXPECT_EQ(fit.restartCount,6);EXPECT_LT(fit.result.chi,f.incumbent);
        EXPECT_LE(fit.result.chi,f.expected+1e-8);EXPECT_EQ(fit.result.status,1);
    }
}

TEST(JFMRecovery, DisabledShuntRequiresBothFreeBoundsAndRetainsCancellation) {
    auto l=recoveryLayout();double p[8];lm::start(l,0,0,0,p);
    EXPECT_FALSE(lm::nonlinearShuntDisabled(l,p));
    p[1]=l.max_bounds[1];p[2]=l.min_bounds[2];
    EXPECT_TRUE(lm::nonlinearShuntDisabled(l,p));
    for(int fixed:{4,5}) {
        auto subset=l;
        for(int j=0;j<subset.n_free;++j)if(subset.free_to_total[j]==fixed){subset.free_to_total[j]=-1;break;}
        EXPECT_FALSE(lm::nonlinearShuntDisabled(subset,p));
    }
    GpuNmConfig config;config.max_iter=1;
    lm::FitOutcome out;out.result.status=1;out.result.chi=-1;
    for(int j=0;j<l.n_free;++j)out.result.p[j]=p[j];
    const double v[]={.1,.2},y[]={.001,.002};
    EXPECT_THROW(lm::finishSample(out,GpuModelType::SDRsRshAlphaRsh2Iph,l,config,v,y,2,0,0,0,true,
        +[](void*){throw 42;},nullptr),int);
    for(auto strategy:{JfmRecovery::SingleStart,JfmRecovery::Local2V1,JfmRecovery::HybridV1}) {
        config.recovery=strategy;
        auto fit=lm::finishSample(out,GpuModelType::SDRsRshAlphaRsh2Iph,l,config,v,y,2,0,0,0,true);
        EXPECT_EQ(fit.restartCount,strategy==JfmRecovery::SingleStart?0:strategy==JfmRecovery::Local2V1?2:6);
        EXPECT_EQ(fit.result.chi,-1);EXPECT_EQ(fit.result.p[2],p[2]);
    }
}
}

TEST(JFMRecovery, StartsRespectBoundsAndFreeMask) {
    auto l=recoveryLayout(); const double y[]={-.01,.04};
    for(int restart=0;restart<6;++restart) {
        double p[8]={}; lm::recoveryStart(l,y,2,restart,p);
        for(int j=0;j<l.n_free;++j) {EXPECT_TRUE(std::isfinite(p[j]));EXPECT_GE(p[j],l.min_bounds[j]);EXPECT_LE(p[j],l.max_bounds[j]);}
        auto subset=l; subset.n_free=2;subset.free_to_total[1]=l.free_to_total[4];
        subset.min_bounds[1]=l.min_bounds[4];subset.max_bounds[1]=l.max_bounds[4];
        double q[8]={};lm::recoveryStart(subset,y,2,restart,q);
        EXPECT_EQ(q[0],p[0]);EXPECT_EQ(q[1],p[4]);
        double full[8];lm::full(subset,q,full);
        EXPECT_EQ(full[1],l.fixed_values[1]);
    }
}

TEST(JFMRecovery, StationarySelectionRejectsNonfiniteAndSumsWork) {
    lm::FitOutcome out;out.result.chi=2;out.result.p[0]=4;out.result.status=3;out.result.iterations=7;
    auto candidate=out.result;candidate.p[0]=5;candidate.status=1;candidate.iterations=3;
    lm::keepBetter(out,candidate,1);EXPECT_EQ(out.result.p[0],5);EXPECT_EQ(out.result.status,1);EXPECT_EQ(out.result.iterations,10);
    candidate.chi=1;candidate.p[0]=std::numeric_limits<double>::quiet_NaN();
    lm::keepBetter(out,candidate,1);EXPECT_EQ(out.result.chi,2);
    candidate.p[0]=5;candidate.chi=std::numeric_limits<double>::infinity();
    lm::keepBetter(out,candidate,1);EXPECT_EQ(out.result.chi,2);
    out.result.chi=std::numeric_limits<double>::quiet_NaN();candidate.chi=1;
    lm::keepBetter(out,candidate,1);EXPECT_EQ(out.result.chi,1);EXPECT_EQ(out.result.p[0],5);EXPECT_EQ(out.result.iterations,19);
}

TEST(JFMRecovery, TriggerBudgetGoodIncumbentAndCancellation) {
    auto l=recoveryLayout();l.n_free=4;
    for(int j=0;j<4;++j){l.free_to_total[j]=j;l.min_bounds[j]=j==0?1e-25:j==1?.5:j==2?0:1e-6;l.max_bounds[j]=j==0?1e-3:j==1?5:j==2?1e5:1e15;}
    std::vector<double> v(40),y(40);double p[8]={};lm::start(l,0,0,0,p);
    double full[8];lm::full(l,p,full);
    for(int i=0;i<40;++i){v[i]=.02+.5*i/39.;y[i]=lm::current(GpuModelType::SDRsRsh,v[i],full,300,nullptr,true);}
    GpuNmConfig config;config.max_iter=300;config.reduced_chi2_tol=-1;
    config.check_minimum=false; // This test isolates recovery budgets and their checkpoints.
    const auto good=lm::fitSample(GpuModelType::SDRsRsh,l,config,v.data(),y.data(),40,0,0,0,true);
    EXPECT_EQ(good.result.status,1);EXPECT_EQ(good.restartCount,0);
    for(auto& value:y)value*=1.23;
    config.max_iter=1;
    for(int status:{0,1,2,3,4}) {
        lm::FitOutcome incumbent;incumbent.result.status=status;incumbent.result.chi=-1;
        for(int j=0;j<4;++j)incumbent.result.p[j]=p[j];
        auto fit=lm::finishSample(incumbent,GpuModelType::SDRsRsh,l,config,v.data(),y.data(),40,0,0,0,true);
        EXPECT_EQ(fit.restartCount,status==1?0:6) << status;
        EXPECT_EQ(fit.result.status,status); // No candidate beats this sentinel objective.
    }
    for(bool useLm:{false,true}) for(auto strategy:{JfmRecovery::SingleStart,JfmRecovery::Local2V1,JfmRecovery::HybridV1}) {
        config.recovery=strategy;
        int checks=0;
        auto fit=lm::fitSample(GpuModelType::SDRsRsh,l,config,v.data(),y.data(),40,0,0,0,useLm,
            +[](void* p){++*static_cast<int*>(p);},&checks);
        EXPECT_EQ(fit.restartCount,strategy==JfmRecovery::SingleStart?0:strategy==JfmRecovery::Local2V1?2:6);
        EXPECT_EQ(checks,fit.restartCount);
        EXPECT_LE(fit.result.iterations,3+fit.restartCount);
    }
    config.recovery=JfmRecovery::HybridV1;
    EXPECT_THROW(lm::fitSample(GpuModelType::SDRsRsh,l,config,v.data(),y.data(),40,0,0,0,true,
        +[](void*){throw 42;},nullptr),int);
}

TEST(JFMRecovery, ProfileNegativeFixturesReachLowerObjectiveWithoutTruthStarts) {
    for(const auto& f:fitfix3::fixtures()) {
        SCOPED_TRACE(std::to_string(f.cell)+"/"+std::to_string(f.replica));
        GpuParamLayout l;l.n_total=7;l.n_free=f.n;l.T=f.T;l.dof=int(f.v.size())-f.n;
        l.objective=f.cell==0?JfmObjective::LogLegacy:JfmObjective::SignedSigma;l.point_sigma=f.sigma.data();
        for(int j=0;j<f.n;++j){l.free_to_total[j]=j;l.fixed_values[j]=f.p[j];l.min_bounds[j]=f.lo[j];l.max_bounds[j]=f.hi[j];}
        GpuNmConfig config;config.max_iter=2500;config.reduced_chi2_tol=-1;
        const auto fit=lm::fitSample(GpuModelType(f.model),l,config,f.v.data(),f.y.data(),int(f.v.size()),0,0,0,true);
        EXPECT_LE(fit.result.chi,f.reference+1e-6);
        for(int j=0;j<f.n;++j){EXPECT_GE(fit.result.p[j],f.lo[j]);EXPECT_LE(fit.result.p[j],f.hi[j]);}
        if(f.reference<f.old)EXPECT_LT(fit.result.chi,f.old);
        // A warm stationary control must preserve its objective; finite nonstationary results remain present.
        if(f.cell==4 || f.cell==0)EXPECT_EQ(fit.result.status,1);
        EXPECT_NE(fit.minimumStatus,JfmMinimumStatus::Unchecked);
    }
}

TEST(JFMRecovery, Fitdiag4TenDrawsKeepStationaryTiesAndRecoverWithoutRemovingDraws) {
    const auto fixtures=fitfix5::draws();ASSERT_EQ(fixtures.size(),10);
    for(const auto& f:fixtures) {
        SCOPED_TRACE(std::to_string(f.cell)+"/"+std::to_string(f.replica)+"/"+std::to_string(f.draw));
        GpuParamLayout l;l.n_total=l.n_free=7;l.T=f.T;l.dof=int(f.v.size())-7;
        l.objective=JfmObjective::SignedSigma;l.point_sigma=f.sigma.data();
        for(int j=0;j<7;++j){l.free_to_total[j]=j;l.fixed_values[j]=f.start[j];l.min_bounds[j]=f.lo[j];l.max_bounds[j]=f.hi[j];}
        lm::FitOutcome old;std::copy_n(f.p.data(),7,old.result.p);old.result.chi=f.oldChi;old.result.status=f.oldStatus;
        auto polished=old.result;polished.chi=f.newChi;polished.status=1;polished.iterations=3;
        auto selection=old;lm::keepBetter(selection,polished,7);
        EXPECT_EQ(selection.result.status,1);EXPECT_EQ(selection.result.chi,f.newChi);EXPECT_EQ(selection.result.iterations,3);
        polished.chi=f.oldChi+1e-8*std::max(1.,std::abs(f.oldChi));selection=old;
        lm::keepBetter(selection,polished,7);EXPECT_EQ(selection.result.chi,f.oldChi);EXPECT_EQ(selection.result.status,f.oldStatus);
        GpuNmConfig config;config.max_iter=1500;config.recovery=JfmRecovery::HybridV1;
        const auto recovered=lm::finishSample(old,GpuModelType::SDRsRshAlphaRsh2Iph,l,config,f.v.data(),f.y.data(),int(f.v.size()),0,f.draw,0,true);
        EXPECT_EQ(recovered.minimumStatus,JfmMinimumStatus::Passed);EXPECT_EQ(recovered.result.status,1);
        EXPECT_LE(recovered.result.chi,f.oldChi+1e-9*std::max(1.,std::abs(f.oldChi)));
    }
}
