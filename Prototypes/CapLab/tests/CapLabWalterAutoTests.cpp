#include <gtest/gtest.h>
#include "ASFixture.hpp"
#include "AsSeriesFixture.hpp"
#include "Domain/CapLabWalterAuto.hpp"
#include <cmath>
#include <cstdio>

namespace SST::Prototypes::CapLab {
namespace {
JobContext Context(){return JobContext({}, {}, {}, {}, []{return false;});}
AnalysisSettings ManualWalter(Id measurement) {
    AnalysisSettings o;o.type="Walter";o.measurement_id=measurement;o.xd_source="manual";o.xd_manual_m=3e-7;o.xd_description="test width";
    o.V_b_V=0.8;o.E_F_eV=0.2;o.zeta_s_1_K_2=1e8;o.parameter_source="synthetic test parameters";o.material="ProPho-compat";
    o.present={"type","measurement_id","xd_source","xd_manual_m","xd_description","V_b_V","E_F_eV","zeta_s_1_K_2","parameter_source","material"};
    return o;
}
std::vector<AnalysisMeasurementData> Series(double noiseC,unsigned seed0=3) {
    std::vector<AnalysisMeasurementData> out;
    for(int k=0;k<3;++k){auto m=ASFixture::MeasurementFrom({{2e3*(k+1),1e-9}},noiseC,250.+20*k,seed0+k,static_cast<Id>(10+k));m.metadata.sample_id=1;out.push_back(std::move(m));}
    return out;
}
}

TEST(CapLabWalterAuto, BandsAreAlignedDeterministicAndSayWhatTheyCover) {
    const auto series=Series(2e-12);
    WalterAutoSettings settings;settings.smoothing.method="Savitzky-Golay";settings.smoothing.window=7;settings.smoothing.degree=3;settings.realizations=32;
    auto context=Context();
    const auto a=RunWalterAuto(series.front(),ManualWalter(series.front().metadata.id),series.front(),series,settings,context);
    const auto b=RunWalterAuto(series.front(),ManualWalter(series.front().metadata.id),series.front(),series,settings,context);
    ASSERT_EQ(a.result.record.spectra.size(),series.size());ASSERT_EQ(a.bands.size(),series.size());ASSERT_EQ(a.windows.size(),series.size());
    for(std::size_t i=0;i<a.bands.size();++i) {
        const auto& band=a.bands[i];
        ASSERT_EQ(band.row_ids.size(),band.lower.size());EXPECT_GT(band.sigma_C_F,0.);
        int withBand=0;
        for(std::size_t k=0;k<band.lower.size();++k) {
            if(!std::isfinite(band.lower[k]))continue;
            ++withBand;EXPECT_LE(band.lower[k],band.upper[k]);
            EXPECT_EQ(band.lower[k],b.bands[i].lower[k]);EXPECT_EQ(band.upper[k],b.bands[i].upper[k]);   // fixed seed: identical
        }
        std::printf("[capauto3] R9 synthetic %g K: sigma_C=%.3g F, %d/%zu points with band, %d unstable\n",band.temperature_K,band.sigma_C_F,withBand,band.lower.size(),band.unstable_points);
    }
    bool disclosed=false;for(const auto& w:a.warnings)disclosed|=w.find("capacitance noise only")!=std::string::npos;
    EXPECT_TRUE(disclosed);
}

TEST(CapLabWalterAuto, MoreNoiseWidensTheBandAndSmoothingNarrowsIt) {
    auto width=[](double noiseC,int window) {
        const auto series=Series(2e-12);WalterAutoSettings s;s.realizations=24;s.sigma_C_F=noiseC;   // same data, only the assumed noise changes
        if(window){s.smoothing.method="Savitzky-Golay";s.smoothing.window=window;s.smoothing.degree=3;}
        auto context=Context();const auto r=RunWalterAuto(series.front(),ManualWalter(series.front().metadata.id),series.front(),series,s,context);
        double total=0;int count=0;
        for(const auto& band:r.bands)for(std::size_t k=0;k<band.lower.size();++k)if(std::isfinite(band.lower[k]) && std::isfinite(band.upper[k]) ){total+=band.upper[k]-band.lower[k];++count;}
        return count?total/count:std::numeric_limits<double>::quiet_NaN();
    };
    const double low=width(1e-12,0),high=width(4e-12,0),smoothed=width(4e-12,9);
    std::printf("[capauto3] R9 mean band width [cm^-3 eV^-1]: sigma 1e-12 %.3g, 4e-12 %.3g, 4e-12 smoothed (SG 9) %.3g\n",low,high,smoothed);
    ASSERT_TRUE(std::isfinite(low) && std::isfinite(high) && std::isfinite(smoothed));
    EXPECT_GT(high,low);EXPECT_LT(smoothed,high);
}

TEST(CapLabWalterAuto, InvalidSettingsAndSmoothingAreRefusedNotGuessed) {
    const auto series=Series(2e-12);auto context=Context();WalterAutoSettings s;s.realizations=2;
    EXPECT_THROW(RunWalterAuto(series.front(),ManualWalter(10),series.front(),series,s,context),std::invalid_argument);
    s.realizations=16;s.smoothing.method="Savitzky-Golay";s.smoothing.window=4;s.smoothing.degree=2;
    EXPECT_THROW(RunWalterAuto(series.front(),ManualWalter(10),series.front(),series,s,context),std::invalid_argument);
    s.smoothing.method="median";EXPECT_THROW(SmoothCapacitance(series.front(),s.smoothing),std::invalid_argument);
}

TEST(CapLabWalterAuto, CancelStopsTheRun) {
    const auto series=Series(2e-12);WalterAutoSettings s;s.realizations=16;
    JobContext cancelled({}, {}, {}, {}, []{return true;});
    EXPECT_THROW(RunWalterAuto(series.front(),ManualWalter(10),series.front(),series,s,cancelled),JobCancelledException);
}

TEST(CapLabWalterAuto, RealSeries133SmoothedWalterWithBands) {
    const auto real=AsSeries::LoadAll();
    std::vector<AnalysisMeasurementData> chosen;
    for(const auto& m:real)if(m.metadata.temperature_K && (std::abs(*m.metadata.temperature_K-140)<0.6 || std::abs(*m.metadata.temperature_K-200)<0.6 || std::abs(*m.metadata.temperature_K-260)<0.6))chosen.push_back(m);
    ASSERT_GE(chosen.size(),1u);
    WalterAutoSettings s;s.smoothing.method="Savitzky-Golay";s.smoothing.window=9;s.smoothing.degree=3;s.realizations=24;
    for(auto& m:chosen)m.metadata.sample_id=1;
    auto context=Context();
    const auto r=RunWalterAuto(chosen.front(),ManualWalter(chosen.front().metadata.id),chosen.front(),chosen,s,context);
    ASSERT_EQ(r.bands.size(),chosen.size());
    for(std::size_t i=0;i<r.bands.size();++i) {
        const auto& band=r.bands[i];int withBand=0;for(double v:band.lower)withBand+=std::isfinite(v);
        std::printf("[capauto3] R9 #133 %g K: %d/%zu points with band, %d unstable, window %s [%.3g, %.3g] eV%s\n",band.temperature_K,withBand,band.lower.size(),band.unstable_points,
            r.windows[i].found?"found":"none",r.windows[i].lo_eV,r.windows[i].hi_eV,r.windows[i].partial?" (partial)":"");
    }
}
}
