#include <gtest/gtest.h>
#include "solver/fit_solver.hpp"
#include <limits>
#include <vector>

namespace {
GpuParamLayout recoveryLayout() {
    GpuParamLayout l; l.n_total=l.n_free=7;
    const double p[]={1e-12,1.5,10,1e4,2,1e4,.02};
    const double lo[]={1e-25,.5,0,1e-6,1,1e-6,0};
    const double hi[]={1e-3,5,1e5,1e15,5,1e15,1};
    for(int j=0;j<7;++j) {l.fixed_values[j]=p[j];l.free_to_total[j]=6-j;l.min_bounds[j]=lo[6-j];l.max_bounds[j]=hi[6-j];}
    return l;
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

TEST(JFMRecovery, StrictSelectionRejectsTiesAndNonfiniteAndSumsWork) {
    lm::FitOutcome out;out.result.chi=2;out.result.p[0]=4;out.result.status=3;out.result.iterations=7;
    auto candidate=out.result;candidate.p[0]=5;candidate.status=1;candidate.iterations=3;
    lm::keepBetter(out,candidate,1);EXPECT_EQ(out.result.p[0],4);EXPECT_EQ(out.result.status,3);EXPECT_EQ(out.result.iterations,10);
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
