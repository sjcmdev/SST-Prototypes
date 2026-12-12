#include <gtest/gtest.h>
#include "AsSeriesFixture.hpp"
#include "ASFixture.hpp"
#include "CVFixture.hpp"
#include "Domain/CapLabBatch.hpp"
#include "IO/LabCvDat.hpp"
#include <cstdio>

namespace SST::Prototypes::CapLab {
namespace {
JobContext Context(bool* cancelled=nullptr){return JobContext({}, {}, {}, {}, [cancelled]{return cancelled && *cancelled;});}
std::vector<MeasurementMetadata> Metadata(const std::vector<AnalysisMeasurementData>& all){
    std::vector<MeasurementMetadata> out;for(const auto& m:all)out.push_back(m.metadata);return out;
}
BatchMeasurementProvider Provider(const std::vector<AnalysisMeasurementData>& all,bool* cancelAfterFetch=nullptr,std::size_t at=0){
    return [&all,cancelAfterFetch,at](Id id){
        for(std::size_t i=0;i<all.size();++i)if(all[i].metadata.id==id){if(cancelAfterFetch && i==at)*cancelAfterFetch=true;return all[i];}
        throw std::invalid_argument("unknown measurement");};
}
AnalysisMeasurementData LabCv(int cell,Id id) {
    const auto path=std::filesystem::path(SST_PROTOTYPE_PYTHON_ROOT).parent_path()/"tests/fixtures/lab_cv"/("cv_100E+3Hz_295K_7_Cell_"+std::to_string(cell)+".dat");
    std::ifstream in(path,std::ios::binary);std::ostringstream text;text<<in.rdbuf();
    const auto table=ParseLabCvDat(text.str());
    AnalysisMeasurementData m;m.metadata.id=id;m.metadata.sample_id=2;m.metadata.area_m2=table.area_m2;m.metadata.variant="V_C";
    m.metadata.frequency_Hz=table.frequency_Hz;m.metadata.temperature_K=table.temperature_K;m.metadata.kind="CVSweep";m.metadata.profile="lab_cv_dat";
    m.metadata.names={"V","C"};m.metadata.units={"V","F"};m.metadata.source=path.filename().string();m.metadata.sha256="lab-cv-"+std::to_string(cell);
    m.metadata.present={"id","sample_id","area_m2","kind","profile","temperature_K","names","units","source","sha256","source_rows","variant","frequency_Hz"};
    std::vector<Id> rows;std::vector<std::size_t> source;
    for(std::size_t i=0;i<table.V.size();++i){rows.push_back(id*1000+i);source.push_back(i+1);}
    m.columns={std::make_shared<const std::vector<double>>(table.V),std::make_shared<const std::vector<double>>(table.C_F)};
    m.rowIds=std::make_shared<const std::vector<Id>>(rows);m.metadata.source_rows=std::make_shared<const std::vector<std::size_t>>(source);
    return m;
}
}

TEST(CapLabBatch, PlanGroupsRealSeriesAndShowsReplicaPolicy) {
    const auto all=AsSeries::LoadAll();ASSERT_EQ(all.size(),34u);
    auto plan=PlanBatch(Metadata(all),BatchRule::ASPeaksGauss,ReplicaPolicy::KeepSeparate);
    ASSERT_EQ(plan.groups.size(),1u);const auto& group=plan.groups.front();
    ASSERT_EQ(group.items.size(),34u);EXPECT_EQ(group.repeated_temperatures,1);EXPECT_EQ(plan.IncludedCount(),34u);
    for(std::size_t i=1;i<group.items.size();++i)EXPECT_LE(*group.items[i-1].temperature_K,*group.items[i].temperature_K);
    int replicas=0;for(const auto& item:group.items){if(item.replica_index){++replicas;EXPECT_DOUBLE_EQ(*item.temperature_K,140.);}}
    EXPECT_EQ(replicas,2);EXPECT_FALSE(plan.warnings.empty());
    ApplyReplicaPolicy(plan,ReplicaPolicy::KeepFirst);EXPECT_EQ(plan.IncludedCount(),33u);
    ApplyReplicaPolicy(plan,ReplicaPolicy::Exclude);EXPECT_EQ(plan.IncludedCount(),32u);
    ApplyReplicaPolicy(plan,ReplicaPolicy::KeepSeparate);EXPECT_EQ(plan.IncludedCount(),34u);
    std::printf("[capauto3] R3 plan #133: %zu items, %d repeated T, included separate/first/exclude = 34/33/32\n",group.items.size(),group.repeated_temperatures);
}
TEST(CapLabBatch, PlanSplitsByBiasIlluminationAndRefusesWrongKindOrMissingTemperature) {
    auto all=AsSeries::LoadAll();auto md=Metadata(all);
    for(std::size_t i=0;i<md.size();++i){if(i<10)md[i].bias_V=0.;else if(i<20)md[i].bias_V=-1.;else md[i].metadata_variables["Illumination"]="AM1.5";}
    md[0].temperature_K.reset();md[0].suggested_temperature_K=100.;
    auto cv=CVFixture::Measurement().metadata;cv.id=900;md.push_back(cv);
    const auto plan=PlanBatch(md,BatchRule::ASPeaksGauss,ReplicaPolicy::KeepSeparate);
    EXPECT_EQ(plan.groups.size(),3u);
    ASSERT_EQ(plan.unusable.size(),1u);EXPECT_EQ(plan.unusable.front().first,900u);
    bool missing=false;for(const auto& g:plan.groups)for(const auto& item:g.items)if(item.measurement_id==md[0].id){missing=!item.included && item.temperature_note.find("T missing")!=std::string::npos && item.temperature_note.find("100")!=std::string::npos;}
    EXPECT_TRUE(missing);
    bool illumination=false;for(const auto& g:plan.groups)illumination|=g.key.illumination=="AM1.5";EXPECT_TRUE(illumination);
    // the CV rule does not accept AS sweeps
    const auto cvPlan=PlanBatch(md,BatchRule::CVAutoRange,ReplicaPolicy::KeepSeparate);
    EXPECT_EQ(cvPlan.unusable.size(),md.size()-1);EXPECT_EQ(cvPlan.groups.size(),1u);
}
TEST(CapLabBatch, SyntheticSeriesRecoversArrheniusFrequenciesPerItem) {
    std::vector<AnalysisMeasurementData> all;std::vector<double> truth;
    for(int k=0;k<5;++k){
        const double t=160+20.*k,ft=ASFixture::SeriesTrueFrequency(t);truth.push_back(ft);
        all.push_back(ASFixture::Measurement({{ft,1e-9}},2e-12,t,static_cast<unsigned>(7+k),static_cast<Id>(10+k)));
    }
    const auto plan=PlanBatch(Metadata(all),BatchRule::ASPeaksGauss,ReplicaPolicy::KeepSeparate);
    ASSERT_EQ(plan.groups.size(),1u);ASSERT_EQ(plan.IncludedCount(),5u);
    auto context=Context();const auto run=RunBatch(plan,BatchRunSettings{},Provider(all),context);
    ASSERT_EQ(run.items.size(),5u);EXPECT_FALSE(run.cancelled);
    for(std::size_t k=0;k<run.items.size();++k){
        const auto& item=run.items[k];ASSERT_EQ(item.status,BatchItemStatus::Ready)<<item.reason;
        ASSERT_EQ(item.components,1);ASSERT_TRUE(item.result);
        EXPECT_NEAR(item.frequency_Hz[0]/truth[k],1.,0.03);EXPECT_GT(item.ln_frequency_standard_error[0],0.);
        EXPECT_NEAR(*item.temperature_K,160+20.*k,1e-12);
    }
    EXPECT_EQ(run.ready,5);EXPECT_EQ(run.refused,0);
    // each item is analysed alone: the result of item k does not depend on the other items
    auto alone=Context();const auto only=AnalyzeAS(all[2],[&]{auto s=AnalysisSettings{};s.type="AS";s.measurement_id=all[2].metadata.id;s.peak_detection=ASPeakSettings{};s.gaussian_fit=ASGaussianSettings{};
        s.present={"type","measurement_id","peak_detection","gaussian_fit"};return s;}(),alone);
    EXPECT_DOUBLE_EQ(only.record.gaussian_fit->components.front().frequency_Hz,run.items[2].frequency_Hz[0]);
}
TEST(CapLabBatch, RefusesWithReasonAndKeepsFinishedItemsOnCancel) {
    std::vector<AnalysisMeasurementData> all;
    for(int k=0;k<4;++k)all.push_back(ASFixture::Measurement({{2e3*(k+1),1e-9}},2e-12,200+10.*k,static_cast<unsigned>(3+k),static_cast<Id>(20+k)));
    {   // duplicate frequency: the item is refused, the others still run
        auto bad=all;auto f=*bad[1].columns[0];f[5]=f[4];bad[1].columns[0]=std::make_shared<const std::vector<double>>(f);
        const auto plan=PlanBatch(Metadata(bad),BatchRule::ASPeaksGauss,ReplicaPolicy::KeepSeparate);auto context=Context();
        const auto run=RunBatch(plan,BatchRunSettings{},Provider(bad),context);
        ASSERT_EQ(run.items.size(),4u);EXPECT_EQ(run.items[1].status,BatchItemStatus::Refused);EXPECT_NE(run.items[1].reason.find("duplicate"),std::string::npos);
        EXPECT_FALSE(run.items[1].result);EXPECT_EQ(run.refused,1);EXPECT_EQ(run.ready,3);
    }
    {   // Stop while item 2 is being fetched: items 0 and 1 stay, 2 and 3 are cancelled
        bool cancelled=false;auto context=Context(&cancelled);
        const auto plan=PlanBatch(Metadata(all),BatchRule::ASPeaksGauss,ReplicaPolicy::KeepSeparate);
        const auto run=RunBatch(plan,BatchRunSettings{},Provider(all,&cancelled,2),context);
        ASSERT_EQ(run.items.size(),4u);EXPECT_TRUE(run.cancelled);
        EXPECT_EQ(run.items[0].status,BatchItemStatus::Ready);EXPECT_EQ(run.items[1].status,BatchItemStatus::Ready);
        EXPECT_TRUE(run.items[0].result && run.items[1].result);
        EXPECT_EQ(run.items[2].status,BatchItemStatus::Cancelled);EXPECT_EQ(run.items[3].status,BatchItemStatus::Cancelled);
    }
    {   // CV: no material selected -> every item is refused with the reason, nothing is guessed
        const std::vector<AnalysisMeasurementData> list{CVFixture::Measurement()};
        const auto plan=PlanBatch(Metadata(list),BatchRule::CVAutoRange,ReplicaPolicy::KeepSeparate);auto context=Context();
        const auto run=RunBatch(plan,BatchRunSettings{},Provider(list),context);
        ASSERT_EQ(run.items.size(),1u);EXPECT_EQ(run.items[0].status,BatchItemStatus::Refused);EXPECT_FALSE(run.items[0].reason.empty());
    }
}
TEST(CapLabBatch, SyntheticCvSeriesRunsEachItemOwnWindow) {
    std::vector<AnalysisMeasurementData> all;
    for(int k=0;k<3;++k){auto m=CVFixture::Measurement(41+10*k);m.metadata.id=30+k;m.metadata.temperature_K=280+10.*k;all.push_back(std::move(m));}
    BatchRunSettings settings;settings.cv=CVFixture::Settings();
    const auto plan=PlanBatch(Metadata(all),BatchRule::CVAutoRange,ReplicaPolicy::KeepSeparate);
    ASSERT_EQ(plan.groups.size(),1u);
    auto context=Context();const auto run=RunBatch(plan,settings,Provider(all),context);
    ASSERT_EQ(run.items.size(),3u);
    for(const auto& item:run.items){
        ASSERT_EQ(item.status,BatchItemStatus::Ready)<<item.reason;ASSERT_TRUE(item.result);
        EXPECT_NEAR(*item.N_m3/1e21,1.,1e-6);EXPECT_NEAR(*item.V_int_V,.8,1e-9);EXPECT_EQ(item.result->record.type,"CV");
    }
}
TEST(CapLabBatch, RealLabCvFilesAreRepeatedAcquisitionsAndRunWithoutMergingThem) {
    std::vector<AnalysisMeasurementData> all;for(int cell=1;cell<=3;++cell)all.push_back(LabCv(cell,static_cast<Id>(40+cell)));
    const auto plan=PlanBatch(Metadata(all),BatchRule::CVAutoRange,ReplicaPolicy::KeepSeparate);
    ASSERT_EQ(plan.groups.size(),1u);EXPECT_EQ(plan.groups[0].repeated_temperatures,1);
    for(std::size_t i=0;i<3;++i)EXPECT_EQ(plan.groups[0].items[i].replica_index,static_cast<int>(i)+1);
    BatchRunSettings settings;settings.cv=CVFixture::Settings();settings.cv.range_V={-2,.8};
    auto context=Context();const auto run=RunBatch(plan,settings,Provider(all),context);
    ASSERT_EQ(run.items.size(),3u);
    for(const auto& item:run.items){
        EXPECT_NE(item.status,BatchItemStatus::Pending);
        if(item.status==BatchItemStatus::Refused)EXPECT_FALSE(item.reason.empty());
        std::printf("[capauto3] R3 lab CV id %llu: %s; N=%s m^-3 Vb=%s V; %s\n",static_cast<unsigned long long>(item.measurement_id),BatchStatusName(item.status),
            PhysicalText(item.N_m3).c_str(),PhysicalText(item.V_int_V).c_str(),item.reason.c_str());
    }
}
TEST(CapLabBatch, RealSeries133RunsEveryTemperatureIndependently) {
    const auto all=AsSeries::LoadAll();
    const auto plan=PlanBatch(Metadata(all),BatchRule::ASPeaksGauss,ReplicaPolicy::KeepSeparate);
    auto context=Context();const auto run=RunBatch(plan,BatchRunSettings{},Provider(all),context);
    ASSERT_EQ(run.items.size(),34u);EXPECT_FALSE(run.cancelled);EXPECT_EQ(run.ready+run.needs_decision+run.refused,34);
    int components=0;
    for(const auto& item:run.items){
        EXPECT_NE(item.status,BatchItemStatus::Pending);
        if(item.status==BatchItemStatus::Refused)EXPECT_FALSE(item.reason.empty());
        if(item.status==BatchItemStatus::Ready){
            ASSERT_TRUE(item.result);ASSERT_GE(item.components,1);components+=item.components;
            for(std::size_t c=0;c<item.frequency_Hz.size();++c){EXPECT_TRUE(std::isfinite(item.frequency_Hz[c]) && item.frequency_Hz[c]>0);EXPECT_GT(item.ln_frequency_standard_error[c],0.);}
        }
        std::printf("[capauto3] R3 #133 %6.1f K: %-14s comps=%d f_t=%s | %s\n",*item.temperature_K,BatchStatusName(item.status),item.components,
            item.frequency_Hz.empty()?"-":PhysicalText(item.frequency_Hz.front()).c_str(),item.reason.c_str());
    }
    std::printf("[capauto3] R3 #133 summary: ready %d, needs decision %d, refused %d, ready components %d\n",run.ready,run.needs_decision,run.refused,components);
}
}
