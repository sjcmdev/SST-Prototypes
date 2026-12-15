#include "Core/Testing/GuiTestHarness.hpp"
#include "Core/Testing/GuiTestFileDialogs.hpp"
#include "Core/App/Application.hpp"
#include "Core/Presentation/EditorLayer.hpp"
#include "Core/Presentation/Panels/WindowWorkspace.hpp"
#include "Presentation/Panels/ModelFormulaPanel.hpp"
#include "Presentation/Panels/RawPlotPanel.hpp"
#include "IO/JFMProjectBundleSerializer.hpp"
#include "Analysis/JFMRuntimeGpu.hpp"
#include "Analysis/Solver/gpu/gpu_backend.hpp"
#include "App/JFMUserSettings.hpp"
#include <imgui_internal.h>
#include <imgui_te_engine.h>
#include <imgui_te_context.h>
#include <GLFW/glfw3.h>
#include <fstream>
#include <sst/physics/jfm_model.hpp>
#include <algorithm>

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
        auto state=panel->GetState();state.visible=true;state.dockId=0;state.x=10;state.y=25;state.width=1340;state.height=735;
        panel->ApplyState(state);(void)app.GetEditorLayer().GetWindows()->Apply({WindowAction::Float,panel->GetId()});
        ctx->Yield(6);auto* w=ImGui::FindWindowByName(panel->ImGuiName().c_str());IM_CHECK(w!=nullptr);if(!w)return;
        ctx->WindowFocus(w->ID);ctx->SetRef(w->ID);ctx->Yield(2);formula=w->GetID("##formula");
    }
    void ClickLabel(ImGuiTestContext* ctx,const char* label) {
        ImGuiID found=0;
        for(auto* window:GImGui->Windows)if(window->Active) {
            ImGuiTestItemList items;ctx->GatherItems(&items,window->ID);
            for(const auto& item:items)if(std::string_view(item.DebugLabel)==label||(item.ParentID&&item.ID==ImHashStr(label,0,item.ParentID)))found=item.ID;
        }
        IM_CHECK_NE(found,0u);if(found)ctx->ItemClick(found);ctx->Yield(3);
    }
    void Nodes(ImGuiTestContext* ctx) {ctx->ItemOpen("Model nodes");ctx->Yield(5);}
    std::chrono::steady_clock::time_point lastLinkEdit;
    void Link(ImGuiTestContext* ctx,NodeId source,NodeId target,int pin) {
        ctx->Yield(3);auto& view=panel->Nodes();
        IM_CHECK(view.pinPositions.contains({source,-1}));IM_CHECK(view.pinPositions.contains({target,pin}));
        ctx->MouseMoveToPos(view.pinPositions.at({source,-1}));ctx->MouseDown();ctx->Yield(2);
        ctx->MouseMoveToPos(view.pinPositions.at({target,pin}));ctx->Yield(2);
        lastLinkEdit=std::chrono::steady_clock::now();ctx->MouseUp();ctx->Yield(2);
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
        ctx->Yield(8);Show(ctx);Ready(ctx);ctx->ItemClose("Model nodes");ctx->Yield(2);
    }
    void Text(ImGuiTestContext* ctx,const char* value) {
        ctx->ItemClick(formula,0,ImGuiTestOpFlags_NoCheckHoveredId);ctx->KeyPress(ImGuiMod_Ctrl|ImGuiKey_A);ctx->KeyChars(value);
        auto* window=ImGui::FindWindowByName(panel->ImGuiName().c_str());
        ctx->MouseMoveToPos(window->TitleBarRect().GetCenter());ctx->MouseClick();ctx->Yield(3);
    }
    void Capture(ImGuiTestContext* ctx,const char* name) {
        ctx->Yield(4);ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,name,IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));
        IM_CHECK(ctx->CaptureScreenshot());
    }
};
}
namespace SST::Prototypes::JFM {
void RegisterJFMModelTests(ImGuiTestEngine* engine,Application& app,Ref<JFMUserSettingsStore> settings) {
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
    add("MRT-UI-01",[f](ImGuiTestContext* ctx){
        f->Nodes(ctx);auto& s=f->docs->Session(f->project);const auto hash=s.completion->semanticHash;
        const auto divide=std::find_if(s.draft->ir.nodes.begin(),s.draft->ir.nodes.end(),[](auto n){return n.op==Op::Divide;})->id;
        const auto old=s.draft->ir.output;
        const auto iph=std::find_if(s.draft->ir.nodes.begin(),s.draft->ir.nodes.end(),[](auto n){return n.op==Op::Parameter&&n.parameter==ParameterId(20);})->id;
        f->ClickLabel(ctx,"Add node");f->ClickLabel(ctx,"Subtract");
        f->Wait(ctx,[&]{return s.draft->authoredIR&&s.draft->authoredIR->nodes.size()>s.draft->ir.nodes.size();});
        const auto target=s.draft->authoredIR->nodes.back().id;
        f->Link(ctx,divide,target,0);f->Link(ctx,iph,target,1);f->Ready(ctx);
        f->ClickLabel(ctx,"##output-node");const auto label=std::to_string(std::uint32_t(target))+" Subtract";f->ClickLabel(ctx,label.c_str());f->Ready(ctx);
        IM_CHECK_EQ(s.draft->authoredIR->output,target);IM_CHECK_EQ(s.completion->semanticHash,hash);
        IM_CHECK_EQ(s.preview->revision->model.revision,s.draft->revision);IM_CHECK(s.draft->text.find("Iph")!=std::string::npos);
        const auto valid=s.preview;const auto revision=s.draft->revision,job=s.compileJob;
        f->Link(ctx,NodeId(0),target,0);ctx->Yield(3);
        IM_CHECK(s.nodeDiagnostic.has_value());if(ctx->IsError())return;
        IM_CHECK_EQ(s.nodeDiagnostic->node,target);IM_CHECK_EQ(*s.nodeDiagnostic->pin,0u);
        IM_CHECK_EQ(s.draft->revision,revision);IM_CHECK(s.preview==valid);
        f->ClickLabel(ctx,"Collapse");ctx->Yield(3);IM_CHECK_EQ(s.compileJob,job);IM_CHECK_EQ(s.draft->revision,revision);
        IM_CHECK(!s.draft->layout.empty());
        auto title=f->panel->Nodes().titlePositions.at(old);ctx->MouseMoveToPos({title.x+40,title.y+5});ctx->MouseDown();
        ctx->MouseMoveToPos({title.x+75,title.y+5});ctx->Yield(3);ctx->MouseUp();ctx->Yield(3);
        IM_CHECK_EQ(s.compileJob,job);IM_CHECK_EQ(s.draft->revision,revision);
        auto moved=std::find_if(s.draft->layout.begin(),s.draft->layout.end(),[&](const auto& p){return p.node==old;});
        IM_CHECK(moved!=s.draft->layout.end());if(ctx->IsError())return;
        const auto movedX=moved->x;
        ctx->KeyPress(ImGuiMod_Ctrl|ImGuiKey_Z);ctx->Yield(3);
        IM_CHECK(std::none_of(s.draft->layout.begin(),s.draft->layout.end(),[&](const auto& p){return p.node==old;}));
        ctx->KeyPress(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_Z);ctx->Yield(3);
        IM_CHECK(std::any_of(s.draft->layout.begin(),s.draft->layout.end(),[&](const auto& p){return p.node==old&&p.x==movedX;}));
        IM_CHECK_EQ(s.compileJob,job);IM_CHECK_EQ(s.draft->revision,revision);
        ctx->ItemClose("Model nodes");ctx->ItemClick("Fit model");f->Wait(ctx,[&]{return bool(s.result);});
        IM_CHECK_EQ(s.result->fit.revision,revision);
        f->Nodes(ctx);const auto saved=ImGui::GetStyle();
        for(bool light:{false,true}){if(light)ImGui::StyleColorsLight();else ImGui::GetStyle()=saved;f->Capture(ctx,light?"modelrt2b-nodes-light.png":"modelrt2b-nodes-dark.png");}
        ImGui::GetStyle()=saved;
        const auto characteristic=f->store->GetSelectedCharacteristicId();
        f->app.GetEventBusRef()->Queue(PlotRequested{f->project,"MRT node preview",{{"mrt-nodes","Node-authored IV",{characteristic},{},{}}}});
        f->panel->SetVisible(false);ctx->Yield(12);IM_CHECK_GT(f->raw->RuntimePreviewFrameMs(),0);
        for(bool light:{false,true}){if(light)ImGui::StyleColorsLight();else ImGui::GetStyle()=saved;f->Capture(ctx,light?"modelrt2b-preview-light.png":"modelrt2b-preview-dark.png");}
        ImGui::GetStyle()=saved;f->Show(ctx);f->Nodes(ctx);
        // Largest builtin: real pin drags, production command/debounce/preview path.
        GuiTests::RunOnMainThread(ctx,[&]{auto d=DefaultJFMModelDraft();d.authoredIR=sst::physics::jfmModelDefinition(sst::physics::JfmBuiltin::SDRsRshAlphaRsh2Iph);
            d.parameters=d.authoredIR->parameters;IM_CHECK(f->docs->Edit({f->project,d}).HasValue());});
        ctx->Yield(3);f->Ready(ctx);f->Nodes(ctx);
        const auto& graph=*s.draft->authoredIR;const auto block=graph.output;
        const auto i0=std::find_if(graph.nodes.begin(),graph.nodes.end(),[](auto n){return n.op==Op::Parameter&&n.parameter==ParameterId(0);})->id;
        const auto photo=std::find_if(graph.nodes.begin(),graph.nodes.end(),[](auto n){return n.op==Op::Parameter&&n.parameter==ParameterId(6);})->id;
        const auto pin=int(JFMNodeArity(graph.nodes.back())-1);
        for(int i=0;i<11;++i){const auto before=s.draft->revision;f->Link(ctx,i%2?photo:i0,block,pin);const auto start=f->lastLinkEdit;
            f->Wait(ctx,[&]{return s.draft->revision!=before&&!s.compiling&&s.preview->revision->model.revision==s.draft->revision;});
            if(i)ctx->LogInfo("node_edit_preview_ms=%.6f compile_ms=%.6f",std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count(),s.completion->compileMs);
        }
        for(int set=0;set<2;++set)for(int i=0;i<11;++i){ctx->Yield(2);ctx->LogInfo("node_frame_ms=%.6f aa_set=%d",f->panel->Nodes().FrameMs(),set);}
        ctx->LogInfo("largest_builtin_nodes=%zu",s.draft->authoredIR->nodes.size());
    });
    add("MRT-UI-02",[f](ImGuiTestContext* ctx){
        f->Text(ctx,"V / R - Iph + 1e-4[A]");f->Ready(ctx);
        IM_CHECK_EQ(f->store->GetModelDraft(f->project)->text,std::string("V / R - Iph + 1e-4[A]"));
        f->Show(ctx);
        ctx->KeyPress(ImGuiMod_Ctrl|ImGuiKey_Z);ctx->Yield(3);f->Ready(ctx);
        IM_CHECK_EQ(f->store->GetModelDraft(f->project)->text,std::string("V / R - Iph"));
        ctx->KeyPress(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_Z);ctx->Yield(3);f->Ready(ctx);
        IM_CHECK_EQ(f->store->GetModelDraft(f->project)->text,std::string("V / R - Iph + 1e-4[A]"));
    });
    add("MRT-UI-06",[f](ImGuiTestContext* ctx){
        // Shared CodeEditor in host-history mode: Ctrl+Z inside the editor is one app undo of the typing gesture,
        // never an editor-local undo on top of it; Ctrl+Shift+Z and Ctrl+Y redo through the app.
        ctx->ItemClick(f->formula,0,ImGuiTestOpFlags_NoCheckHoveredId);ctx->KeyPress(ImGuiKey_End);ctx->KeyChars(" + 2e-4[A]");ctx->Yield(3);f->Ready(ctx);
        IM_CHECK_EQ(f->store->GetModelDraft(f->project)->text,std::string("V / R - Iph + 2e-4[A]"));
        ctx->KeyPress(ImGuiMod_Ctrl|ImGuiKey_Z);ctx->Yield(3);f->Ready(ctx);
        IM_CHECK_EQ(f->store->GetModelDraft(f->project)->text,std::string("V / R - Iph"));
        ctx->KeyPress(ImGuiMod_Ctrl|ImGuiKey_Y);ctx->Yield(3);f->Ready(ctx);
        IM_CHECK_EQ(f->store->GetModelDraft(f->project)->text,std::string("V / R - Iph + 2e-4[A]"));
        ctx->KeyPress(ImGuiMod_Ctrl|ImGuiKey_Z);ctx->Yield(3);f->Ready(ctx);
        ctx->KeyPress(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_Z);ctx->Yield(3);f->Ready(ctx);
        IM_CHECK_EQ(f->store->GetModelDraft(f->project)->text,std::string("V / R - Iph + 2e-4[A]"));
    });
    add("MRT-UI-03",[f](ImGuiTestContext* ctx){
        auto* window=ImGui::FindWindowByName(f->panel->ImGuiName().c_str());IM_CHECK(window!=nullptr);
        ImGuiTestItemList items;ctx->GatherItems(&items,window->ID);ImGuiID start=0;
        for(const auto& item:items)if(std::string_view(item.DebugLabel)=="##start"){start=item.ID;break;}
        IM_CHECK_NE(start,0u);if(!start)return;
        ctx->ItemInputValue(start,6.0f);ctx->ItemClick(f->formula,0,ImGuiTestOpFlags_NoCheckHoveredId);ctx->KeyPress(ImGuiKey_Escape);ctx->Yield(3);f->Ready(ctx);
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
        f->Show(ctx);f->Nodes(ctx);ctx->Yield(8);IM_CHECK_GT(f->panel->Nodes().pinPositions.size(),10u);
        GuiTests::RunOnMainThread(ctx,[&]{auto d=*f->docs->Session(f->project).draft;d.authoredIR=d.ir;
            for(auto& n:d.authoredIR->nodes){n.id=NodeId(std::uint32_t(n.id)+0x80000000u);for(auto& id:n.operands)id=NodeId(std::uint32_t(id)+0x80000000u);}
            d.authoredIR->output=NodeId(std::uint32_t(d.authoredIR->output)+0x80000000u);IM_CHECK(f->docs->Edit({f->project,d}).HasValue());});
        ctx->Yield(4);f->Ready(ctx);ctx->Yield(5);IM_CHECK_GT(f->panel->Nodes().pinPositions.size(),10u);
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
    add("MRT-UI-06",[f,settings](ImGuiTestContext* ctx){
        // Earlier GUI fixtures explicitly select CPU; this case owns its backend setting.
        GuiTests::RunOnMainThread(ctx,[&]{auto config=settings->GetSnapshot().fitMonteCarlo;config.preferGpu=true;settings->SetFitMonteCarloSettings(config);});
        ctx->ItemClick("Fit model");auto& s=f->docs->Session(f->project);f->Wait(ctx,[&]{return bool(s.result);});
        if(ctx->IsError())return;
        const auto run=s.result->fit.id;const auto revision=s.result->fit.revision;
        const auto compilation=PrepareJFMRuntimeGpu(*s.valid);
        ctx->LogInfo("backend=%s reason=%s probe=%s",s.result->fit.backend.c_str(),s.result->fit.fallbackReason.c_str(),compilation.reason.c_str());
        if(compilation.kernel)IM_CHECK_EQ(s.result->fit.backend,std::string("nvrtc-fp64-v1"));
        else {
            IM_CHECK(!gpuQueryDevice().available||compilation.reason.starts_with("NVRTC unavailable")||compilation.reason=="CUDA/NVRTC is not built");
            IM_CHECK_EQ(s.result->fit.backend,std::string("cpu-vm"));
            IM_CHECK(!s.result->fit.fallbackReason.empty());
            IM_CHECK_EQ(s.result->fit.fallbackReason,compilation.reason);
        }
        // GuiFunc runs after NewFrame; TestFunc resumes before EndFrame closes the implicit window.
        ctx->Test->GuiFunc=[](ImGuiTestContext*){ImGui::LogToBuffer();};ctx->Yield();
        const std::string rendered=GImGui->LogBuffer.c_str();
        ImGui::LogFinish();ctx->Test->GuiFunc=nullptr;
        IM_CHECK(rendered.find("Backend: "+s.result->fit.backend)!=std::string::npos);
        if(!compilation.kernel)IM_CHECK(rendered.find("Backend reason: "+s.result->fit.fallbackReason)!=std::string::npos);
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
}
