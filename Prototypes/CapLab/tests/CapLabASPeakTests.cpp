#include <gtest/gtest.h>
#include "ASFixture.hpp"
#include "Domain/CapLabASPeaks.hpp"
#include "Domain/CapLabSpectroscopy.hpp"
#include <sst/math/gaussian_sum.hpp>
#include <cmath>
#include <numbers>
#include <random>

namespace SST::Prototypes::CapLab {
namespace {
JobContext Context(){return JobContext({}, {}, {}, {}, []{return false;});}

struct Spectrum { std::vector<double> f,y; };
// Sum of Gaussians in ln f (sigma in ln units) plus white noise; deterministic seed.
Spectrum Gaussians(std::initializer_list<sst::math::GaussianComponent> truth,double noise,unsigned seed,int n=70,double lo=1e2,double hi=1e7) {
    std::mt19937 rng(seed);std::normal_distribution<double> gauss(0,1);Spectrum s;
    const std::vector<sst::math::GaussianComponent> parts(truth);
    for(int i=0;i<n;++i){
        const double f=lo*std::pow(hi/lo,static_cast<double>(i)/(n-1));
        s.f.push_back(f);s.y.push_back(sst::math::gaussianSumValue(parts,0,std::log(f))+noise*gauss(rng));
    }
    return s;
}
AnalysisSettings ASSettings(bool peaks,bool gaussian) {
    AnalysisSettings o;o.type="AS";o.measurement_id=1;o.present={"type","measurement_id"};
    if(peaks){o.peak_detection=ASPeakSettings{};o.include("peak_detection");}
    if(gaussian){o.gaussian_fit=ASGaussianSettings{};o.include("gaussian_fit");}
    return o;
}
}

TEST(CapLabASPeaks, AcceptsRealPeaksRejectsNoiseSpikesAndEdges) {
    auto s=Gaussians({{1.0,std::log(1e3),0.8},{.7,std::log(1e5),0.8}},0.01,3);
    s.y[28]+=0.35;                 // one-sample spike: narrow and not stable under smoothing
    const auto detection=DetectASPeaks(s.f,s.y,ASPeakSettings{});
    EXPECT_NEAR(detection.noise_sigma,0.01,0.004);
    int accepted=0;bool near3=false,near5=false,spikeRejected=false;
    for(const auto& p:detection.peaks){
        if(p.accepted){++accepted;near3|=std::abs(std::log(p.frequency_Hz/1e3))<0.1;near5|=std::abs(std::log(p.frequency_Hz/1e5))<0.1;}
        else if(p.index>=27 && p.index<=29)spikeRejected=!p.reason.empty();
    }
    EXPECT_EQ(accepted,2);EXPECT_TRUE(near3);EXPECT_TRUE(near5);EXPECT_TRUE(spikeRejected);
    // pure noise: nothing is accepted, every rejection carries a reason
    const auto noise=Gaussians({},0.01,9);const auto none=DetectASPeaks(noise.f,noise.y,ASPeakSettings{});
    for(const auto& p:none.peaks){EXPECT_FALSE(p.accepted);EXPECT_FALSE(p.reason.empty());}
    // a peak sitting on the data edge (almost no prominence on one side) is refused
    auto edge=Gaussians({{1.0,std::log(1.1e2),0.8}},0.005,5);
    for(const auto& p:DetectASPeaks(edge.f,edge.y,ASPeakSettings{}).peaks)EXPECT_FALSE(p.accepted);
}

TEST(CapLabASPeaks, BicSelectsComponentCountAndCovarianceCoversTruth) {
    const auto s=Gaussians({{1.0,std::log(1e3),0.8},{.7,std::log(1e5),0.8}},0.01,3);
    const auto detection=DetectASPeaks(s.f,s.y,ASPeakSettings{});
    const auto fit=FitASGaussians(s.f,s.y,detection,ASGaussianSettings{});
    ASSERT_EQ(fit.status,"ok");ASSERT_EQ(fit.components_selected,2);EXPECT_EQ(fit.selection,"BIC");
    ASSERT_EQ(fit.components.size(),2u);
    const double truth[2]{1e3,1e5};
    for(int i=0;i<2;++i){
        ASSERT_TRUE(fit.components[i].ln_frequency_standard_error);
        EXPECT_LT(std::abs(std::log(fit.components[i].frequency_Hz/truth[i])),4*(*fit.components[i].ln_frequency_standard_error));
        EXPECT_GT(*fit.components[i].ln_frequency_standard_error,0.);
        EXPECT_NEAR(*fit.components[i].frequency_standard_error_Hz,fit.components[i].frequency_Hz*(*fit.components[i].ln_frequency_standard_error),1e-9*fit.components[i].frequency_Hz);
    }
    EXPECT_LT(fit.components[0].frequency_Hz,fit.components[1].frequency_Hz);
    EXPECT_EQ(fit.covariance_status,"available");ASSERT_TRUE(fit.covariance);EXPECT_EQ(fit.covariance->size(),36u);
    ASSERT_GE(fit.bic_by_count.size(),2u);EXPECT_LT(fit.bic_by_count[1],fit.bic_by_count[0]);
}

TEST(CapLabASPeaks, ManualRemoveAddAndRefusals) {
    const auto s=Gaussians({{1.0,std::log(1e3),0.8},{.7,std::log(1e5),0.8}},0.01,3);
    const auto detection=DetectASPeaks(s.f,s.y,ASPeakSettings{});
    ASGaussianSettings manual;manual.component_frequencies_Hz={1e3};
    const auto one=FitASGaussians(s.f,s.y,detection,manual);
    ASSERT_EQ(one.status,"ok");EXPECT_EQ(one.components_selected,1);EXPECT_EQ(one.selection,"manual");
    manual.component_frequencies_Hz={1e3,1e5};
    const auto two=FitASGaussians(s.f,s.y,detection,manual);
    ASSERT_EQ(two.components_selected,2);EXPECT_LT(two.rss,one.rss/10);
    // no accepted peak and no manual list: refuse instead of inventing a start
    const auto noise=Gaussians({},0.01,9);const auto none=DetectASPeaks(noise.f,noise.y,ASPeakSettings{});
    EXPECT_EQ(FitASGaussians(noise.f,noise.y,none,ASGaussianSettings{}).status,"no_peaks");
    manual.component_frequencies_Hz={-5.};
    EXPECT_EQ(FitASGaussians(s.f,s.y,detection,manual).status,"fit_failed");
    // cancellation is reported, not thrown
    ASGaussianSettings automatic;
    EXPECT_EQ(FitASGaussians(s.f,s.y,detection,automatic,[]{return true;}).status,"cancelled");
}

TEST(CapLabASPeaks, AnalyzeASEndToEndNoMutationAndLegacyUnchanged) {
    auto context=Context();
    const auto m=ASFixture::Measurement({{2e3,1e-9},{3e5,8e-10}},2e-12,200,5);const auto columns=m.columns;
    const auto legacy=AnalyzeAS(m,ASSettings(false,false),context);
    for(const auto& c:legacy.record.candidates){EXPECT_FALSE(c.accepted);EXPECT_FALSE(c.ln_frequency_standard_error);}
    EXPECT_FALSE(legacy.record.gaussian_fit);
    const auto result=AnalyzeAS(m,ASSettings(true,true),context);
    EXPECT_EQ(m.columns,columns);
    ASSERT_TRUE(result.record.gaussian_fit);const auto& fit=*result.record.gaussian_fit;
    ASSERT_EQ(fit.status,"ok");ASSERT_EQ(fit.components_selected,2);
    // sech^2 is symmetric in ln f, so the Gaussian mean recovers the relaxation frequency
    EXPECT_NEAR(fit.components[0].frequency_Hz/2e3,1.,0.03);EXPECT_NEAR(fit.components[1].frequency_Hz/3e5,1.,0.03);
    int gaussianCandidates=0;
    for(const auto& c:result.record.candidates)if(c.provenance.starts_with("Gaussian component")){++gaussianCandidates;ASSERT_TRUE(c.ln_frequency_standard_error);}
    EXPECT_EQ(gaussianCandidates,2);
    EXPECT_GE(result.plots.size(),5u);
}

TEST(CapLabASPeaks, ArrheniusWeightsPointsByGaussianSigma) {
    auto context=Context();
    // f = prefactor*T^2*exp(-Ea/kT)/(2 pi): Ea = 0.30 eV, omega-T2 intercept ln(1e10)
    auto point=[](Id id,double t,std::optional<double> sigma){
        DefectPoint p;p.id=id;p.enabled=true;p.temperature_K=t;
        const double omega=1e10*t*t*std::exp(-0.30/(8.617333262e-5*t));p.frequency_Hz=omega/(2*std::numbers::pi);
        p.ln_frequency_standard_error=sigma;
        p.present={"id","temperature_K","frequency_Hz","enabled","provenance"};if(sigma)p.present.insert("ln_frequency_standard_error");return p;
    };
    AnalysisSettings o;o.type="Arrhenius";o.defect.id=7;o.defect.sample_id=2;o.defect.name="D";
    for(int i=0;i<5;++i)o.defect.points.push_back(point(10+i,180+15*i,0.05));
    o.models={"omega-T2"};o.present={"type","models","defect"};
    const auto weighted=AnalyzeArrhenius(o,{},context);
    ASSERT_EQ(weighted.record.fits.size(),1u);const auto& w=weighted.record.fits[0];
    EXPECT_NEAR(w.E_a_eV,0.30,1e-6);EXPECT_TRUE(w.E_a_standard_error_eV);
    EXPECT_NE(w.covariance_scaling.find("absolute"),std::string::npos);
    // absolute sigma: E_a SE scales with the supplied ln f sigma, not with the (zero) scatter
    auto doubled=o;for(auto& p:doubled.defect.points)p.ln_frequency_standard_error=0.10;
    const auto d=AnalyzeArrhenius(doubled,{},context);
    EXPECT_NEAR(*d.record.fits[0].E_a_standard_error_eV/(*w.E_a_standard_error_eV),2.,1e-6);
    // one point without sigma: back to the residual-variance fit
    auto mixed=o;mixed.defect.points[2].ln_frequency_standard_error=std::nullopt;
    const auto u=AnalyzeArrhenius(mixed,{},context);
    EXPECT_NE(u.record.fits[0].covariance_scaling.find("relative"),std::string::npos);
}
}
