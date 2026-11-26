#include <gtest/gtest.h>
#include "gpu/gpu_backend.hpp"
#include "solver/fit_solver.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace {
GpuMonteCarloRequest Fixture(int parameters, int scenario) {
    GpuMonteCarloRequest q;
    q.model_type=parameters==4?GpuModelType::Diode4P:parameters==6?GpuModelType::Diode6P:GpuModelType::SDRsRshAlphaRsh2Iph;
    q.n_samples=17; q.noise_seed=12345; q.noise_pct=1.; q.start_perturbation_pct=3.; q.nm_config.max_iter=200;
    auto& l=q.layout; l.n_total=7; l.n_free=parameters; l.dof=96-parameters;
    l.objective=parameters==7?JfmObjective::SignedSigma:JfmObjective::LogLegacy;
    double p[]={1e-10,1.5,2.,1e6,2.,2e5,2e-7};
    if(scenario==1) { p[0]=9.6099738773468413e-9;p[1]=1.4982776147330497;p[2]=7.728195183760085;p[3]=6862.028569848878;p[5]=1e4;p[6]=.03;l.T=330.; }
    if(scenario==2) { p[6]=lm::current(GpuModelType::Diode6P,.4,p,300.,nullptr,true);l.objective=JfmObjective::SignedSigma;l.sigma_abs=1e-12; }
    if(scenario==4) { q.nm_config.max_iter=2;q.start_perturbation_pct=80.; }
    if(scenario==5) { p[0]=1e-28;p[1]=2.;p[2]=1e6;p[3]=1e12;p[5]=1e10;p[6]=1e-12;l.T=150.; }
    if(scenario==6) p[2]=0;
    for(int j=0;j<7;++j) {
        l.fixed_values[j]=p[j];l.free_to_total[j]=j;
        l.min_bounds[j]=p[j]*.1;l.max_bounds[j]=p[j]*10;
        if(scenario==3) { l.min_bounds[j]=p[j]*1.001;l.max_bounds[j]=p[j]*1.002; }
    }
    if(scenario==6) l.max_bounds[2]=.01;
    for(int k=0;k<96;++k) {
        double v=scenario==1?.12+.71*k/95.:scenario==2?.4+(k-48)*1e-9:.02+.7*k/95.;
        q.voltages.push_back(v);q.true_current.push_back(lm::current(q.model_type,v,p,l.T,nullptr,true));
    }
    if(scenario==7) q.true_current[0]=std::numeric_limits<double>::quiet_NaN();
    return q;
}
bool Near(double a,double b) {
    return a==b || (std::isnan(a)&&std::isnan(b)) || (std::isfinite(a)&&std::isfinite(b)&&std::abs(a-b)<=1e-7*std::max(1e-30,std::abs(a)));
}
void Compare(const GpuMonteCarloRequest& q,const GpuMonteCarloOutput& a,const GpuMonteCarloOutput& b) {
    ASSERT_TRUE(a.success)<<a.message;ASSERT_TRUE(b.success)<<b.message;
    ASSERT_EQ(a.results.size(),b.results.size());
    for(size_t i=0;i<a.results.size();++i) {
        SCOPED_TRACE(::testing::Message()<<"sample="<<i);
        const auto& x=a.results[i];const auto& y=b.results[i];
        EXPECT_EQ(x.converged,y.converged);EXPECT_EQ(x.solver_converged,y.solver_converged);
        EXPECT_EQ(x.stop_status,y.stop_status);EXPECT_EQ(x.lm_status,y.lm_status);
        EXPECT_EQ(x.lm_fallback,y.lm_fallback);EXPECT_EQ(x.flat_directions,y.flat_directions);
        EXPECT_EQ(x.linear_points,y.linear_points);EXPECT_EQ(x.log_points,y.log_points);
        EXPECT_TRUE(Near(x.objective_chi2,y.objective_chi2))<<x.objective_chi2<<" / "<<y.objective_chi2;
        EXPECT_TRUE(Near(x.chi2_min,y.chi2_min))<<x.chi2_min<<" / "<<y.chi2_min;
        for(int j=0;j<q.layout.n_free;++j) {
            EXPECT_TRUE(Near(x.best_free_params[j],y.best_free_params[j]))<<"parameter="<<j<<": "<<x.best_free_params[j]<<" / "<<y.best_free_params[j];
            EXPECT_EQ(x.best_free_params[j]==q.layout.min_bounds[j],y.best_free_params[j]==q.layout.min_bounds[j]);
            EXPECT_EQ(x.best_free_params[j]==q.layout.max_bounds[j],y.best_free_params[j]==q.layout.max_bounds[j]);
        }
    }
    for(int j=0;j<q.layout.n_free;++j) {
        std::vector<double> x,y;
        for(size_t i=0;i<a.results.size();++i)if(a.results[i].converged) {
            x.push_back(a.results[i].best_free_params[j]);y.push_back(b.results[i].best_free_params[j]);
        }
        std::sort(x.begin(),x.end());std::sort(y.begin(),y.end());
        for(double p:{.001,.01,.025,.16,.5,.84,.975,.99,.999})if(!x.empty()) {
            const double index=p*(x.size()-1);const auto k=size_t(index);const auto h=std::min(k+1,x.size()-1);
            EXPECT_TRUE(Near(x[k]+(x[h]-x[k])*(index-k),y[k]+(y[h]-y[k])*(index-k)))<<"quantile="<<p<<" parameter="<<j;
        }
    }
}
}

TEST(JFMWpolish, ModelsBoundsCancellationExtremesAndFailures) {
    if(!gpuQueryDevice().available)GTEST_SKIP()<<gpuQueryDevice().message;
    for(int parameters:{4,6,7})for(int scenario=0;scenario<8;++scenario)for(bool useLm:{true,false}) {
        SCOPED_TRACE(::testing::Message()<<"parameters="<<parameters<<" scenario="<<scenario<<" LM="<<useLm);
        auto q=Fixture(parameters,scenario);q.use_lm=useLm;
        if(!useLm)q.nm_config.max_iter=40;
        auto base=gpuRunMonteCarlo(q);q.mixed_precision_w=true;
        Compare(q,base,gpuRunMonteCarlo(q));
    }
}

TEST(JFMWpolish, SeededMonteCarloQuantiles) {
    if(!gpuQueryDevice().available)GTEST_SKIP()<<gpuQueryDevice().message;
    for(int samples:{512,4096})for(int parameters:{4,6,7}) {
        SCOPED_TRACE(::testing::Message()<<parameters<<" samples="<<samples);
        auto q=Fixture(parameters,0);q.n_samples=samples;
        auto base=gpuRunMonteCarlo(q);q.mixed_precision_w=true;
        Compare(q,base,gpuRunMonteCarlo(q));
    }
}

TEST(JFMWpolish, SmallRealRemainderForSanitizers) {
    if(!gpuQueryDevice().available)GTEST_SKIP()<<gpuQueryDevice().message;
    for(int parameters:{4,6,7}) {
        auto q=Fixture(parameters,0);q.mixed_precision_w=true;q.n_samples=17;q.noisy_samples=3;
        q.nm_config.max_iter=40;q.voltages.resize(24);q.true_current.resize(24);
        auto out=gpuRunMonteCarlo(q);ASSERT_TRUE(out.success)<<out.message;
        ASSERT_EQ(out.results.size(),17u);EXPECT_EQ(out.noisy_current.size(),72u);
        for(const auto& r:out.results)EXPECT_EQ(r.n_free,parameters);
    }
}

TEST(JFMWpolish, WideSeedDomainKeepsFp64Equation) {
    for(double L:{-1000.,-745.,-740.,-40.,-39.999,-20.,-1.,0.,1.,1.001,3.,100.,700.,1e10,1e31}) {
        const double a=lm::wlog(L,true),b=lm::wlogMixed(L,true);
        EXPECT_TRUE(std::isfinite(b));EXPECT_NEAR(a,b,2e-14*std::max(1e-300,std::abs(a)))<<L;
    }
    EXPECT_EQ(lm::wlogMixed(-std::numeric_limits<double>::infinity()),0.);
    EXPECT_TRUE(std::isnan(lm::wlogMixed(std::numeric_limits<double>::quiet_NaN())));
}
