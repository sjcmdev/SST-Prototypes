#include <gtest/gtest.h>
#include "ASFixture.hpp"
#include "CVFixture.hpp"
#include "Domain/CapLabWalterLink.hpp"
#include <cstdio>

namespace SST::Prototypes::CapLab {
namespace {
JobContext Context(){return JobContext({}, {}, {}, {}, []{return false;});}
constexpr Id kSample=2;

AnalysisRecord CvRecord(Id id,double temperature,Id sample=kSample,const char* illumination=nullptr,const char* vbiModel="none") {
    auto m=CVFixture::Measurement();m.metadata.id=100+id;m.metadata.sample_id=sample;m.metadata.temperature_K=temperature;
    if(illumination)m.metadata.metadata_variables["Illumination"]=illumination;
    auto context=Context();auto settings=CVFixture::Settings();settings.measurement_id=m.metadata.id;settings.vbi_model=vbiModel;settings.include("vbi_model");
    auto result=AnalyzeCV(m,settings,{},context);
    auto record=result.record;record.id=id;record.sample_id=sample;record.inputs={m.metadata};
    record.present.insert({"id","sample_id","inputs"});return record;
}
AnalysisRecord ArrheniusRecord(Id id,double tLow,double tHigh,Id sample=kSample) {
    AnalysisSettings options;options.type="Arrhenius";options.defect.sample_id=sample;options.defect.name="defect";options.defect.id=77;
    options.present={"type","defect"};
    std::vector<AnalysisMeasurementData> inputs;Id pointId=1;
    for(double t=tLow;t<=tHigh+1e-9;t+=20){
        DefectPoint point;point.id=pointId++;point.temperature_K=t;point.frequency_Hz=1e3*std::exp((t-200)/25);point.enabled=true;
        point.present={"id","temperature_K","frequency_Hz","enabled"};options.defect.points.push_back(point);
        auto m=ASFixture::Measurement({{*point.frequency_Hz,1e-9}},2e-12,t,3,static_cast<Id>(500+pointId));m.metadata.sample_id=sample;inputs.push_back(std::move(m));
    }
    auto context=Context();auto result=AnalyzeArrhenius(options,inputs,context);
    auto record=result.record;record.id=id;record.sample_id=sample;record.inputs.clear();for(const auto& m:inputs)record.inputs.push_back(m.metadata);
    record.present.insert({"id","sample_id","inputs"});return record;
}
std::vector<MeasurementMetadata> AsSelection(std::initializer_list<double> temperatures,const char* illumination=nullptr) {
    std::vector<MeasurementMetadata> out;Id id=900;
    for(double t:temperatures){auto m=ASFixture::Measurement({{1e3,1e-9}},2e-12,t,1,id++);m.metadata.sample_id=kSample;if(illumination)m.metadata.metadata_variables["Illumination"]=illumination;out.push_back(m.metadata);}
    return out;
}
const WalterLinkCandidate* Find(const WalterLinkProposal& p,WalterLinkRole role,Id id){
    for(const auto& c:p.candidates)if(c.role==role && c.id==id)return &c;return nullptr;
}
}

TEST(CapLabWalterLink, OneMatchingSourcePerRoleIsProposedNothingElseIsGuessed) {
    const auto target=MakeWalterLinkTarget(AsSelection({280,300,320}));
    const std::vector<AnalysisRecord> analyses{CvRecord(1,300),ArrheniusRecord(2,260,340)};
    auto cvMeasurement=CVFixture::Measurement().metadata;cvMeasurement.id=101;cvMeasurement.sample_id=kSample;cvMeasurement.temperature_K=300.;
    // the CV fit is at 300 K but the AS selection spans 280..320 K: V_b / E_F carry a temperature condition
    const auto proposal=ProposeWalterLinks(target,analyses,std::vector<MeasurementMetadata>{cvMeasurement},WalterLinkRules{.temperature_tolerance_K=25});
    const auto* cv=Find(proposal,WalterLinkRole::CVFit,1);ASSERT_TRUE(cv);EXPECT_EQ(cv->fit,WalterLinkFit::Compatible)<<cv->reasons.size();
    const auto* arr=Find(proposal,WalterLinkRole::ArrheniusFit,2);ASSERT_TRUE(arr);EXPECT_EQ(arr->fit,WalterLinkFit::Compatible);
    EXPECT_EQ(proposal.proposed.at(WalterLinkRole::CVFit),std::optional<Id>(1));EXPECT_EQ(proposal.proposed.at(WalterLinkRole::ArrheniusFit),std::optional<Id>(2));
    EXPECT_FALSE(proposal.needs_choice.at(WalterLinkRole::CVFit));
    const auto* width=Find(proposal,WalterLinkRole::WidthMeasurement,101);ASSERT_TRUE(width);EXPECT_EQ(width->fit,WalterLinkFit::Compatible);
    EXPECT_FALSE(proposal.proposed.at(WalterLinkRole::DLCPFit).has_value());  // no DLCP fit exists: nothing proposed, nothing invented
    EXPECT_TRUE(CheckWalterLinkChoice(proposal,{.cv_fit_id=1,.arrhenius_fit_id=2,.xd_measurement_id=101}).empty());
    // with the default 2 K tolerance the single 300 K CV is only conditional for a 280..320 K selection
    const auto strict=ProposeWalterLinks(target,analyses,std::vector<MeasurementMetadata>{cvMeasurement});
    const auto* conditional=Find(strict,WalterLinkRole::CVFit,1);ASSERT_TRUE(conditional);EXPECT_EQ(conditional->fit,WalterLinkFit::Conditional);
    EXPECT_NE(conditional->reasons.front().find("tolerance"),std::string::npos);
    EXPECT_FALSE(strict.proposed.at(WalterLinkRole::CVFit).has_value());EXPECT_TRUE(strict.needs_choice.at(WalterLinkRole::CVFit));
}
TEST(CapLabWalterLink, SeveralFittingSourcesRequireAnExplicitChoiceNearestFirst) {
    const auto target=MakeWalterLinkTarget(AsSelection({300}));
    const std::vector<AnalysisRecord> analyses{CvRecord(1,301.5),CvRecord(2,300.2),ArrheniusRecord(3,260,340),ArrheniusRecord(4,260,340)};
    const auto proposal=ProposeWalterLinks(target,analyses,{});
    const auto cv=proposal.For(WalterLinkRole::CVFit);ASSERT_EQ(cv.size(),2u);
    EXPECT_EQ(cv[0]->id,2u);EXPECT_EQ(cv[1]->id,1u);   // nearest temperature first
    EXPECT_TRUE(proposal.needs_choice.at(WalterLinkRole::CVFit));EXPECT_FALSE(proposal.proposed.at(WalterLinkRole::CVFit).has_value());
    EXPECT_TRUE(proposal.needs_choice.at(WalterLinkRole::ArrheniusFit));EXPECT_FALSE(proposal.proposed.at(WalterLinkRole::ArrheniusFit).has_value());
    EXPECT_TRUE(CheckWalterLinkChoice(proposal,{.cv_fit_id=1}).empty());EXPECT_TRUE(CheckWalterLinkChoice(proposal,{.cv_fit_id=2}).empty());
}
TEST(CapLabWalterLink, MismatchedSampleIlluminationStatusAndMissingInputsAreRefused) {
    const auto dark=MakeWalterLinkTarget(AsSelection({300}));
    auto stale=CvRecord(3,300);stale.status="stale";
    auto noFermi=CvRecord(4,300);noFermi.E_F_eV.reset();
    const std::vector<AnalysisRecord> analyses{CvRecord(1,300,/*sample*/9),CvRecord(2,300,kSample,"AM1.5"),stale,noFermi,
        [&]{auto a=ArrheniusRecord(5,260,340);a.fits.clear();return a;}()};
    const auto proposal=ProposeWalterLinks(dark,analyses,{});
    for(Id id:{1u,2u,3u,4u}){const auto* c=Find(proposal,WalterLinkRole::CVFit,id);ASSERT_TRUE(c)<<id;EXPECT_EQ(c->fit,WalterLinkFit::Incompatible)<<id;EXPECT_FALSE(c->reasons.empty());}
    EXPECT_EQ(Find(proposal,WalterLinkRole::ArrheniusFit,5)->fit,WalterLinkFit::Incompatible);
    const auto refusal=CheckWalterLinkChoice(proposal,{.cv_fit_id=2});
    EXPECT_NE(refusal.find("illumination"),std::string::npos)<<refusal;
    EXPECT_FALSE(CheckWalterLinkChoice(proposal,{.cv_fit_id=4242}).empty());          // unknown source
    EXPECT_FALSE(CheckWalterLinkChoice(proposal,{.arrhenius_fit_id=1}).empty());      // right ID, wrong role
    // illuminated AS data accept the illuminated CV and refuse the dark one
    const auto light=MakeWalterLinkTarget(AsSelection({300},"AM1.5"));
    const auto lit=ProposeWalterLinks(light,analyses,{});
    EXPECT_EQ(Find(lit,WalterLinkRole::CVFit,2)->fit,WalterLinkFit::Compatible);
    EXPECT_EQ(Find(lit,WalterLinkRole::CVFit,3)->fit,WalterLinkFit::Incompatible);
}
TEST(CapLabWalterLink, ArrheniusOutsideFitRangeAndTwoPointFitsAreConditional) {
    const auto target=MakeWalterLinkTarget(AsSelection({400}));
    const auto proposal=ProposeWalterLinks(target,std::vector<AnalysisRecord>{ArrheniusRecord(1,260,340),ArrheniusRecord(2,300,320)},{});
    const auto* wide=Find(proposal,WalterLinkRole::ArrheniusFit,1);ASSERT_TRUE(wide);EXPECT_EQ(wide->fit,WalterLinkFit::Conditional);
    EXPECT_NE(wide->reasons.front().find("outside"),std::string::npos);
    const auto* two=Find(proposal,WalterLinkRole::ArrheniusFit,2);ASSERT_TRUE(two);EXPECT_EQ(two->fit,WalterLinkFit::Conditional);
    bool noDof=false;for(const auto& r:two->reasons)noDof|=r.find("degrees of freedom")!=std::string::npos;EXPECT_TRUE(noDof);
    EXPECT_TRUE(proposal.needs_choice.at(WalterLinkRole::ArrheniusFit));
}
TEST(CapLabWalterLink, DlcpNeedsAZeroBiasWidthAndDoesNotMixWithCvWidth) {
    const auto target=MakeWalterLinkTarget(AsSelection({300}));
    AnalysisRecord dlcp;dlcp.id=8;dlcp.sample_id=kSample;dlcp.type="DLCPPolynomial";dlcp.status="valid";
    auto raw=CVFixture::Measurement().metadata;raw.id=60;raw.sample_id=kSample;raw.temperature_K=300.;raw.kind="DLCPRaw";dlcp.inputs={raw};
    AnalysisGroup group;group.bias_V=-0.3;group.x_e_m=1e-6;dlcp.groups.push_back(group);
    auto without=ProposeWalterLinks(target,std::vector<AnalysisRecord>{dlcp},{});
    EXPECT_EQ(Find(without,WalterLinkRole::DLCPFit,8)->fit,WalterLinkFit::Conditional);
    dlcp.groups.front().bias_V=0.;
    const auto with=ProposeWalterLinks(target,std::vector<AnalysisRecord>{dlcp},{});
    EXPECT_EQ(Find(with,WalterLinkRole::DLCPFit,8)->fit,WalterLinkFit::Compatible);
    EXPECT_EQ(with.proposed.at(WalterLinkRole::DLCPFit),std::optional<Id>(8));
    auto cvm=CVFixture::Measurement().metadata;cvm.id=61;cvm.sample_id=kSample;cvm.temperature_K=300.;
    const auto both=ProposeWalterLinks(target,std::vector<AnalysisRecord>{dlcp},std::vector<MeasurementMetadata>{cvm});
    EXPECT_FALSE(CheckWalterLinkChoice(both,{.dlcp_fit_id=8,.xd_measurement_id=61}).empty());   // one width source only
}
TEST(CapLabWalterLink, AppliedChoiceFeedsAWalterRunWithTheLinkedSources) {
    const std::vector<AnalysisRecord> analyses{CvRecord(1,300),ArrheniusRecord(2,260,340)};
    std::vector<AnalysisMeasurementData> as;for(double t:{290.,300.,310.}){auto m=ASFixture::Measurement({{1e3,1e-9}},2e-12,t,1,static_cast<Id>(900+t));m.metadata.sample_id=kSample;as.push_back(std::move(m));}
    std::vector<MeasurementMetadata> selected;for(const auto& m:as)selected.push_back(m.metadata);
    auto cvMeasurement=CVFixture::Measurement();cvMeasurement.metadata.id=101;cvMeasurement.metadata.sample_id=kSample;
    const auto proposal=ProposeWalterLinks(MakeWalterLinkTarget(selected),analyses,std::vector<MeasurementMetadata>{cvMeasurement.metadata},WalterLinkRules{.temperature_tolerance_K=15});
    WalterLinkChoice choice{.cv_fit_id=proposal.proposed.at(WalterLinkRole::CVFit),.arrhenius_fit_id=proposal.proposed.at(WalterLinkRole::ArrheniusFit),
        .xd_measurement_id=proposal.proposed.at(WalterLinkRole::WidthMeasurement)};
    ASSERT_TRUE(choice.cv_fit_id && choice.arrhenius_fit_id && choice.xd_measurement_id);ASSERT_TRUE(CheckWalterLinkChoice(proposal,choice).empty());
    AnalysisSettings options;options.type="Walter";options.measurement_id=as.front().metadata.id;options.material="ProPho-compat";options.xd_policy="linear";options.as_bias_V=0.;
    options.present={"type","measurement_id","material","xd_policy","as_bias_V"};
    ApplyWalterLink(options,choice);
    EXPECT_EQ(options.cv_fit_id,1u);EXPECT_EQ(options.arrhenius_fit_id,2u);EXPECT_EQ(options.xd_source,"CV");EXPECT_EQ(options.xd_measurement_id,101u);
    EXPECT_NE(options.parameter_source.find("CV fit #1"),std::string::npos);EXPECT_NE(options.parameter_source.find("Arrhenius fit #2"),std::string::npos);
    options.source_analyses={analyses[0],analyses[1]};options.include("source_analyses");
    auto context=Context();
    const auto result=AnalyzeWalter(as.front(),options,cvMeasurement,as,{},context);
    ASSERT_EQ(result.record.spectra.size(),3u);EXPECT_EQ(result.record.settings.cv_fit_id,1u);
    EXPECT_NEAR(*result.record.V_b_V,*analyses[0].V_b_V,1e-12);EXPECT_NEAR(*result.record.zeta_s_1_K_2,analyses[1].fits.front().prefactor,1e-9*analyses[1].fits.front().prefactor);
    std::printf("[capauto3] R4 link: V_b=%g V, E_F=%g eV from CV #1; zeta=%g s^-1 K^-2 from Arrhenius #2; %zu spectra\n",*result.record.V_b_V,*result.record.E_F_eV,*result.record.zeta_s_1_K_2,result.record.spectra.size());
}
TEST(CapLabWalterLink, CvWithoutVbiModelIsNotLinked) {
    // Vint alone never feeds Walter: without a named Vbi model (lab setting) the CV fit has no V_b and the link stops.
    const auto target=MakeWalterLinkTarget(AsSelection({300}));
    const std::vector<AnalysisRecord> analyses{CvRecord(1,300,kSample,nullptr,"")};
    ASSERT_FALSE(analyses[0].V_b_V);ASSERT_TRUE(analyses[0].V_int_V);
    const auto proposal=ProposeWalterLinks(target,analyses,std::vector<MeasurementMetadata>{});
    const auto* cv=Find(proposal,WalterLinkRole::CVFit,1);ASSERT_TRUE(cv);EXPECT_EQ(cv->fit,WalterLinkFit::Incompatible);
    EXPECT_FALSE(proposal.proposed.at(WalterLinkRole::CVFit).has_value());
}
}
