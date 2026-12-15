#include <gtest/gtest.h>
#include "CVFixture.hpp"
#include "IO/PythonSession.hpp"
#include "Core/IO/TextFileIO.hpp"
#include "Core/Diagnostics/LocalDiagnostics.hpp"
#include "IO/LabCvDat.hpp"
#include <filesystem>
#include <fstream>
#include <sstream>
#include "sst/plotlab/host/GraphExportUi.hpp"

namespace SST::Prototypes::CapLab {
namespace {
JobContext Context(){return JobContext({}, {}, {}, {}, []{return false;});}
void Replace(AnalysisMeasurementData& m,int col,std::vector<double> data){m.columns[col]=std::make_shared<const std::vector<double>>(std::move(data));}
bool HasText(const std::vector<std::string>& lines,std::string_view text){return std::any_of(lines.begin(),lines.end(),[&](const auto& l){return l.find(text)!=std::string::npos;});}
bool HasDiagnostic(const AnalysisRecord& r,std::string_view text){return std::any_of(r.diagnostics.begin(),r.diagnostics.end(),[&](const auto& d){return AnalysisDiagnosticMessage(d).find(text)!=std::string::npos;});}
// Lab C-V program layout: A = 47.5 mm^2, eps_r 10 (ProPho-compat), T 295.12 K, f 100 kHz, Wait 0 ms, one sweep -2 -> 0.8 V.
AnalysisMeasurementData LabMeasurement(std::vector<double> v,std::vector<double> c,double area,double temperature,double frequency,std::optional<double> wait) {
    AnalysisMeasurementData m;m.metadata.id=1;m.metadata.sample_id=2;m.metadata.area_m2=area;m.metadata.temperature_K=temperature;m.metadata.frequency_Hz=frequency;
    m.metadata.variant="V_C";m.metadata.kind="CVSweep";m.metadata.profile="lab_cv_dat";m.metadata.names={"V","C"};m.metadata.units={"V","F"};m.metadata.source="lab.dat";m.metadata.sha256="lab";
    m.metadata.present={"id","sample_id","area_m2","kind","profile","temperature_K","names","units","source","sha256","source_rows","variant","frequency_Hz"};
    if(wait)m.metadata.extensions["wait_ms"]=ImportExtensionValue{*wait};
    std::vector<Id> rows;std::vector<std::size_t> source;for(std::size_t i=0;i<v.size();++i){rows.push_back(1+i);source.push_back(4+i);}
    m.columns={std::make_shared<const std::vector<double>>(std::move(v)),std::make_shared<const std::vector<double>>(std::move(c))};
    m.rowIds=std::make_shared<const std::vector<Id>>(std::move(rows));m.metadata.source_rows=std::make_shared<const std::vector<std::size_t>>(std::move(source));return m;
}
AnalysisMeasurementData LabCell(int cell) {
    const auto path=std::filesystem::path(SST_PROTOTYPE_PYTHON_ROOT).parent_path()/"tests/fixtures/lab_cv"/("cv_100E+3Hz_295K_7_Cell_"+std::to_string(cell)+".dat");
    std::ifstream in(path,std::ios::binary);std::ostringstream text;text<<in.rdbuf();const auto t=ParseLabCvDat(text.str());
    return LabMeasurement(t.V,t.C_F,t.area_m2,t.temperature_K,t.frequency_Hz,t.wait_ms);
}
AnalysisSettings LabSettings() {auto o=CVFixture::Settings();o.range_V={-2.,.8};return o;}
}
TEST(CapLabAutoCV, SyntheticPhysicsCandidatesNoMutationAndManualParity) {
    auto m=CVFixture::Measurement();const auto columns=m.columns;auto o=CVFixture::Settings();auto context=Context();
    const auto proposal=SuggestCVRange(m,o,context);ASSERT_EQ(proposal.status,CVProposalStatus::Ready);ASSERT_GT(proposal.candidates.size(),1);
    EXPECT_LE(proposal.scanned_windows,o.cv_range->max_windows);EXPECT_EQ(m.columns,columns);EXPECT_FALSE(o.cv_range->first_row_id);
    for(const auto& c:proposal.candidates) {EXPECT_NEAR(c.N_m3/1e21,1.,1e-6);EXPECT_NEAR(c.V_int_V,.8,1e-12);EXPECT_GT(c.extrapolation_V,0);EXPECT_TRUE(c.quality.admissible);EXPECT_GT(c.quality.neighbors,0);}
    const auto& c=proposal.candidates.front();const auto manual=AnalyzeCV(m,c.settings,{},context);
    EXPECT_DOUBLE_EQ(*manual.record.N_m3,c.N_m3);EXPECT_DOUBLE_EQ(*manual.record.V_int_V,c.V_int_V);EXPECT_EQ(manual.record.status,"valid");
    EXPECT_TRUE(proposal.conditional);EXPECT_FALSE(manual.record.V_b_V);EXPECT_FALSE(manual.record.contains("V_b_V"));  // accepting a range never confirms a physical Vbi
}
TEST(CapLabAutoCV, CurvatureNoiseOutlierAndNonMonotonicQuality) {
    auto context=Context();auto o=CVFixture::Settings();
    EXPECT_EQ(SuggestCVRange(CVFixture::Measurement(61,0,.0001),o,context).status,CVProposalStatus::Ready);
    o.cv_range->min_span_V=1.;EXPECT_EQ(SuggestCVRange(CVFixture::Measurement(61,5),o,context).status,CVProposalStatus::NeedsInput);
    o=CVFixture::Settings();auto m=CVFixture::Measurement(81);auto c=*m.columns[1];c[40]*=1.8;Replace(m,1,c);
    const auto proposal=SuggestCVRange(m,o,context);ASSERT_EQ(proposal.status,CVProposalStatus::Ready);
    // Quality has two disjoint good regions separated by an outlier; a monotonic boundary search would miss one.
    bool left=false,right=false;for(const auto& candidate:proposal.candidates){left|=candidate.settings.range_V[1]<0;right|=candidate.settings.range_V[0]>0;}
    EXPECT_TRUE(left);EXPECT_TRUE(right);EXPECT_EQ(m.columns[1]->at(40),c[40]);
}
TEST(CapLabAutoCV, RefusesMissingGeometryPermittivityUnitsAndBadThresholds) {
    auto context=Context();auto o=CVFixture::Settings();auto m=CVFixture::Measurement();
    m.metadata.area_m2.reset();EXPECT_EQ(SuggestCVRange(m,o,context).status,CVProposalStatus::NeedsInput);
    m=CVFixture::Measurement();o.material="project";o.project_material.source="explicit fixture";EXPECT_EQ(SuggestCVRange(m,o,context).status,CVProposalStatus::NeedsInput);
    o.project_material.eps_r=1e-300;EXPECT_EQ(SuggestCVRange(m,o,context).status,CVProposalStatus::NeedsInput);
    o=CVFixture::Settings();m.metadata.units[1]="nF";EXPECT_EQ(SuggestCVRange(m,o,context).status,CVProposalStatus::NeedsInput);
    m=CVFixture::Measurement();o.cv_range->max_windows=100000;EXPECT_EQ(SuggestCVRange(m,o,context).status,CVProposalStatus::NeedsInput);
    o=CVFixture::Settings();o.excluded_row_ids={99999};EXPECT_EQ(SuggestCVRange(m,o,context).status,CVProposalStatus::NeedsInput);
}
TEST(CapLabAutoCV, SignCapacitanceSpanAndDuplicateGuards) {
    auto context=Context();auto o=CVFixture::Settings();auto m=CVFixture::Measurement();auto v=*m.columns[0];v[4]=v[3];Replace(m,0,v);
    EXPECT_EQ(SuggestCVRange(m,o,context).status,CVProposalStatus::NeedsInput);
    m=CVFixture::Measurement();auto c=*m.columns[1];c[7]=-c[7];Replace(m,1,c);{const auto p=SuggestCVRange(m,o,context);EXPECT_EQ(p.status,CVProposalStatus::NeedsInput);  // negative C hidden by a positive (A/C)^2 refuses
        bool flagged=false;for(const auto& r:p.reasons)flagged|=r.find("raw C <= 0 (row 107)")!=std::string::npos;EXPECT_TRUE(flagged);EXPECT_TRUE(p.candidates.empty());}
    o.excluded_row_ids={m.rowIds->at(7)};EXPECT_EQ(SuggestCVRange(m,o,context).status,CVProposalStatus::Ready);
    o=CVFixture::Settings();m=CVFixture::Measurement();c=*m.columns[1];std::reverse(c.begin(),c.end());Replace(m,1,c);EXPECT_EQ(SuggestCVRange(m,o,context).status,CVProposalStatus::NeedsInput);
    m=CVFixture::Measurement(5);EXPECT_EQ(SuggestCVRange(m,o,context).status,CVProposalStatus::NeedsInput);
    o.cv_range->min_span_V=2;EXPECT_EQ(SuggestCVRange(CVFixture::Measurement(),o,context).status,CVProposalStatus::NeedsInput);
}
TEST(CapLabAutoCV, ReverseHysteresisRequiresExplicitBranch) {
    auto context=Context();auto o=CVFixture::Settings();auto m=CVFixture::Measurement();
    auto v=*m.columns[0],c=*m.columns[1];std::reverse(v.begin(),v.end());std::reverse(c.begin(),c.end());Replace(m,0,v);Replace(m,1,c);
    const auto reverse=SuggestCVRange(m,o,context);ASSERT_EQ(reverse.status,CVProposalStatus::Ready);EXPECT_NEAR(reverse.candidates[0].V_int_V,.8,1e-12);
    auto rows=*m.rowIds;for(int i=1;i<=40;++i){v.push_back(-.6+i*.03);c.push_back(1e-6/std::sqrt(1.4098433876020193e8*(.85-v.back())));rows.push_back(200+i);}
    Replace(m,0,v);Replace(m,1,c);m.rowIds=std::make_shared<const std::vector<Id>>(rows);
    ASSERT_EQ(CVBranches(m).size(),2);EXPECT_EQ(SuggestCVRange(m,o,context).status,CVProposalStatus::NeedsInput);
    o.cv_range->first_row_id=rows[0];o.cv_range->last_row_id=rows[40];const auto branch=SuggestCVRange(m,o,context);
    ASSERT_EQ(branch.status,CVProposalStatus::Ready);EXPECT_NEAR(branch.candidates[0].V_int_V,.8,1e-12);
}
TEST(CapLabAutoCV, CancelPropagatesWithoutProposal) {
    JobContext cancel({}, {}, {}, {}, []{return true;});EXPECT_THROW(SuggestCVRange(CVFixture::Measurement(),CVFixture::Settings(),cancel),JobCancelledException);
}
TEST(CapLabAutoCV, BoundarySensitivityIsAnIndependentGate) {
    auto context=Context();auto o=CVFixture::Settings();auto m=CVFixture::Measurement();
    auto c=*m.columns[1];c[0]*=1.01;Replace(m,1,c);
    o.cv_range->min_span_V=1.19;
    const auto loose=SuggestCVRange(m,o,context);ASSERT_EQ(loose.status,CVProposalStatus::Ready);
    ASSERT_GT(loose.candidates.front().quality.density_sensitivity,0);
    o.cv_range->max_density_sensitivity=loose.candidates.front().quality.density_sensitivity*.5;
    const auto strict=SuggestCVRange(m,o,context);EXPECT_EQ(strict.status,CVProposalStatus::NeedsInput);
}
TEST(CapLabAutoCV, ManualOverridePersistsAndStaleAcceptUndo) {
    PythonSession session;session.state.Document().project=CVFixture::ProjectWithCV();auto o=CVFixture::Settings();o.measurement_id=session.state.Document().project.measurements.front().id;
    const auto engine=session.state.Document().project.engine;const auto revision=session.state.Document().revision;
    session.RunCV(o,true);ASSERT_TRUE(session.state.cvProposal);EXPECT_EQ(session.state.Document().project.engine,engine);EXPECT_EQ(session.state.Document().revision,revision);EXPECT_EQ(session.state.Document().project.analyses.size(),0);
    session.RunCV(session.state.cvProposal->candidates.front().settings,false);ASSERT_TRUE(session.state.analysisDraft);
    const auto previewSource=CapLabGraphExportSource(session.state,session.state.analysisDraft->graph);
    EXPECT_TRUE(previewSource.available());EXPECT_FALSE(previewSource.store);EXPECT_FALSE(previewSource.clearView);
    ASSERT_TRUE(session.commands->Execute(CommandID{"caplab.accept_analysis"}));EXPECT_EQ(session.state.Document().project.analyses.size(),1);
    EXPECT_TRUE(session.Undo());EXPECT_TRUE(session.state.Document().project.analyses.empty());EXPECT_TRUE(session.Redo());
    session.RunCV(o,true);session.state.Changed();EXPECT_FALSE(session.state.PreviewCV(0));
    o.cv_range->max_relative_rms=1e-20;o.cv_range->manual_override=true;o.cv_range->reason="Owner selected physical range";
    session.RunCV(o,false);session.state.Changed();EXPECT_FALSE(session.commands->Execute(CommandID{"caplab.accept_analysis"}));
    session.RunCV(o,false);ASSERT_TRUE(session.commands->Execute(CommandID{"caplab.accept_analysis"}));
    auto context=Context();const Path file{DiagnosticsDirectory()/"auto-cv-save.caplab.json"};
    DocumentJob save(Operation::Save,CloneProject(session.state.Document().project),file);save.Execute(context);ASSERT_TRUE(save.saveCommitted);
    DocumentJob open(Operation::Open,{},file);open.Execute(context);ASSERT_TRUE(open.opened);
    const auto& a=open.opened->analyses.back();ASSERT_TRUE(a.settings.cv_range);EXPECT_TRUE(a.settings.cv_range->manual_override);EXPECT_EQ(a.settings.cv_range->reason,"Owner selected physical range");EXPECT_TRUE(a.cv_quality);EXPECT_EQ(a.selected_row_ids.size(),41);
    EXPECT_TRUE(FileSystem::Remove(file.Native()));
}
TEST(CapLabAutoCV, DiscardBeforeDispatchOrAfterCompletionNeverPublishes) {
    PythonSession session;session.state.Document().project=CVFixture::ProjectWithCV();auto settings=CVFixture::Settings();
    settings.measurement_id=session.state.Document().project.measurements.front().id;
    ASSERT_TRUE(session.state.RequestCV(settings,false));
    ASSERT_TRUE(session.commands->Execute(CommandID{"caplab.cancel"}));session.bus->ProcessQueue();
    EXPECT_EQ(session.state.activeJob,0);EXPECT_FALSE(session.state.analysisDraft);
    ASSERT_TRUE(session.state.RequestCV(settings,true));session.bus->ProcessQueue();session.Wait();
    ASSERT_TRUE(session.commands->Execute(CommandID{"caplab.cancel"}));session.state.OnUpdate(0);
    EXPECT_FALSE(session.state.cvProposal);EXPECT_TRUE(session.state.Document().project.analyses.empty());
    ASSERT_TRUE(session.state.RequestCV(settings,false));session.bus->ProcessQueue();session.Wait();
    session.state.cvGeneration.Next();session.state.OnUpdate(0);
    EXPECT_FALSE(session.state.analysisDraft);EXPECT_TRUE(session.state.Document().project.analyses.empty());
    session.state.analysisOptions={{"type","CV"},{"measurement_id",999999},{"material","ProPho-compat"}};
    session.state.Start(Operation::Analyze);session.Wait();
    EXPECT_TRUE(session.commands->Execute(CommandID{"caplab.cancel"}));session.state.OnUpdate(0);
    EXPECT_TRUE(session.state.failure);
    EXPECT_TRUE(session.state.Document().project.analyses.empty());
}
TEST(CapLabAutoCV, SyntheticVintOneVoltRecoveredAndVbiOnlyThroughNamedModel) {
    // Synthetic (A/C)^2 = 2 (Vint - V) / (q eps N): Vint = 1 V, N = 7e15 cm^-3, lab geometry; CODATA q, eps0.
    const double area=47.5e-6,N=7e21,k=2/(1.602176634e-19*10*8.8541878188e-12*N);std::vector<double> v,c;
    for(int i=0;i<41;++i){v.push_back(-2+i*.05);c.push_back(area/std::sqrt(k*(1-v.back())));}
    auto context=Context();const auto m=LabMeasurement(v,c,area,295.12,1e5,0.);auto o=LabSettings();o.range_V={-2.,0.};
    const auto proposal=SuggestCVRange(m,o,context);ASSERT_EQ(proposal.status,CVProposalStatus::Ready);EXPECT_TRUE(proposal.conditional);
    EXPECT_TRUE(HasText(proposal.reasons,"Vint conditional: one frequency, no settling time"));EXPECT_TRUE(HasText(proposal.reasons,"omega*Rs*C not checked"));
    for(const auto& candidate:proposal.candidates){EXPECT_NEAR(candidate.V_int_V,1.,1e-9);EXPECT_NEAR(candidate.N_m3/N,1.,1e-9);EXPECT_NEAR(candidate.extrapolation_V,1-candidate.settings.range_V[1],1e-12);}
    EXPECT_LT(proposal.V_int_spread_V,1e-9);
    auto settings=proposal.candidates.front().settings;
    const auto none=AnalyzeCV(m,settings,{},context);EXPECT_NEAR(*none.record.V_int_V,1.,1e-9);EXPECT_NEAR(*none.record.N_m3/N,1.,1e-9);
    EXPECT_FALSE(none.record.V_b_V);EXPECT_FALSE(none.record.contains("V_b_V"));EXPECT_TRUE(none.record.contains("V_int_V"));EXPECT_TRUE(HasDiagnostic(none.record,"choose a Vbi model"));
    settings.vbi_model="kT/q";settings.include("vbi_model");
    const auto kt=AnalyzeCV(m,settings,{},context);ASSERT_TRUE(kt.record.V_b_V);EXPECT_NEAR(*kt.record.V_b_V,1+8.617333262e-5*295.12,1e-9);
    EXPECT_EQ(kt.record.settings.vbi_model,"kT/q");EXPECT_EQ(kt.record.V_b_standard_error_V,kt.record.V_int_standard_error_V);EXPECT_DOUBLE_EQ(*kt.record.V_int_V,*none.record.V_int_V);
    settings.vbi_model="none";EXPECT_DOUBLE_EQ(*AnalyzeCV(m,settings,{},context).record.V_b_V,*none.record.V_int_V);
    // no measurement T: kT/q cannot be applied (material without N_ref, so E_F does not need T either)
    auto noT=m;noT.metadata.temperature_K.reset();settings.vbi_model="kT/q";settings.material="project";settings.project_material.eps_r=10;settings.project_material.source="test eps_r";
    settings.project_material.present={"eps_r","source"};settings.include("project_material");
    const auto missing=AnalyzeCV(noT,settings,{},context);EXPECT_FALSE(missing.record.V_b_V);EXPECT_TRUE(HasDiagnostic(missing.record,"temperature missing"));
    settings.vbi_model="Vint+2kT/q";EXPECT_THROW(AnalyzeCV(m,settings,{},context),std::invalid_argument);
    // omega*Rs*C << 1: known Rs = 1 kOhm at 100 kHz and ~10 nF is far outside; 1 Ohm passes and is reported.
    o.cv_range->series_resistance_Ohm=1e3;const auto rs=SuggestCVRange(m,o,context);EXPECT_EQ(rs.status,CVProposalStatus::NeedsInput);EXPECT_TRUE(HasText(rs.reasons,"omega*Rs*C ="));
    o.cv_range->series_resistance_Ohm=1.;const auto small=SuggestCVRange(m,o,context);EXPECT_EQ(small.status,CVProposalStatus::Ready);EXPECT_TRUE(HasText(small.reasons,"omega*Rs*C <="));
    auto waited=LabMeasurement(v,c,area,295.12,1e5,200.);o.cv_range->series_resistance_Ohm.reset();
    EXPECT_TRUE(HasText(SuggestCVRange(waited,o,context).reasons,"Vint conditional: one frequency (settling wait 200 ms)"));
}
TEST(CapLabAutoCV, LabCellsVintAcceptance) {
    auto context=Context();
    const auto cell1=SuggestCVRange(LabCell(1),LabSettings(),context);EXPECT_EQ(cell1.status,CVProposalStatus::NeedsInput);EXPECT_TRUE(cell1.candidates.empty());
    const auto m2=LabCell(2);const auto cell2=SuggestCVRange(m2,LabSettings(),context);
    ASSERT_EQ(cell2.status,CVProposalStatus::Ready);EXPECT_TRUE(cell2.conditional);ASSERT_FALSE(cell2.candidates.empty());
    EXPECT_TRUE(HasText(cell2.reasons,"Vint conditional: one frequency, no settling time"));
    const auto& best=cell2.candidates.front();EXPECT_NEAR(best.V_int_V,1.21,.01);EXPECT_LE(cell2.V_int_spread_V,LabSettings().cv_range->max_vint_spread_V);
    auto settings=best.settings;settings.vbi_model="kT/q";settings.include("vbi_model");
    const auto r2=AnalyzeCV(m2,settings,{},context);EXPECT_DOUBLE_EQ(*r2.record.V_int_V,best.V_int_V);ASSERT_TRUE(r2.record.V_b_V);EXPECT_NEAR(*r2.record.V_b_V,1.23,.01);
    const auto m3=LabCell(3);const auto cell3=SuggestCVRange(m3,LabSettings(),context);
    EXPECT_EQ(cell3.status,CVProposalStatus::NeedsInput);EXPECT_TRUE(HasText(cell3.reasons,"raw C <= 0 (row 57)"));
    auto masked=LabSettings();masked.excluded_row_ids={57};masked.include("excluded_row_ids");
    const auto cell3masked=SuggestCVRange(m3,masked,context);EXPECT_EQ(cell3masked.status,CVProposalStatus::NeedsInput);EXPECT_GT(cell3masked.V_int_spread_V,masked.cv_range->max_vint_spread_V);
    EXPECT_TRUE(HasText(cell3masked.reasons,"admissible windows disagree"));
    std::printf("[capvint1] Cell_1 %s (%zu reasons); Cell_2 Vint %.4f V (spread %.4f V, extrapolation %.3f V, N %.4g m^-3), Vbi kT/q %.4f V; Cell_3 refused, masked spread %.3f V, %zu windows\n",
        cell1.status==CVProposalStatus::Ready?"Ready":"NeedsInput",cell1.reasons.size(),best.V_int_V,cell2.V_int_spread_V,best.extrapolation_V,best.N_m3,*r2.record.V_b_V,cell3masked.V_int_spread_V,cell3masked.candidates.size());
}
TEST(CapLabAutoCV, LegacyProjectVbBecomesVintAndModelRoundTrips) {
    PythonSession session;session.state.Document().project=CVFixture::ProjectWithCV();auto o=CVFixture::Settings();o.measurement_id=session.state.Document().project.measurements.front().id;
    session.state.vbiModel="kT/q";session.RunCV(o,false);ASSERT_TRUE(session.state.analysisDraft);
    ASSERT_TRUE(session.commands->Execute(CommandID{"caplab.accept_analysis"}));
    const auto& saved=session.state.Document().project.analyses.back();ASSERT_TRUE(saved.V_b_V);EXPECT_EQ(saved.settings.vbi_model,"kT/q");
    const auto json=ProjectJson(session.state.Document().project);
    const auto reopened=ProjectFromJson(json).analyses.back();  // current format: Vint, model and Vbi survive save/open unchanged
    EXPECT_EQ(reopened.V_int_V,saved.V_int_V);EXPECT_EQ(reopened.V_b_V,saved.V_b_V);EXPECT_EQ(reopened.settings.vbi_model,"kT/q");
    auto legacy=json;auto& a=legacy["analyses"].back();  // pre-capvint1 file: the intercept was stored as V_b_V, no model
    a["V_b_V"]=a["V_int_V"];a["V_b_standard_error_V"]=a["V_int_standard_error_V"];a.erase("V_int_V");a.erase("V_int_standard_error_V");a["settings"].erase("vbi_model");
    const auto old=ProjectFromJson(legacy).analyses.back();
    ASSERT_TRUE(old.V_int_V);EXPECT_EQ(*old.V_int_V,*saved.V_int_V);EXPECT_EQ(old.V_int_standard_error_V,saved.V_int_standard_error_V);
    EXPECT_FALSE(old.V_b_V);EXPECT_FALSE(old.contains("V_b_V"));EXPECT_TRUE(HasDiagnostic(old,"Legacy CV"));
    EXPECT_EQ(ProjectFromJson(ProjectJson([&]{auto p=ProjectFromJson(legacy);return p;}())).analyses.back().V_int_V,old.V_int_V);
}
}
