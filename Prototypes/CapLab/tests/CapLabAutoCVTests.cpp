#include <gtest/gtest.h>
#include "CVFixture.hpp"
#include "IO/PythonSession.hpp"
#include "Core/IO/TextFileIO.hpp"
#include "Core/Diagnostics/LocalDiagnostics.hpp"
#include "sst/plotlab/host/GraphExportUi.hpp"

namespace SST::Prototypes::CapLab {
namespace {
JobContext Context(){return JobContext({}, {}, {}, {}, []{return false;});}
void Replace(AnalysisMeasurementData& m,int col,std::vector<double> data){m.columns[col]=std::make_shared<const std::vector<double>>(std::move(data));}
}
TEST(CapLabAutoCV, SyntheticPhysicsCandidatesNoMutationAndManualParity) {
    auto m=CVFixture::Measurement();const auto columns=m.columns;auto o=CVFixture::Settings();auto context=Context();
    const auto proposal=SuggestCVRange(m,o,context);ASSERT_EQ(proposal.status,CVProposalStatus::Ready);ASSERT_GT(proposal.candidates.size(),1);
    EXPECT_LE(proposal.scanned_windows,o.cv_range->max_windows);EXPECT_EQ(m.columns,columns);EXPECT_FALSE(o.cv_range->first_row_id);
    for(const auto& c:proposal.candidates) {EXPECT_NEAR(c.N_m3/1e21,1.,1e-6);EXPECT_NEAR(c.V_b_V,.8,1e-12);EXPECT_TRUE(c.quality.admissible);EXPECT_GT(c.quality.neighbors,0);}
    const auto& c=proposal.candidates.front();const auto manual=AnalyzeCV(m,c.settings,{},context);
    EXPECT_DOUBLE_EQ(*manual.record.N_m3,c.N_m3);EXPECT_DOUBLE_EQ(*manual.record.V_b_V,c.V_b_V);EXPECT_EQ(manual.record.status,"valid");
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
    m=CVFixture::Measurement();auto c=*m.columns[1];c[7]=0;Replace(m,1,c);{const auto p=SuggestCVRange(m,o,context);EXPECT_EQ(p.status,CVProposalStatus::Ready);  // C <= 0 is excluded automatically and reported
        bool flagged=false;for(const auto& r:p.reasons)flagged|=r.find("nonpositive_C")!=std::string::npos;EXPECT_TRUE(flagged);}
    o.excluded_row_ids={m.rowIds->at(7)};EXPECT_EQ(SuggestCVRange(m,o,context).status,CVProposalStatus::Ready);
    o=CVFixture::Settings();m=CVFixture::Measurement();c=*m.columns[1];std::reverse(c.begin(),c.end());Replace(m,1,c);EXPECT_EQ(SuggestCVRange(m,o,context).status,CVProposalStatus::NeedsInput);
    m=CVFixture::Measurement(5);EXPECT_EQ(SuggestCVRange(m,o,context).status,CVProposalStatus::NeedsInput);
    o.cv_range->min_span_V=2;EXPECT_EQ(SuggestCVRange(CVFixture::Measurement(),o,context).status,CVProposalStatus::NeedsInput);
}
TEST(CapLabAutoCV, ReverseHysteresisRequiresExplicitBranch) {
    auto context=Context();auto o=CVFixture::Settings();auto m=CVFixture::Measurement();
    auto v=*m.columns[0],c=*m.columns[1];std::reverse(v.begin(),v.end());std::reverse(c.begin(),c.end());Replace(m,0,v);Replace(m,1,c);
    const auto reverse=SuggestCVRange(m,o,context);ASSERT_EQ(reverse.status,CVProposalStatus::Ready);EXPECT_NEAR(reverse.candidates[0].V_b_V,.8,1e-12);
    auto rows=*m.rowIds;for(int i=1;i<=40;++i){v.push_back(-.6+i*.03);c.push_back(1e-6/std::sqrt(1.4098433876020193e8*(.85-v.back())));rows.push_back(200+i);}
    Replace(m,0,v);Replace(m,1,c);m.rowIds=std::make_shared<const std::vector<Id>>(rows);
    ASSERT_EQ(CVBranches(m).size(),2);EXPECT_EQ(SuggestCVRange(m,o,context).status,CVProposalStatus::NeedsInput);
    o.cv_range->first_row_id=rows[0];o.cv_range->last_row_id=rows[40];const auto branch=SuggestCVRange(m,o,context);
    ASSERT_EQ(branch.status,CVProposalStatus::Ready);EXPECT_NEAR(branch.candidates[0].V_b_V,.8,1e-12);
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
}
