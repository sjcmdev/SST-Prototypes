#include "Core/Testing/GuiTestHarness.hpp"
#include "Core/Testing/GuiTestFileDialogs.hpp"
#include "Core/App/Application.hpp"
#include "Core/Presentation/EditorLayer.hpp"
#include "Presentation/CapLabPrototypePanel.hpp"
#include "Core/IO/TextFileIO.hpp"
#include "IO/ImportScript.hpp"
#include "../tests/CVFixture.hpp"
#include "../tests/ASFixture.hpp"
#include "../tests/ISFixture.hpp"
#include "Domain/CapLabAnalysis.hpp"
#include "Domain/CapLabWalterLink.hpp"
#include "Core/ScientificRuntime/Python/PythonGilScope.hpp"
#if DS_PYTHON_CAPI_AVAILABLE
#include <Python.h>
#endif
#include <imgui_internal.h>
#include <imgui_te_context.h>
#include <imgui_capture_tool.h>
#include <thread>
namespace SST { void SetupApplication(Application&); }
using namespace SST;
using namespace SST::Prototypes::CapLab;
namespace {
void Wait(ImGuiTestContext* ctx,const std::function<bool()>& done) {
    const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(60);
    while(!ctx->IsError() && !done() && std::chrono::steady_clock::now()<end){ctx->Yield();std::this_thread::sleep_for(std::chrono::milliseconds(2));}
    IM_CHECK(done());
}
void Capture(ImGuiTestContext* ctx,const char* name) {
    ctx->Yield(3);ctx->CaptureReset();ImFormatString(ctx->CaptureArgs->InOutputFile,IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile),"%s.png",name);IM_CHECK(ctx->CaptureScreenshot());
}
void Register(ImGuiTestEngine* engine,Application& app) {
    GuiTests::RegisterAppearanceTest(engine, app, "CapLab");
    auto& io=ImGuiTestEngine_GetIO(engine);io.ConfigWatchdogKillTest=120;io.ConfigWatchdogKillApp=300;
    Ref<CapLabPrototypePanel> panel;
    for(auto& entry:app.GetEditorLayer().PanelsForTesting())if(auto p=std::dynamic_pointer_cast<CapLabPrototypePanel>(entry.panel);p && p->GetTitle()=="Import")panel=p;
    if(!panel)throw std::runtime_error("Normal setup has no CapLab import panel");
    auto* state=panel->WorkflowForTesting();
    auto add=[&](const char* name,ImFuncPtr(ImGuiTestTestFunc) body){auto* test=IM_REGISTER_TEST(engine,"CapLab",name);test->TestFunc=[panel,state,body](ImGuiTestContext* ctx){
        auto layout=panel->GetState();layout.visible=true;layout.dockId=0;layout.x=12;layout.y=32;layout.width=1320;layout.height=710;panel->ApplyState(layout);
        state->Start(Operation::New);state->ClearPreview();state->importOptions={};state->measurementProfile={};ctx->Yield(8);ctx->SetRef(panel->ImGuiName().c_str());body(ctx);
    };};
    Ref<CapLabPrototypePanel> cvPanel;
    for(auto& entry:app.GetEditorLayer().PanelsForTesting())if(auto p=std::dynamic_pointer_cast<CapLabPrototypePanel>(entry.panel);p && p->GetTitle()=="CV / DLCP")cvPanel=p;
    if(!cvPanel)throw std::runtime_error("Normal setup has no CV panel");
    auto setupCV=[state,cvPanel,panel](ImGuiTestContext* ctx) {
        state->Document().project=CVFixture::ProjectWithCV();state->Document().selectedMeasurement=state->Document().project.measurements.front().id;state->Changed();
        auto layout=panel->GetState();layout.visible=false;panel->ApplyState(layout);
        layout=cvPanel->GetState();layout.visible=true;layout.dockId=0;layout.x=12;layout.y=32;layout.width=1160;layout.height=680;cvPanel->ApplyState(layout);
        ctx->Yield(6);auto* window=ImGui::FindWindowByName(cvPanel->ImGuiName().c_str());IM_CHECK(window!=nullptr);if(!window)return;
        ctx->SetRef(window->ID);
        const auto seed=ImHashStr(std::to_string(state->workspace.active).c_str(),0,window->ID);
        ctx->ItemClick(ImHashStr("###Material",0,seed));ctx->ItemClick("//$FOCUSED/ProPho-compat");ctx->Yield(2);
    };
    add("AUTO-CV-01_ProposeNoMutation",[state,setupCV](ImGuiTestContext* ctx){
        setupCV(ctx);const auto engine=state->Document().project.engine;const auto revision=state->Document().revision;
        ctx->ItemClick("**/Propose CV ranges");Wait(ctx,[&]{return state->activeJob==0 && state->cvProposal.has_value();});
        IM_CHECK_EQ(state->cvProposal->status,CVProposalStatus::Ready);IM_CHECK_GT(state->cvProposal->candidates.size(),1u);
        IM_CHECK_EQ(state->Document().revision,revision);IM_CHECK(state->Document().project.engine==engine);IM_CHECK(state->Document().project.analyses.empty());
        Capture(ctx,"AUTO-CV-01-proposals");IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("AUTO-CV-02_RefuseAndOverride",[state,setupCV](ImGuiTestContext* ctx){
        setupCV(ctx);auto settings=CVFixture::Settings();settings.measurement_id=state->Document().selectedMeasurement;
        settings.cv_range->min_span_V=2;
        IM_CHECK(state->RequestCV(settings,true).HasValue());Wait(ctx,[&]{return state->activeJob==0 && state->cvProposal.has_value();});
        IM_CHECK_EQ(state->cvProposal->status,CVProposalStatus::NeedsInput);IM_CHECK(state->Document().project.analyses.empty());
        Capture(ctx,"AUTO-CV-02-needs-input");
        settings.cv_range->manual_override=true;settings.cv_range->reason="Owner manual range after review";
        IM_CHECK(state->RequestCV(settings,false).HasValue());Wait(ctx,[&]{return state->activeJob==0 && state->analysisDraft.has_value();});
        ctx->ItemClick("**/Accept preview (Undo)");ctx->Yield(3);
        IM_CHECK_EQ(state->Document().project.analyses.size(),1u);IM_CHECK(state->Document().project.analyses.back().settings.cv_range->manual_override);
        Capture(ctx,"AUTO-CV-02-manual-override");IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("AUTO-CV-03_AcceptUndoStale",[state,setupCV](ImGuiTestContext* ctx){
        setupCV(ctx);ctx->ItemClick("**/Propose CV ranges");Wait(ctx,[&]{return state->activeJob==0 && state->cvProposal.has_value();});
        ctx->ItemClick("**/Preview candidate 1");Wait(ctx,[&]{return state->activeJob==0 && state->analysisDraft.has_value();});
        IM_CHECK(state->Document().project.analyses.empty());Capture(ctx,"AUTO-CV-03-preview");
        ctx->ItemClick("**/Accept preview (Undo)");ctx->Yield(3);IM_CHECK_EQ(state->Document().project.analyses.size(),1u);
        GuiTests::RunOnMainThread(ctx,[&]{IM_CHECK(state->undo->Undo().HasValue());});ctx->Yield(3);IM_CHECK(state->Document().project.analyses.empty());
        ctx->ItemClick("**/Propose CV ranges");Wait(ctx,[&]{return state->activeJob==0 && state->cvProposal.has_value();});
        ctx->ItemClick("**/Preview candidate 1");Wait(ctx,[&]{return state->activeJob==0 && state->analysisDraft.has_value();});
        state->Changed();ctx->Yield(2);IM_CHECK(state->analysisRevision!=state->Document().revision);
        GuiTests::RunOnMainThread(ctx,[&]{IM_CHECK(!state->commands->Execute(CommandID{"caplab.accept_analysis"}));});
        IM_CHECK(state->Document().project.analyses.empty());ctx->ItemClick("**/Discard preview");ctx->Yield(2);IM_CHECK(!state->analysisDraft);
        Capture(ctx,"AUTO-CV-03-stale-discard");IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    auto findAS=[&app]{Ref<CapLabPrototypePanel> found;for(auto& entry:app.GetEditorLayer().PanelsForTesting())if(auto p=std::dynamic_pointer_cast<CapLabPrototypePanel>(entry.panel);p && p->GetTitle()=="AS / Arrhenius")found=p;return found;};  // registered with the first menu frame
    add("AUTO-CV-04_UncertaintyShown",[state,setupCV](ImGuiTestContext* ctx){
        setupCV(ctx);ctx->ItemClick("**/Propose CV ranges");Wait(ctx,[&]{return state->activeJob==0 && state->cvProposal.has_value();});
        IM_CHECK_EQ(state->cvProposal->status,CVProposalStatus::Ready);
        for(const auto& c:state->cvProposal->candidates){IM_CHECK(c.N_standard_error_m3.has_value());IM_CHECK(c.V_int_standard_error_V.has_value());}
        IM_CHECK(state->cvProposal->conditional);
        IM_CHECK_GT(state->cvProposal->candidates.size(),1u);IM_CHECK_GE(state->cvProposal->N_spread_relative,0.);
        Capture(ctx,"AUTO-CV-04-uncertainty");IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("AUTO-CV-05_VintThenVbiModelOneClick",[state,setupCV,cvPanel](ImGuiTestContext* ctx){
        // Accepting a range shows Vint only; Vbi appears after one click on the lab Vbi model, recomputed into the same preview.
        state->vbiModel.clear();setupCV(ctx);ctx->ItemClick("**/Propose CV ranges");Wait(ctx,[&]{return state->activeJob==0 && state->cvProposal.has_value();});
        ctx->ItemClick("**/Preview candidate 1");Wait(ctx,[&]{return state->activeJob==0 && state->analysisDraft.has_value();});
        IM_CHECK(state->analysisDraft->analyses.back().V_int_V.has_value());IM_CHECK(!state->analysisDraft->analyses.back().V_b_V.has_value());
        Capture(ctx,"AUTO-CV-05-vint-choose-model");
        auto* window=ImGui::FindWindowByName(cvPanel->ImGuiName().c_str());IM_CHECK(window!=nullptr);if(!window)return;
        const auto seed=ImHashStr(std::to_string(state->workspace.active).c_str(),0,window->ID);
        ctx->ItemClick(ImHashStr("###Vbi model (lab setting)",0,seed));ctx->ItemClick("//$FOCUSED/Vbi = Vint (no correction, depletion approximation)");
        IM_CHECK_EQ(state->vbiModel,std::string("none"));
        Wait(ctx,[&]{return state->activeJob==0 && state->analysisDraft.has_value() && state->analysisDraft->analyses.back().V_b_V.has_value();});
        const auto& a=state->analysisDraft->analyses.back();IM_CHECK_EQ(a.settings.vbi_model,std::string("none"));IM_CHECK_EQ(*a.V_b_V,*a.V_int_V);
        state->vbiModel="kT/q";auto settings=state->analysisDraft->analyses.back().settings;IM_CHECK(state->RequestCV(settings,false).HasValue());
        Wait(ctx,[&]{return state->activeJob==0 && state->analysisDraft.has_value() && state->analysisDraft->analyses.back().settings.vbi_model=="kT/q";});
        const auto& k=state->analysisDraft->analyses.back();IM_CHECK(k.V_b_V.has_value());if(k.V_b_V)IM_CHECK_GT(*k.V_b_V,*k.V_int_V);
        Capture(ctx,"AUTO-CV-05-vbi-kT-q");state->vbiModel.clear();ctx->ItemClick("**/Discard preview");ctx->Yield(2);
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("AUTO-AS-01_PeakFilterGaussianPreviewManualRemove",[state,panel,findAS](ImGuiTestContext* ctx){
        ctx->Yield(2);auto asPanel=findAS();IM_CHECK(asPanel!=nullptr);if(!asPanel)return;
        auto& doc=state->Document();doc.project=ASFixture::ProjectWithAS();doc.selectedSample=doc.project.samples.front().id;doc.selectedMeasurement=doc.project.measurements.front().id;state->Changed();
        auto layout=panel->GetState();layout.visible=false;panel->ApplyState(layout);
        layout=asPanel->GetState();layout.visible=true;layout.dockId=0;layout.x=12;layout.y=32;layout.width=1160;layout.height=680;asPanel->ApplyState(layout);
        ctx->Yield(6);auto* window=ImGui::FindWindowByName(asPanel->ImGuiName().c_str());IM_CHECK(window!=nullptr);if(!window)return;ctx->WindowFocus(window->ID);
        ctx->SetRef(window->ID);
        const auto seed=ImHashStr(std::to_string(state->workspace.active).c_str(),0,window->ID);
        ctx->ItemCheck(ImHashStr("###Gaussian fit of the AS spectrum (components chosen by BIC)",0,seed));
        auto fitted=[&](int count){return state->activeJob==0 && state->analysisDraft && !state->analysisDraft->analyses.empty() && state->analysisDraft->analyses.back().gaussian_fit
            && state->analysisDraft->analyses.back().gaussian_fit->components_selected==count;};
        Wait(ctx,[&]{return fitted(2);});if(ctx->IsError())return;
        const auto& fit=*state->analysisDraft->analyses.back().gaussian_fit;
        IM_CHECK(fit.selection=="BIC");IM_CHECK(fit.components.front().ln_frequency_standard_error.has_value());
        IM_CHECK(std::abs(fit.components[0].frequency_Hz/2e3-1)<.03);IM_CHECK(std::abs(fit.components[1].frequency_Hz/3e5-1)<.03);
        IM_CHECK(state->Document().project.analyses.empty());  // preview only: nothing accepted, no history
        Capture(ctx,"AUTO-AS-01-gaussian-preview");
        ctx->ItemClick("**/Remove component");Wait(ctx,[&]{return fitted(1);});if(ctx->IsError())return;
        IM_CHECK(state->analysisDraft->analyses.back().gaussian_fit->selection=="manual");
        Capture(ctx,"AUTO-AS-01-manual-one-component");IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("CAP-R3_SeriesBatchPlanRunAcceptUndo",[state,panel,findAS](ImGuiTestContext* ctx){
        ctx->Yield(2);auto asPanel=findAS();IM_CHECK(asPanel!=nullptr);if(!asPanel)return;
        auto& doc=state->Document();doc.project=ASFixture::ProjectWithSeries(4);doc.selectedSample=doc.project.samples.front().id;doc.selectedMeasurement=doc.project.measurements.front().id;state->Changed();
        auto layout=panel->GetState();layout.visible=false;panel->ApplyState(layout);
        layout=asPanel->GetState();layout.visible=true;layout.dockId=0;layout.x=12;layout.y=32;layout.width=1160;layout.height=680;asPanel->ApplyState(layout);
        ctx->Yield(6);auto* window=ImGui::FindWindowByName(asPanel->ImGuiName().c_str());IM_CHECK(window!=nullptr);if(!window)return;ctx->WindowFocus(window->ID);
        ctx->SetRef(window->ID);
        ctx->ItemOpen("**/Series batch: AS peaks and Gaussian fit");ctx->ItemClick("**/Plan series");ctx->Yield(2);
        Capture(ctx,"CAP-R3-plan-preview");
        ctx->ItemClick("**/Accept grouping and run the rule");Wait(ctx,[&]{return state->activeJob==0 && state->batchRun.has_value();});if(ctx->IsError())return;
        IM_CHECK_EQ(state->batchRun->items.size(),4u);IM_CHECK_EQ(state->batchRun->ready,4);
        IM_CHECK(state->Document().project.analyses.empty());  // results are a preview until the user chooses and accepts them
        Capture(ctx,"CAP-R3-batch-results");
        ctx->ItemClick("**/Preview selected results (one Undo step)");Wait(ctx,[&]{return state->analysisDraft.has_value();});if(ctx->IsError())return;
        IM_CHECK_EQ(state->analysisDraft->analyses.size(),4u);IM_CHECK(state->Document().project.analyses.empty());
        ctx->ItemClick("**/Accept preview (Undo)");ctx->Yield(3);
        IM_CHECK_EQ(state->Document().project.analyses.size(),4u);
        GuiTests::RunOnMainThread(ctx,[&]{IM_CHECK(state->undo->Undo().HasValue());});ctx->Yield(3);
        IM_CHECK(state->Document().project.analyses.empty());  // all four items are one Undo step
        Capture(ctx,"CAP-R3-undone");IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("CAP-R4_WalterLinkProposesOneAndAsksForSeveral",[state,findAS](ImGuiTestContext* ctx){
        ctx->Yield(2);
        auto& doc=state->Document();
        std::vector<AnalysisMeasurementData> cvSweeps;for(const double t:{200.,300.}){auto m=CVFixture::Measurement();m.metadata.temperature_K=t;cvSweeps.push_back(std::move(m));}
        doc.project=ASFixture::ProjectWithSeries(4,{},cvSweeps);const Id sample=doc.project.samples.front().id;
        Id asAt200=0;for(const auto& m:doc.project.measurements)if(m.metadata.kind=="FrequencySweep" && m.metadata.temperature_K && std::abs(*m.metadata.temperature_K-200)<1e-9)asAt200=m.id;
        IM_CHECK(asAt200!=0);
        Id cvAt200=0;
        std::vector<Id> cvIds;for(const auto& m:doc.project.measurements)if(m.metadata.kind=="CVSweep")cvIds.push_back(m.id);
        for(const Id id:cvIds) {
            JobContext context({}, {}, {}, {}, []{return false;});auto settings=CVFixture::Settings();settings.measurement_id=id;
            settings.vbi_model="kT/q";settings.include("vbi_model");   // capvint1: Walter needs V_b; with no lab Vbi model the CV source is incompatible by design
            const auto input=AnalysisMeasurement(doc.project,id);
            auto result=AnalyzeCV(input,settings,{},context);AppendAnalysis(doc.project,std::move(result));
            if(input.metadata.temperature_K && std::abs(*input.metadata.temperature_K-200)<1e-9)cvAt200=doc.project.analyses.back().id;
        }
        IM_CHECK(cvAt200!=0);IM_CHECK_EQ(doc.project.analyses.size(),2u);
        doc.selectedSample=sample;doc.selectedMeasurement=asAt200;state->Changed();
        const std::vector<Id> ids{asAt200};const auto proposal=ProposeWalterLinks(doc.project,ids);
        for(const auto* c:proposal.For(WalterLinkRole::CVFit)){std::printf("[capauto3] R4 gui candidate %llu fit=%s T=%g",static_cast<unsigned long long>(c->id),WalterLinkFitName(c->fit),c->temperature_K.value_or(0));for(const auto& r:c->reasons)std::printf(" | %s",r.c_str());std::printf("\n");}
        IM_CHECK_EQ(proposal.For(WalterLinkRole::CVFit).size(),2u);
        IM_CHECK(!proposal.proposed.at(WalterLinkRole::CVFit));IM_CHECK(proposal.needs_choice.at(WalterLinkRole::CVFit));   // a conditional 300 K source is also usable: the user must choose
        {   // without the second source the single compatible one is proposed
            const auto other=doc.project.analyses.back().id;doc.project.analyses.pop_back();doc.project.analysisInputs.erase(other);state->Changed();
            const auto single=ProposeWalterLinks(doc.project,ids);IM_CHECK(single.proposed.at(WalterLinkRole::CVFit)==std::optional<Id>(cvAt200));
        }
        Ref<CapLabPrototypePanel> walter;for(auto& entry:Application::Get().GetEditorLayer().PanelsForTesting())if(auto p=std::dynamic_pointer_cast<CapLabPrototypePanel>(entry.panel);p && p->GetTitle()=="Walter")walter=p;
        IM_CHECK(walter!=nullptr);if(!walter)return;
        auto layout=walter->GetState();layout.visible=true;layout.dockId=0;layout.x=12;layout.y=32;layout.width=1160;layout.height=680;walter->ApplyState(layout);
        ctx->Yield(6);auto* window=ImGui::FindWindowByName(walter->ImGuiName().c_str());IM_CHECK(window!=nullptr);if(!window)return;ctx->WindowFocus(window->ID);
        ctx->SetRef(window->ID);
        {const std::string box="**/###"+std::to_string(asAt200)+" @ 200.0 K";Capture(ctx,"CAP-walter-panel-before-check");IM_CHECK(ctx->ItemExists(box.c_str()));if(!ctx->ItemExists(box.c_str()))return;ctx->ItemCheck(box.c_str());}ctx->Yield(3);
        Capture(ctx,"CAP-R4-link-sources");
        ctx->ItemClick("**/Use proposed");ctx->Yield(3);
        Capture(ctx,"CAP-R4-link-chosen");IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("CAP-R5_BranchTrackingApproveAndUndo",[state,panel,findAS](ImGuiTestContext* ctx){
        ctx->Yield(2);auto asPanel=findAS();IM_CHECK(asPanel!=nullptr);if(!asPanel)return;
        auto& doc=state->Document();doc.project=ASFixture::ProjectWithSeries(4);doc.selectedSample=doc.project.samples.front().id;doc.selectedMeasurement=doc.project.measurements.front().id;state->Changed();
        auto layout=panel->GetState();layout.visible=false;panel->ApplyState(layout);
        layout=asPanel->GetState();layout.visible=true;layout.dockId=0;layout.x=12;layout.y=32;layout.width=1160;layout.height=680;asPanel->ApplyState(layout);
        ctx->Yield(6);auto* window=ImGui::FindWindowByName(asPanel->ImGuiName().c_str());IM_CHECK(window!=nullptr);if(!window)return;ctx->WindowFocus(window->ID);
        ctx->SetRef(window->ID);
        ctx->ItemOpen("**/Series batch: AS peaks and Gaussian fit");ctx->ItemClick("**/Plan series");ctx->Yield(2);
        ctx->ItemClick("**/Accept grouping and run the rule");Wait(ctx,[&]{return state->activeJob==0 && state->batchRun.has_value();});if(ctx->IsError())return;
        ctx->ItemClick("**/Preview selected results (one Undo step)");Wait(ctx,[&]{return state->analysisDraft.has_value();});if(ctx->IsError())return;
        ctx->ItemClick("**/Accept preview (Undo)");ctx->Yield(3);
        IM_CHECK_EQ(state->Document().project.analyses.size(),4u);IM_CHECK(state->Document().project.defects.empty());
        ctx->ItemOpen("**/Arrhenius branch tracking (proposal, provisional thresholds)");ctx->ItemClick("**/Track branches");ctx->Yield(3);
        Capture(ctx,"CAP-R5-branch-proposal");
        ctx->ItemInputValue("**/###Name of the approved defect","Trap A");
        ctx->ItemClick("**/Approve branch as defect (one Undo step)");ctx->Yield(3);
        std::printf("[capauto3] R5 gui status: %s; defects=%zu\n",state->status.c_str(),state->Document().project.defects.size());
        IM_CHECK_EQ(state->Document().project.defects.size(),1u);if(state->Document().project.defects.empty())return;
        IM_CHECK_EQ(state->Document().project.defects.front().points.size(),4u);
        Capture(ctx,"CAP-R5-branch-approved");
        GuiTests::RunOnMainThread(ctx,[&]{IM_CHECK(state->undo->Undo().HasValue());});ctx->Yield(3);
        IM_CHECK(state->Document().project.defects.empty());IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("CAP-R9_WalterAutoSectionRunsAndRefusesMissingParameters",[state](ImGuiTestContext* ctx){
        ctx->Yield(2);
        auto& doc=state->Document();doc.project=ASFixture::ProjectWithSeries(3);const Id sample=doc.project.samples.front().id;
        Id asAt200=0;for(const auto& m:doc.project.measurements)if(m.metadata.temperature_K && std::abs(*m.metadata.temperature_K-200)<1e-9)asAt200=m.id;
        IM_CHECK(asAt200!=0);doc.selectedSample=sample;doc.selectedMeasurement=asAt200;state->Changed();
        Ref<CapLabPrototypePanel> walter;for(auto& entry:Application::Get().GetEditorLayer().PanelsForTesting())if(auto p=std::dynamic_pointer_cast<CapLabPrototypePanel>(entry.panel);p && p->GetTitle()=="Walter")walter=p;
        IM_CHECK(walter!=nullptr);if(!walter)return;
        auto layout=walter->GetState();layout.visible=true;layout.dockId=0;layout.x=12;layout.y=32;layout.width=1160;layout.height=680;walter->ApplyState(layout);
        ctx->Yield(6);auto* window=ImGui::FindWindowByName(walter->ImGuiName().c_str());IM_CHECK(window!=nullptr);if(!window)return;ctx->WindowFocus(window->ID);
        ctx->SetRef(window->ID);
        {const std::string box="**/###"+std::to_string(asAt200)+" @ 200.0 K";Capture(ctx,"CAP-walter-panel-before-check");IM_CHECK(ctx->ItemExists(box.c_str()));if(!ctx->ItemExists(box.c_str()))return;ctx->ItemCheck(box.c_str());}ctx->Yield(3);
        Capture(ctx,"CAP-R9-walter-auto-section");
        ctx->ItemClick("**/Run Walter Auto");ctx->Yield(3);   // no V_b / zeta chosen: the refusal is shown, nothing is guessed
        Capture(ctx,"CAP-R9-walter-auto-refused");IM_CHECK(state->Document().project.analyses.empty());IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    auto findIS=[&app]{Ref<CapLabPrototypePanel> found;for(auto& entry:app.GetEditorLayer().PanelsForTesting())if(auto p=std::dynamic_pointer_cast<CapLabPrototypePanel>(entry.panel);p && p->GetTitle()=="IS / circuits")found=p;return found;};
    // Shows the IS panel on a synthetic spectrum with the "R0-p(R1,C1)" circuit selected and the automation section reachable.
    auto setupIS=[state,panel,findIS](ImGuiTestContext* ctx,const AnalysisMeasurementData& m,const ISFixture::Truth* start=nullptr)->Ref<CapLabPrototypePanel>{
        auto isPanel=findIS();IM_CHECK_RETV(isPanel!=nullptr,nullptr);
        auto& doc=state->Document();doc.project=ISFixture::ProjectWithIS(m,"R0-p(R1,C1)",start);doc.selectedSample=doc.project.samples.front().id;
        const auto sweepId=!doc.project.sweeps.empty() ? doc.project.sweeps.front().id : doc.project.measurements.empty() ? Id{0} : doc.project.measurements.front().id;
        IM_CHECK_RETV(sweepId!=0 && !doc.project.circuits.empty(),nullptr);
        doc.selectedMeasurement=sweepId;state->Changed();
        auto layout=panel->GetState();layout.visible=false;panel->ApplyState(layout);
        layout=isPanel->GetState();layout.visible=true;layout.dockId=0;layout.x=12;layout.y=32;layout.width=1160;layout.height=700;isPanel->ApplyState(layout);
        isPanel->SelectISForTesting(doc.project.circuits.front().id,sweepId);
        ctx->Yield(6);auto* window=ImGui::FindWindowByName(isPanel->ImGuiName().c_str());IM_CHECK_RETV(window!=nullptr,nullptr);
        ctx->WindowFocus(window->ID);ctx->SetRef(window->ID);/* the section label contains "/", so a path cannot address it: SelectISForTesting opens it */ctx->Yield(4);
        // The injected project is normalised on the first frames (selection follows the workspace); re-assert the test selection
        // until the IS automation has read the sweep, instead of a fixed frame count.
        const auto circuitId=doc.project.circuits.front().id;
        Wait(ctx,[&]{ auto& ui=isPanel->ISAutoForTesting(); if(ui.full.frequency_Hz.empty() && ui.error.empty()) isPanel->SelectISForTesting(circuitId,sweepId); return !ui.full.frequency_Hz.empty() || !ui.error.empty(); });
        return isPanel;
    };
    add("CAP-IS1_LinKKValidityAdjustableLive",[state,setupIS](ImGuiTestContext* ctx){
        ISFixture::Truth truth;
        auto isPanel=setupIS(ctx,ISFixture::Measurement(truth,.002,11));if(!isPanel)return;
        auto& ui=isPanel->ISAutoForTesting();
        ctx->Yield(4);ctx->LogInfo("IS auto: error='%s' full=%d range=%d kk=%d msg=%s",ui.error.c_str(),(int)ui.full.frequency_Hz.size(),(int)ui.range.size(),(int)ui.kk.status,ui.kk.verdict.c_str());
        IM_CHECK(ui.kk.status==LinKKStatus::Ok);IM_CHECK(ui.kk.pass);IM_CHECK_EQ(ui.range.size(),60u);
        ctx->ItemInputValue("**/###Lin-KK low frequency [log10 Hz]",1.f);ctx->Yield(3);   // live: the range follows the slider
        IM_CHECK_LT(ui.range.size(),60u);IM_CHECK(ui.kk.status==LinKKStatus::Ok);IM_CHECK(ui.kk.pass);
        Capture(ctx,"CAP-IS1-valid-range-narrowed");
        ctx->ItemInputValue("**/###Pass band, residual RMS [%]",.1f);ctx->Yield(3);IM_CHECK(!ui.kk.pass);   // adjustable band: 0.2 % noise exceeds 0.1 %
        ctx->ItemInputValue("**/###Pass band, residual RMS [%]",1.f);ctx->Yield(3);IM_CHECK(ui.kk.pass);
        ctx->ItemInputValue("**/###Lin-KK low frequency [log10 Hz]",-1.f);ctx->Yield(3);IM_CHECK_EQ(ui.range.size(),60u);
        const auto revision=state->Document().revision;
        ISFixture::Truth truth2;   // the same cell measured while R1 drifted by 30 %: not Kramers-Kronig consistent
        auto again=setupIS(ctx,ISFixture::Measurement(truth2,.002,11,.3));if(!again)return;
        IM_CHECK(state->Document().revision!=revision);
        IM_CHECK(ui.kk.status==LinKKStatus::Ok);IM_CHECK(!ui.kk.pass);
        IM_CHECK(ui.kk.systematic);   // smooth residuals, not noise: a loose band does not rescue it
        ctx->ItemInputValue("**/###Pass band, residual RMS [%]",25.f);ctx->Yield(3);IM_CHECK(!ui.kk.pass);ctx->ItemInputValue("**/###Pass band, residual RMS [%]",1.f);ctx->Yield(3);
        Capture(ctx,"CAP-IS1-drifted-fail");IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("CAP-IS2_DrtPeaksAndRegularisationSlider",[state,setupIS](ImGuiTestContext* ctx){
        ISFixture::Truth truth; truth.R2=1500; truth.C2=.5e-3;   // time constants 10 ms and 0.75 s
        auto isPanel=setupIS(ctx,ISFixture::Measurement(truth,.002,12));if(!isPanel)return;
        auto& ui=isPanel->ISAutoForTesting();ctx->Yield(4);
        IM_CHECK(ui.drt.status==DrtStatus::Ok);IM_CHECK(ui.drt.lambdaAuto);IM_CHECK_EQ(ui.drt.peaks.size(),2u);   // the peak count is the number of time constants
        IM_CHECK_LT(std::abs(ui.drt.peaks[0].tau_s/.01-1),.2);IM_CHECK_LT(std::abs(ui.drt.peaks[1].tau_s/.75-1),.2);
        Capture(ctx,"CAP-IS2-drt-auto-lambda");
        const double autoLambda=ui.drt.lambda;{auto& is=state->Document().project.panelDefaults.is;is.drtAuto=false;is.drtLogLambda=-5.f;}ctx->Yield(3);   // slider takes over from GCV
        IM_CHECK(!ui.drt.lambdaAuto);
        ctx->ItemInputValue("**/###Regularisation log10(lambda)",-1.f);ctx->Yield(3);
        IM_CHECK(!ui.drt.lambdaAuto);IM_CHECK_LT(std::abs(ui.drt.lambda/.1-1),1e-6);IM_CHECK(ui.drt.lambda>autoLambda);   // live: more smoothing
        Capture(ctx,"CAP-IS2-drt-manual-lambda");IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("CAP-IS3_StatisticalLevenbergMarquardtFit",[state,setupIS](ImGuiTestContext* ctx){
        ISFixture::Truth truth;const ISFixture::Truth start{35,300,8e-6};
        const auto m=ISFixture::Measurement(truth,.005,13);
        auto isPanel=setupIS(ctx,m,&start);if(!isPanel)return;
        auto& ui=isPanel->ISAutoForTesting();ctx->Yield(4);
        IM_CHECK(ui.kk.status==LinKKStatus::Ok);
        {auto& is=state->Document().project.panelDefaults.is;is.fitMethod=1;is.multistart=4;is.useKkSigma=true;}ctx->Yield(2);   // Levenberg-Marquardt, DRT starts, sigma from Lin-KK
        ctx->ItemClick("**/Fit IS draft");
        for(int i=0;i<600 && !(state->analysisDraft && !state->analysisDraft->analyses.empty() && state->analysisDraft->analyses.back().contains("score"));++i)ctx->Yield(2);
        IM_CHECK(state->analysisDraft && !state->analysisDraft->analyses.empty());if(!(state->analysisDraft && !state->analysisDraft->analyses.empty()))return;
        const auto& a=state->analysisDraft->analyses.back();
        IM_CHECK(a.optimizer.find("Levenberg")!=std::string::npos);IM_CHECK_EQ(a.weighting,std::string("sigma_Ohm"));
        IM_CHECK(a.covariance_status==std::string("estimated_from_jacobian"));
        for(const auto& v:a.parameters){const double expected=v.element=="R0"?truth.Rs:v.element=="R1"?truth.R1:truth.C1;IM_CHECK_LT(std::abs(v.fitted/expected-1),.05);}
        const double dof=2.*60-3;IM_CHECK_GT(a.score/dof,.4);IM_CHECK_LT(a.score/dof,2.5);   // statistical chi-squared per degree of freedom near one
        ctx->Yield(3);Capture(ctx,"CAP-IS3-lm-statistical-fit");IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("IMP-CVDAT_LabProgramFile",[state](ImGuiTestContext* ctx){
        state->Start(Operation::New);
        const Path source{std::filesystem::path(SST_PROTOTYPE_PYTHON_ROOT).parent_path()/"tests/fixtures/lab_cv/cv_100E+3Hz_295K_7_Cell_2.dat"};
        GuiTests::SetFileDialogAnswers({source});ctx->ItemClick("**/Read import preview...");Wait(ctx,[&]{return state->activeJob==0;});
        IM_CHECK(state->preview.has_value());if(!state->preview)return;
        ctx->ItemClick("**/Confirm import");ctx->Yield(5);
        const auto& project=state->Document().project;IM_CHECK_EQ(project.measurements.size(),1u);if(project.measurements.empty())return;
        const auto m=AnalysisMeasurement(project,project.measurements.front().id);
        IM_CHECK(m.metadata.kind=="CVSweep");IM_CHECK(m.metadata.area_m2.has_value() && std::abs(*m.metadata.area_m2-47.5e-6)<1e-12);
        IM_CHECK(m.metadata.temperature_K.has_value() && std::abs(*m.metadata.temperature_K-295.12)<1e-9);
        IM_CHECK_EQ(m.columns.size(),4u);IM_CHECK_EQ(m.columns[0]->size(),57u);
        Capture(ctx,"IMP-CVDAT-imported");IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("IMP-45",[state,panel](ImGuiTestContext* ctx){
        const Path source{std::filesystem::path(SST_PROTOTYPE_PYTHON_ROOT).parent_path()/"tests/fixtures/plmrg1-synthetic.caplab.json"};GuiTests::SetFileDialogAnswers({source});ctx->MenuClick("//##MainMenuBar/CapLab/Open project...");
        ctx->Yield(4);Wait(ctx,[&]{return state->activeJob==0 && state->Document().path==std::optional<Path>{source};});
        IM_CHECK_EQ(state->Document().project.sweeps.size(),1u);
        IM_CHECK_EQ(std::get<std::string>(state->Document().project.samples[0].metadata.at("arbitrary_owner_key").value),"plmrg1 preserved");
        const auto before=ProjectJson(state->Document().project);
        const Path saved{GuiTests::EvidenceDirectory()/"plmrg1-reopened.caplab.json"};state->Start(Operation::SaveAs,saved);
        Wait(ctx,[&]{return state->activeJob==0 && std::filesystem::exists(saved.Native());});
        const Path reopened{GuiTests::EvidenceDirectory()/"plmrg1-reopened-again.caplab.json"};
        std::filesystem::copy_file(saved.Native(),reopened.Native(),std::filesystem::copy_options::overwrite_existing);
        state->Start(Operation::Open,reopened);Wait(ctx,[&]{return state->activeJob==0 && state->Document().path==std::optional<Path>{reopened};});
        IM_CHECK_EQ(state->Document().project.sweeps.size(),1u);
        IM_CHECK(ProjectJson(state->Document().project).at("samples")==before.at("samples"));
        auto layout=panel->GetState();layout.visible=false;panel->ApplyState(layout);Capture(ctx,"IMP-45-plmrg1-project");
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    // kbvs2 (owner 12-15): Ctrl+R, Ctrl+T runs the analysis; Re-import moved to Ctrl+Alt+4 so Ctrl+4 stays window group 4.
    add("KBVS2-CAP_RunAnalysisChordAndGroupKeys",[state](ImGuiTestContext* ctx){
        state->Start(Operation::New);Wait(ctx,[&]{return state->activeJob==0;});
        GuiTests::ExecuteShortcut(ctx,Application::Get(),"Ctrl+R, Ctrl+T","caplab.analyze");Wait(ctx,[&]{return state->activeJob==0;});
        GuiTests::ExecuteShortcut(ctx,Application::Get(),"Ctrl+4","window.group.4");
        const auto resolver=Application::Get().GetRuntimeServices().keymapResolver.lock();IM_CHECK(resolver && resolver->GetConflicts().empty());
    });
    add("IMP-43",[state,panel](ImGuiTestContext* ctx){
        state->Start(Operation::New);
        const Path source{std::filesystem::path(SST_PROTOTYPE_PYTHON_ROOT).parent_path()/"tests/fixtures/cf_100K_7.dat"};
        GuiTests::SetFileDialogAnswers({source});ctx->ItemClick("**/Read import preview...");Wait(ctx,[&]{return state->activeJob==0;});
        IM_CHECK(state->preview.has_value());if(!state->preview)return;
        ctx->ItemClick("**/Confirm import");ctx->Yield(5);
        const auto id=state->Document().project.measurements.front().id;
        state->Document().selectedMeasurement=id;state->sourceMeasurement=0;
        GuiTests::ExecuteShortcut(ctx,Application::Get(),"Ctrl+Alt+4","caplab.reimport");ctx->Yield(4);Wait(ctx,[&]{return state->activeJob==0 && state->sourceDraft.has_value();});
        IM_CHECK(panel->IsVisible());IM_CHECK(state->sourceDiff.changes.unchanged);ctx->Yield(4);
        auto* window=ImGui::FindWindowByName(panel->ImGuiName().c_str());IM_CHECK(window!=nullptr);if(!window)return;
        ctx->SetRef(window->ID);ctx->WindowFocus(window->ID);
        const auto revision=state->Document().revision;
        ctx->KeyPress(ImGuiKey_F5);ctx->Yield(4);Wait(ctx,[&]{return state->activeJob==0 && state->sourceDraft.has_value();});
        Capture(ctx,"IMP-43-shortcuts");
        ctx->KeyPress(ImGuiKey_Escape);ctx->Yield(4);IM_CHECK(!state->sourceDraft);IM_CHECK(!panel->IsVisible());
        GuiTests::ExecuteShortcut(ctx,Application::Get(),"Ctrl+Alt+4","caplab.reimport");ctx->Yield(4);Wait(ctx,[&]{return state->activeJob==0 && state->sourceDraft.has_value();});
        ctx->Yield(4);window=ImGui::FindWindowByName(panel->ImGuiName().c_str());IM_CHECK(window!=nullptr);if(!window)return;
        ctx->WindowFocus(window->ID);ctx->KeyPress(ImGuiMod_Ctrl|ImGuiKey_Enter);ctx->Yield(5);
        IM_CHECK(!state->sourceDraft);IM_CHECK_EQ(state->Document().revision,revision);IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("IMP-41",[state,panel](ImGuiTestContext* ctx){
        state->Start(Operation::New);
        const Path source{std::filesystem::path(SST_PROTOTYPE_PYTHON_ROOT).parent_path()/"tests/fixtures/cf_100K_7.dat"};
        GuiTests::SetFileDialogAnswers({source});ctx->ItemClick("**/Read import preview...");Wait(ctx,[&]{return state->activeJob==0;});
        IM_CHECK(state->preview.has_value());if(!state->preview)return;
        ctx->ItemClick("**/Confirm import");ctx->Yield(5);IM_CHECK_EQ(state->Document().project.importHistory.size(),1u);
        auto layout=panel->GetState();layout.visible=true;panel->ApplyState(layout);ctx->Yield(5);ctx->SetRef(panel->ImGuiName().c_str());
        const Path script{GuiTests::EvidenceDirectory()/"IMP-41-caplab-replay.py"};
        auto* window=ImGui::FindWindowByName(panel->ImGuiName().c_str());
        ImGuiWindow* settings=nullptr;
        for(auto* child:GImGui->Windows)if(child->Active && child->ParentWindow==window && std::string_view(child->Name).find("/settings_")!=std::string_view::npos)settings=child;
        IM_CHECK(settings!=nullptr);if(!settings)return;
        ctx->ScrollToBottom(settings->ID);ctx->Yield(3);
        GuiTests::SetFileDialogAnswers({script});ctx->ItemClick(ImHashStr("Save import script...",0,settings->ID));
        std::string text,error;IM_CHECK(TextFileIO::Load(script,text,error));
#if DS_PYTHON_CAPI_AVAILABLE
        GuiTests::RunOnMainThread(ctx,[&] {
            PythonGilAcquireScope gil;IM_CHECK(gil.IsActive());
            auto expected=ProjectJson(state->Document().project);expected["id"]=0;expected["engine"]["id"]=0;
            // Rendering resolves these viewport fields independently of the import operation.
            expected["engine"].erase("revision");expected["engine"].erase("nextObjectRevision");
            for(auto& object:expected["engine"]["objects"])if(object.at("type")==5) {
                object.erase("revision");for(const auto* key:{"legend_geometry","ranges","x_ticks","y_ticks"})object["view"].erase(key);
            }
            std::string error;IM_CHECK(TextFileIO::Save(Path{GuiTests::EvidenceDirectory()/"IMP-41-expected.json"},expected.dump(2),error));
            const auto code="_import_scope = {}\nexec("+SST::PythonSource::String(text)+", _import_scope)\n_import_scope['project']['id'] = 0\n_import_scope['project']['engine']['id'] = 0\n_import_scope['project']['engine'].pop('revision', None)\n_import_scope['project']['engine'].pop('nextObjectRevision', None)\nfor _object in _import_scope['project']['engine']['objects']:\n if _object['type'] == 5:\n  _object.pop('revision', None)\n  for _key in ('legend_geometry', 'ranges', 'x_ticks', 'y_ticks'): _object['view'].pop(_key, None)\nimport json\nwith open("+SST::PythonSource::String((GuiTests::EvidenceDirectory()/"IMP-41-actual.json").string())+", 'w') as _evidence: json.dump(_import_scope['project'], _evidence)\nassert _import_scope['project'] == "+SST::PythonSource::Literal(expected)+"\n";
            IM_CHECK(TextFileIO::Save(Path{GuiTests::EvidenceDirectory()/"IMP-41-assert.py"},code,error));
            IM_CHECK_EQ(PyRun_SimpleString(code.c_str()),0);
        });
#endif
        Capture(ctx,"IMP-41-domain-replayed");
    });
    add("IMP-30",[state](ImGuiTestContext* ctx){
        const Path source{std::filesystem::path(SST_PROTOTYPE_PYTHON_ROOT).parent_path()/"tests/fixtures/cf_100K_7.dat"};
        GuiTests::SetFileDialogAnswers({source});ctx->ItemClick("**/Read import preview...");Wait(ctx,[&]{return state->activeJob==0;});
        IM_CHECK(state->preview.has_value());if(!state->preview)return;
        IM_CHECK(state->preview->fullyValidated);
        const auto& measurement=state->preview->bundle?state->preview->samples.front().measurements.front():state->preview->measurement;
        IM_CHECK_EQ(measurement.columns.size(),3u);IM_CHECK_EQ(measurement.columns[0]->size(),40u);IM_CHECK_EQ(measurement.columns[0]->front(),100.);
        Capture(ctx,"IMP-30-preview");
        ctx->ItemClick("**/Confirm import");ctx->Yield(5);IM_CHECK_EQ(state->Document().project.sweeps.size()+state->Document().project.measurements.size(),1u);
        IM_CHECK(state->undo->Undo().HasValue());IM_CHECK(state->Document().project.sweeps.empty() && state->Document().project.measurements.empty());IM_CHECK(state->undo->Redo().HasValue());
        Capture(ctx,"IMP-30-accepted");
    });
    add("IMP-31",[state](ImGuiTestContext* ctx){
        const Path source{std::filesystem::current_path()/"bounded.dat"};std::string text,error;
        for(int i=1;i<=30000;++i)text+=std::to_string(i)+" 1e-9 1e6\n";text+="broken tail\n";
        IM_CHECK(TextFileIO::Save(source,text,error));state->Start(Operation::Preview,source);Wait(ctx,[&]{return state->activeJob==0;});
        IM_CHECK(state->preview.has_value());if(!state->preview)return;IM_CHECK(!state->preview->fullyValidated);
        IM_CHECK_LT(state->preview->measurement.columns[0]->size(),30000u);Capture(ctx,"IMP-31-sample");
        ctx->ItemClick("**/Validate All");Wait(ctx,[&]{return state->activeJob==0;});IM_CHECK(!state->preview.has_value());
        IM_CHECK(state->sourcePreviews.front().error.has_value());Capture(ctx,"IMP-31-invalid-tail");
    });
    add("IMP-32",[state](ImGuiTestContext* ctx){
        const Path source{std::filesystem::current_path()/"refresh.dat"};std::string error;
        IM_CHECK(TextFileIO::Save(source,"# T=300 K\n100 1e-9 1e6\n1000 2e-9 1e6\n",error));
        GuiTests::SetFileDialogAnswers({source});ctx->ItemClick("**/Read import preview...");Wait(ctx,[&]{return state->activeJob==0;});
        ctx->ItemClick("**/Confirm import");ctx->Yield(4);
        IM_CHECK(!state->Document().project.measurements.empty());if(ctx->IsError())return;
        const auto id=state->Document().project.measurements.back().id;state->sourceMeasurement=id;
        IM_CHECK(TextFileIO::Save(source,"# T=300 K\n100 3e-9 1e6\n1000 2e-9 1e6\n",error));
        state->Start(Operation::Reimport);Wait(ctx,[&]{return state->activeJob==0;});
        IM_CHECK(state->sourceDraft.has_value());IM_CHECK_EQ(state->sourceDiff.changes.changedCells,1u);
        ctx->ItemClick("**/Apply");ctx->Yield(4);IM_CHECK(!state->sourceDraft.has_value());
        const auto revision=state->Document().revision;state->sourceMeasurement=id;state->Start(Operation::Reimport);Wait(ctx,[&]{return state->activeJob==0;});
        IM_CHECK(state->sourceDiff.changes.unchanged);Capture(ctx,"IMP-32-no-op");
        ctx->ItemClick("**/Apply");ctx->Yield(3);IM_CHECK_EQ(state->Document().revision,revision);
    });
    add("IMP-33",[state](ImGuiTestContext* ctx){
        const auto root=std::filesystem::current_path()/"manifest-guard";std::filesystem::create_directories(root/"data");std::string error;
        for(const auto* name:{"first.dat","last.dat"})IM_CHECK(TextFileIO::Save(Path{root/"data"/name},"100 1e-9 1e6\n",error));
        const Path manifest{root/"manifest.json"};IM_CHECK(TextFileIO::Save(manifest,R"({"textdata":{"samples":[{"name":"Guard","as_data_dir":"data"}]}})",error));
        state->importOptions.profile="propho_json";state->validateImport=true;state->Start(Operation::Preview,manifest);Wait(ctx,[&]{return state->activeJob==0;});
        IM_CHECK(state->preview.has_value());if(!state->preview)return;
        IM_CHECK_EQ(state->preview->constituentFiles.size(),2u);
        const auto revision=state->Document().revision;
        IM_CHECK(TextFileIO::Save(Path{root/"data/last.dat"},"100 4e-9 1e6\n",error));
        IM_CHECK(!state->commands->Execute(CommandID{"caplab.import"}).HasValue());IM_CHECK_EQ(state->Document().revision,revision);
        Capture(ctx,"IMP-33-stale-bundle-rejected");
    });
}
}
int main(int argc,char** argv){return GuiTests::Run(argc,argv,SetupApplication,Register);}
