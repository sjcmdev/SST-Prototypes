#include "Core/Testing/GuiTestHarness.hpp"
#include "Core/Testing/GuiTestFileDialogs.hpp"
#include "Core/App/Application.hpp"
#include "Core/Presentation/EditorLayer.hpp"
#include "Core/Presentation/Panels/WindowWorkspace.hpp"
#include "Presentation/Panels/ModelFormulaPanel.hpp"
#include "Presentation/Panels/RawPlotPanel.hpp"
#include "IO/JFMProjectBundleSerializer.hpp"
#include <imgui_internal.h>
#include <imgui_te_engine.h>
#include <imgui_te_context.h>
#include <GLFW/glfw3.h>
#include <fstream>

using namespace SST;
using namespace SST::Prototypes::JFM;
using namespace sst::math::model;
namespace {
struct Fixture {
    Application& app;
    Ref<ModelFormulaPanel> panel;
    Ref<RawPlotPanel> raw;
    Ref<JFMWorkspaceStore> store;
    Ref<JFMModelDocuments> docs;
    ProjectHandle project{};
    ImGuiID formula = 0;
    void Wait(ImGuiTestContext* ctx,const std::function<bool()>& done) {
        const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(30);
        while(!ctx->IsError()&&!done()&&std::chrono::steady_clock::now()<end){ctx->Yield();std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        IM_CHECK(done());
    }
    void Ready(ImGuiTestContext* ctx) {Wait(ctx,[&]{auto& s=docs->Session(project);return s.draft&&s.valid&&!s.compiling&&s.draft->revision==s.valid->model.revision;});}
    void Show(ImGuiTestContext* ctx) {
        if(!panel->IsVisible())ctx->MenuClick("//##MainMenuBar/View/Model Formula");
        auto state=panel->GetState();state.visible=true;state.dockId=0;state.x=10;state.y=45;state.width=1340;state.height=680;
        panel->ApplyState(state);(void)app.GetEditorLayer().GetWindows()->Apply({WindowAction::Float,panel->GetId()});
        ctx->Yield(6);auto* w=ImGui::FindWindowByName(panel->ImGuiName().c_str());IM_CHECK(w!=nullptr);if(!w)return;
        ctx->WindowFocus(w->ID);ctx->SetRef(w->ID);ctx->Yield(2);formula=w->GetID("##formula");
    }
    void Reset(ImGuiTestContext* ctx) {
        GuiTests::RunOnMainThread(ctx,[&]{
            project=store->CreateProject("MRT formula journey");JFMCharacteristic c;c.info.name="500 ohm, signed IV";c.info.temperatureK=300;
            for(int i=0;i<41;++i){double v=-.2+i*.02;c.data.voltage.push_back(v);c.data.current.push_back(v/500-.001);}
            store->AddImportedCharacteristics({std::move(c)});
            JFMModelDraft draft;draft.text="V / R - Iph";draft.sigmaA=1e-5;draft.samples=32;
            draft.parameters={{ParameterId(10),"R",{ohm},450,10,10000,true},{ParameterId(20),"Iph",{amp},.0011,-1,1,true}};
            IM_CHECK(docs->Edit({project,draft}).HasValue());
        });
        ctx->Yield(8);Show(ctx);Ready(ctx);
    }
    void Text(ImGuiTestContext* ctx,const char* value) {
        ctx->ItemClick(formula);ctx->KeyPress(ImGuiMod_Ctrl|ImGuiKey_A);ctx->KeyChars(value);
        auto* window=ImGui::FindWindowByName(panel->ImGuiName().c_str());
        ctx->MouseMoveToPos(window->TitleBarRect().GetCenter());ctx->MouseClick();ctx->Yield(3);
    }
    void Capture(ImGuiTestContext* ctx,const char* name) {
        ctx->Yield(4);ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,name,IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));
        IM_CHECK(ctx->CaptureScreenshot());
    }
};
}
void RegisterJFMModelTests(ImGuiTestEngine* engine,Application& app) {
    auto f=std::make_shared<Fixture>(Fixture{app});
    for(const auto& entry:app.GetEditorLayer().PanelsForTesting()) {
        if(auto panel=std::dynamic_pointer_cast<ModelFormulaPanel>(entry.panel))f->panel=panel;
        if(auto raw=std::dynamic_pointer_cast<RawPlotPanel>(entry.panel))f->raw=raw;
    }
    if(!f->panel)throw std::runtime_error("Missing formula editor");f->store=f->panel->Workspace();f->docs=f->panel->Documents();
    auto add=[&](const char* name,ImFuncPtr(ImGuiTestTestFunc) body) {
        auto* test=IM_REGISTER_TEST(engine,"JFM",name);
        test->TestFunc=[f,body](ImGuiTestContext* ctx){f->Reset(ctx);if(!ctx->IsError())body(ctx);};
    };
    add("MRT-UI-02",[f](ImGuiTestContext* ctx){
        f->Text(ctx,"V / R - Iph + 1e-4[A]");f->Ready(ctx);
        IM_CHECK_EQ(f->store->GetModelDraft(f->project)->text,std::string("V / R - Iph + 1e-4[A]"));
        f->Show(ctx);
        ctx->KeyPress(ImGuiMod_Ctrl|ImGuiKey_Z);ctx->Yield(3);f->Ready(ctx);
        IM_CHECK_EQ(f->store->GetModelDraft(f->project)->text,std::string("V / R - Iph"));
        ctx->KeyPress(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_Z);ctx->Yield(3);f->Ready(ctx);
        IM_CHECK_EQ(f->store->GetModelDraft(f->project)->text,std::string("V / R - Iph + 1e-4[A]"));
    });
    add("MRT-UI-03",[f](ImGuiTestContext* ctx){
        auto* window=ImGui::FindWindowByName(f->panel->ImGuiName().c_str());IM_CHECK(window!=nullptr);
        ImGuiTestItemList items;ctx->GatherItems(&items,window->ID);ImGuiID start=0;
        for(const auto& item:items)if(std::string_view(item.DebugLabel)=="##start"){start=item.ID;break;}
        IM_CHECK_NE(start,0u);if(!start)return;
        ctx->ItemInputValue(start,6.0f);ctx->ItemClick(f->formula);ctx->KeyPress(ImGuiKey_Escape);ctx->Yield(3);f->Ready(ctx);
        const auto d=f->store->GetModelDraft(f->project);IM_CHECK_EQ(d->parameters[0].value,600.0);IM_CHECK(d->parameters[0].signature.unit==ohm);
        const auto saved=ImGui::GetStyle();
        for(bool light:{false,true}) {
            if(light)ImGui::StyleColorsLight();else ImGui::GetStyle()=saved;
            f->Capture(ctx,light?"modelrt2a-light.png":"modelrt2a-dark.png");
        }
        ImGui::GetStyle()=saved;
    });
    add("MRT-UI-04",[f](ImGuiTestContext* ctx){
        const auto first=f->project;const auto firstCompiled=f->docs->Session(first).valid;
        GuiTests::RunOnMainThread(ctx,[&]{
            f->project=f->store->CreateProject("Second formula document");auto draft=DefaultJFMModelDraft();
            IM_CHECK(f->docs->Edit({f->project,draft}).HasValue());
        });
        ctx->Yield(6);f->Ready(ctx);IM_CHECK(f->docs->Session(f->project).valid!=firstCompiled);
        GuiTests::RunOnMainThread(ctx,[&]{IM_CHECK(f->store->SetActiveProject(first));});ctx->Yield(6);
        IM_CHECK(f->docs->Session(first).valid==firstCompiled);
        IM_CHECK(ImGui::GetIO().ConfigDebugHighlightIdConflicts);IM_CHECK_LE(GImGui->DebugDrawIdConflictsCount,1);
    });
    add("MRT-UI-05",[f](ImGuiTestContext* ctx){
        auto& s=f->docs->Session(f->project);const auto last=s.preview;IM_CHECK(last!=nullptr);
        f->Text(ctx,"V / R - )");f->Wait(ctx,[&]{return !s.compiling&&s.completion->diagnostic.has_value();});
        if(ctx->IsError())return;
        IM_CHECK(s.preview!=nullptr);IM_CHECK_EQ(s.valid->model.revision,last->revision->model.revision);
        IM_CHECK(s.completion->diagnostic->source.end>0);IM_CHECK(s.completion->worker!=std::this_thread::get_id());
        f->Text(ctx,"V / R - Iph");f->Ready(ctx);
        if(ctx->IsError())return;
        GuiTests::RunOnMainThread(ctx,[&]{auto d=*s.draft;d.samples=30000;IM_CHECK(f->docs->Edit({f->project,d}).HasValue());});ctx->Yield(3);
        ctx->ItemClick("MC model");f->Wait(ctx,[&]{auto status=f->app.GetJobSystemHandle().lock()->TryGetStatus(s.runJob);return status==JobStatus::Running;});
        if(ctx->IsError())return;
        const auto start=std::chrono::steady_clock::now();ctx->ItemClick("Cancel model run");
        f->Wait(ctx,[&]{return f->app.GetJobSystemHandle().lock()->TryGetStatus(s.runJob)==JobStatus::Cancelled;});
        ctx->LogInfo("cancel_ms=%.6f",std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
        ctx->ItemClick("MC model");f->Wait(ctx,[&]{return f->app.GetJobSystemHandle().lock()->TryGetStatus(s.runJob)==JobStatus::Running;});
        const auto editedJob=s.runJob;
        GuiTests::RunOnMainThread(ctx,[&]{auto d=*s.draft;d.text="V / R - Iph + 1e-4[A]";IM_CHECK(f->docs->Edit({f->project,d}).HasValue());});
        f->Text(ctx,"V / R - Iph + 2e-4[A]");f->Ready(ctx);
        f->Wait(ctx,[&]{return f->app.GetJobSystemHandle().lock()->TryGetStatus(editedJob)==JobStatus::Cancelled;});
        IM_CHECK_EQ(s.valid->model.revision,s.draft->revision);
        const auto id=f->store->GetSelectedCharacteristicId();
        f->app.GetEventBusRef()->Queue(PlotRequested{f->project,"MRT preview",{{"mrt","Signed IV",{id},{},{}}}});ctx->Yield(12);
        const auto previous=ImGui::GetStyle();f->panel->SetVisible(false);ctx->Yield(6);
        IM_CHECK_GT(f->raw->RuntimePreviewFrameMs(),0);
        for(int i=0;i<11;++i){ctx->Yield(2);ctx->LogInfo("preview_overlay_frame_ms=%.6f raw_plot_frame_ms=%.6f",f->raw->RuntimePreviewFrameMs(),f->raw->PlotFrameMs());}
        for(bool light:{false,true}) {
            if(light)ImGui::StyleColorsLight();else ImGui::GetStyle()=previous;
            f->Capture(ctx,light?"modelrt2a-preview-light.png":"modelrt2a-preview-dark.png");
        }
        ImGui::GetStyle()=previous;
    });
    add("MRT-UI-06",[f](ImGuiTestContext* ctx){
        ctx->ItemClick("Fit model");auto& s=f->docs->Session(f->project);f->Wait(ctx,[&]{return bool(s.result);});
        if(ctx->IsError())return;
        const auto run=s.result->fit.id;const auto revision=s.result->fit.revision;
        GuiTests::RunOnMainThread(ctx,[&]{auto draft=*s.draft;draft.layout.push_back({NodeId(1),15,25});IM_CHECK(f->docs->Edit({f->project,draft}).HasValue());});
        const auto compileJob=s.compileJob;ctx->Yield(5);IM_CHECK_EQ(s.compileJob,compileJob);
        f->Text(ctx,"V / R - Iph + 1e-4[A]");f->Ready(ctx);
        const auto suffix=std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        const auto root=Path::FromResolved(GuiTests::EvidenceDirectory()/("modelrt2a-"+suffix+".jfm"));
        GuiTests::SetFileDialogAnswers({root});ctx->MenuClick("//##MainMenuBar/File/Save Project Bundle As...");
        f->Wait(ctx,[&]{return std::filesystem::exists((root/Path("project.yaml")).Native())&&!f->store->IsDirty(f->project);});
        const auto copy=Path::FromResolved(GuiTests::EvidenceDirectory()/("reopened-"+suffix+".jfm"));
        std::filesystem::copy(root.Native(),copy.Native(),std::filesystem::copy_options::recursive);
        const auto before=f->project;
        GuiTests::SetFileDialogAnswers({copy});ctx->MenuClick("//##MainMenuBar/File/Open Project Bundle...");
        f->Wait(ctx,[&]{return f->store->GetActiveProjectHandle()!=before;});f->project=f->store->GetActiveProjectHandle();
        ctx->Yield(6);f->Ready(ctx);f->Show(ctx);
        const auto snapshot=f->store->GetProjectSnapshot(f->project);
        IM_CHECK_EQ(snapshot.runtimeRuns.front().revision,revision);IM_CHECK_EQ(snapshot.runtimeDraft->layout.size(),1u);
        ctx->ItemClick("Stored model runs");ctx->Yield(3);
        auto* window=ImGui::FindWindowByName(f->panel->ImGuiName().c_str());ImGuiTestItemList items;ctx->GatherItems(&items,window->ID);
        ImGuiID stored=0;for(const auto& item:items)if(std::string_view(item.DebugLabel).starts_with(run))stored=item.ID;
        IM_CHECK_NE(stored,0u);if(!stored)return;ctx->ItemClick(stored);
        f->Wait(ctx,[&]{return !f->docs->Session(f->project).compiling;});
        IM_CHECK_EQ(f->docs->Session(f->project).preview->revision->model.revision,revision);
        IM_CHECK(f->docs->Session(f->project).draft->revision!=revision);
        f->Capture(ctx,"modelrt2a-older-run.png");
    });
}
