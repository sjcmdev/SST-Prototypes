#undef main
#define IMGUI_DEFINE_MATH_OPERATORS
#include "Core/Testing/GuiTestHarness.hpp"
#include "Core/Testing/GuiTestFileDialogs.hpp"
#include "Core/App/Application.hpp"
#include "Core/Presentation/EditorLayer.hpp"
#include "Core/Presentation/Panels/WindowWorkspace.hpp"
#include "Core/Events/EditorUiEvents.hpp"
#include "Core/App/UiConfig.hpp"
#include "Panel.hpp"
#include "PlotUi.hpp"
#include "Vendor/ImGuiNotify/win32Example/fonts/IconsFontAwesome6.h"
#include <imgui_internal.h>
#include <imgui_te_engine.h>
#include <imgui_te_context.h>
#include <implot_internal.h>
#include <GLFW/glfw3.h>
#include <chrono>
#include <fstream>
#include <thread>
namespace SST { void SetupApplication(Application&); }
using namespace SST;
using namespace SST::ScapsLab;
namespace {
void Wait(ImGuiTestContext* ctx,const std::function<bool()>& done,int seconds=120) {
    const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(seconds);
    while(!ctx->IsError() && !done() && std::chrono::steady_clock::now()<end) {ctx->Yield();std::this_thread::sleep_for(std::chrono::milliseconds(2));}
    IM_CHECK(done());
}
ImGuiID Item(ImGuiTestContext* ctx,const char* label) {
    ImGuiTestItemList items;ctx->GatherItems(&items,ctx->GetRef());
    for(auto& item:items)if(std::string_view(item.DebugLabel)==label || (item.ParentID && item.ID==ImHashStr(label,0,item.ParentID)))return item.ID;
    return 0;
}
void Click(ImGuiTestContext* ctx,const char* label) {
    const auto id=Item(ctx,label);IM_CHECK_NE(id,0u);if(id)ctx->ItemClick(id);ctx->Yield(3);
}
void Exact(ImGuiTestContext* ctx,ImGuiID id,const char* value) {
    IM_CHECK_NE(id,0u);if(!id)return;
    ctx->KeyDown(ImGuiMod_Ctrl);ctx->ItemClick(id);ctx->KeyUp(ImGuiMod_Ctrl);
    ctx->KeyPress(ImGuiMod_Ctrl|ImGuiKey_A);ctx->KeyChars(value);ctx->KeyPress(ImGuiKey_Enter);ctx->Yield(4);
}
struct Fixture {
    Application& app;Workflow* w=nullptr;GLFWwindow* native=glfwGetCurrentContext();
    std::string text,startupPath;std::size_t startupDevices=0;bool startupCaptured=false;Ref<Panel> page,secondary;WindowLayout layout;bool surface=false,layoutReady=false;int view=0;float width=1320;
    void Idle(ImGuiTestContext* ctx) {Wait(ctx,[&]{return !w->Pending();});}
    template<class T> void Exec(ImGuiTestContext* ctx,const T& command) {const auto reply=w->Exec(command);IM_CHECK(reply.value("ok",false));Idle(ctx);}
    void Reset(ImGuiTestContext* ctx) {
        if(!startupCaptured){Idle(ctx);startupPath=w->path;startupDevices=w->project.devices.size();startupCaptured=true;}
        surface=false;page.reset();secondary.reset();for(auto& panel:app.GetEditorLayer().GetWindows()->Windows())panel->SetVisible(false);w->autoRecalculate=w->autoRecalculateBand=false;w->CancelAll();Idle(ctx);
        Exec(ctx,Cmd::NewProject::With({{"template","pn"}}));
        auto draft=CreateRef<ProjectDraft>(*w->Current().draft);draft->project.voltage.start_V=0;draft->project.voltage.stop_V=.1;draft->project.voltage.step_V=.05;
        Exec(ctx,Cmd::EditDocument::Make(draft));Exec(ctx,Cmd::SetRunPlan::Make(CreateRef<const RunPlan>()));
        ctx->Yield(8);const auto loaded=app.GetEditorLayer().GetWindows()->LoadLayout(layout);IM_CHECK(bool(loaded));
        for(auto& p:app.GetEditorLayer().GetWindows()->Windows())p->SetVisible(false);ctx->Yield(4);
        w->plotSession.settings.ivAbsoluteLog=false;w->plotSession.ResetRanges();
        w->Current().selectedLayer=0;w->Current().selectedInterface=-1;w->focusPanel=w->focusView=-1;
        GuiTests::SetFileDialogAnswers({});width=1320;ctx->Yield(3);IM_CHECK_EQ(glfwGetWindowAttrib(native,GLFW_VISIBLE),GLFW_FALSE);
    }
    void Show(ImGuiTestContext* ctx,int view) {this->view=view;page=CreateRef<Panel>(w,view);surface=true;ctx->Yield(5);auto* window=ImGui::FindWindowByName("SL test surface");IM_CHECK(window!=nullptr);if(window){ctx->WindowFocus(window->ID);ctx->SetRef(window->ID);}ctx->Yield(2);}
    ImGuiID Number(const char* label,const char* component="##value") const {
        auto seed=ImGui::FindWindowByName("SL test surface")->ID;
        if((view==11 || view==12) && width>750)seed=ImHashStr("Editor and preview",0,seed);
        seed=ImHashStr(label,0,seed);
        if(std::string_view(label)!="Amphoteric (+/0/-)" && std::string_view(label)!="Rsh infinite (open)")seed=ImHashStr(label,0,seed);
        return ImHashStr(component,0,seed);
    }
    void Choose(ImGuiTestContext* ctx,const char* label,const char* value) {ctx->ItemClick(Number(label));ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());if(!GImGui->OpenPopupStack.empty() && GImGui->OpenPopupStack.back().Window)ctx->ItemClick(GImGui->OpenPopupStack.back().Window->GetID(value));ctx->Yield(3);}
    void Temperature(ImGuiTestContext* ctx,double t) {auto draft=CreateRef<ProjectDraft>(*w->Current().draft);draft->project.temperature_K=t;Exec(ctx,Cmd::EditDocument::Make(draft));}
    void Shot(ImGuiTestContext* ctx) {Show(ctx,4);Click(ctx,"Single shot");Idle(ctx);IM_CHECK(!w->Current().runs->empty());}
    Ref<const sst::plotlab::GraphSnapshot> Capture(ImGuiTestContext* ctx,const char* title) {auto& s=w->plotSession;s.exportSnapshot.reset();s.activePlot=title;s.activePlotPanel=0;s.exportRequested=true;Wait(ctx,[&]{return bool(s.exportSnapshot);},10);return s.exportSnapshot;}
    void Band(ImGuiTestContext* ctx) {Exec(ctx,Cmd::RecalculateLive::Make(ActionKind::Band));}
    void Default(ImGuiTestContext* ctx,bool light) {
        surface=false;auto windows=app.GetEditorLayer().GetWindows();IM_CHECK(bool(windows->LoadLayout(layout)));
        for(auto& panel:windows->Windows())if(panel->GetTitle()=="Project")panel->SetVisible(true);
        windows->BuildDefaultDockZones();if(light)ImGui::StyleColorsLight();else app.GetEventBusRef()->PublishNew<EditorUiEvents::AppearancePreviewRequested>(AppearanceConfig{});
        ctx->Yield(8);bool foundProject=false;for(auto& panel:windows->Windows())if(panel->GetTitle()=="Project"){foundProject=true;auto* nativeWindow=ImGui::FindWindowByName(panel->ImGuiName().c_str());IM_CHECK(nativeWindow!=nullptr);if(nativeWindow){ctx->WindowFocus(nativeWindow->ID);ctx->SetRef(nativeWindow->ID);}}IM_CHECK(foundProject);ctx->Yield(3);
    }
    void Popup(ImGuiTestContext* ctx,const char* name){ctx->Yield(4);auto* popup=ImGui::FindWindowByName(name);IM_CHECK(popup && popup->Active);if(popup)ctx->SetRef(popup->ID);}
    void Input(ImGuiTestContext* ctx,const char* label,const char* value){const auto seed=ctx->GetRef().ID;ctx->ItemInputValue(ImHashStr(label,0,seed),value);ctx->Yield(3);}
    void PickerCombo(ImGuiTestContext* ctx,const char* label,const char* value){const auto id=ImHashStr("##value",0,ImHashStr(label,0,ctx->GetRef().ID));ctx->ItemClick(id);ctx->Yield(3);IM_CHECK(!GImGui->OpenPopupStack.empty());if(!GImGui->OpenPopupStack.empty() && GImGui->OpenPopupStack.back().Window)ctx->ItemClick(GImGui->OpenPopupStack.back().Window->GetID(value));ctx->Yield(3);}
    void Screenshot(ImGuiTestContext* ctx,const char* id,bool light){ctx->CaptureReset();ImFormatString(ctx->CaptureArgs->InOutputFile,IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile),"%s-%s.png",id,light?"light":"dark");IM_CHECK(ctx->CaptureScreenshot());}
    void Draw() {if(!surface || !page)return;ImGui::SetNextWindowPos({15,45},ImGuiCond_Always);ImGui::SetNextWindowSize({width,700},ImGuiCond_Always);ImGui::Begin("SL test surface",nullptr,ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoSavedSettings);ImGui::LogToBuffer();page->RenderContent();text=GImGui->LogBuffer.c_str();ImGui::LogFinish();ImGui::End();
        if(secondary){ImGui::SetNextWindowPos({650,45},ImGuiCond_Always);ImGui::SetNextWindowSize({700,700},ImGuiCond_Always);ImGui::Begin("SL live plot",nullptr,ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoSavedSettings);secondary->RenderContent();ImGui::End();}
    }
};
bool HasSeries(const sst::plotlab::GraphSnapshot& graph,const char* label) {for(const auto& series:graph.series)if(series.label.find(label)!=std::string::npos && !series.x.empty())return true;return false;}
void Register(ImGuiTestEngine* engine,Application& app) {
    auto f=std::make_shared<Fixture>(Fixture{app});
    for(auto& entry:app.GetEditorLayer().PanelsForTesting())if(auto p=std::dynamic_pointer_cast<Panel>(entry.panel)){f->w=p->GetWorkflow();break;}
    if(!f->w)throw std::runtime_error("Normal setup has no ScapsLab workflow");
    // Real solver jobs use wall time; the hidden renderer advances a deterministic 60 Hz clock.
    auto& io=ImGuiTestEngine_GetIO(engine);io.ConfigWatchdogKillTest=1800;io.ConfigWatchdogKillApp=2100;
    auto add=[&](const char* name,std::function<void(ImGuiTestContext*,Fixture&)> body) {
        auto* test=IM_REGISTER_TEST(engine,"ScapsLab",name);test->GuiFunc=[f](ImGuiTestContext*){f->Draw();};
        test->TestFunc=[f,body](ImGuiTestContext* ctx){ctx->Yield(10);if(!f->layoutReady){f->layout=f->app.GetEditorLayer().GetWindows()->CaptureLayout();f->layoutReady=true;}f->Reset(ctx);if(!ctx->IsError())body(ctx,*f);f->surface=false;std::ofstream(std::string(ctx->Test->Name)+"-ui.txt")<<f->text;};
    };
    add("DEV-01_SaveDevice",[](auto* ctx,auto& f){for(bool light:{false,true}){
        f.Default(ctx,light);Click(ctx,"Save device to library");f.Popup(ctx,"Save device to library###device-save");f.Input(ctx,"Name","Owner CIGS draft");f.Input(ctx,"Tags (comma separated)","CIGS, owner");f.Input(ctx,"Description","Reusable owner stack");f.Screenshot(ctx,"DEV-01-save",light);Click(ctx,"Save device");f.Idle(ctx);IM_CHECK(f.w->library.errorCode.empty());const auto first=f.w->library.selected;IM_CHECK(first && first->meta.name=="Owner CIGS draft");if(!first)return;
        IM_CHECK_EQ(first->meta.tags.size(),2u);f.Default(ctx,light);Click(ctx,"Save device to library");f.Popup(ctx,"Save device to library###device-save");f.Input(ctx,"Name","Owner CIGS draft");Click(ctx,"Save device");f.Idle(ctx);IM_CHECK_EQ(f.w->library.selected->version,first->version+1);IM_CHECK(f.w->library.selected->meta.tags==first->meta.tags);f.Exec(ctx,Cmd::Undo{});IM_CHECK_EQ(f.w->library.state->libraries.at("user").catalog.Find(first->meta.id)->version,first->version);f.Exec(ctx,Cmd::Redo{});
    }});
    add("DEV-02_NewAndTagFilter",[](auto* ctx,auto& f){for(bool light:{false,true}){
        Library::Request save;save.action=Library::Action::SaveDevice;save.metadata.name="Tagged device";save.metadata.tags={"CIGS-owner"};f.Exec(ctx,Cmd::LibraryOperation::Make(save));const auto source=f.w->Current().draft;const auto count=f.w->project.devices.size();
        f.Default(ctx,light);Click(ctx,ICON_FA_PLUS " New device");f.Popup(ctx,"New device###device-picker");f.PickerCombo(ctx,"Source","Device templates");f.Input(ctx,"Search","Tagged device");f.PickerCombo(ctx,"Tag","CIGS-owner");
        ImGuiTestItemList items;ctx->GatherItems(&items,ctx->GetRef());ImGuiID entry=0;for(auto& item:items)if(std::string_view(item.DebugLabel).starts_with("Tagged device  ["))entry=item.ID;IM_CHECK_NE(entry,0u);if(entry)ctx->ItemClick(entry);ctx->Yield(3);f.Screenshot(ctx,"DEV-02-filter",light);Click(ctx,"Create device");f.Idle(ctx);IM_CHECK_EQ(f.w->project.devices.size(),count+1);IM_CHECK(ProjectNumbers(f.w->Current().draft->project)==ProjectNumbers(source->project));IM_CHECK(!f.w->Current().draft->assetUses.empty());f.Exec(ctx,Cmd::Undo{});IM_CHECK_EQ(f.w->project.devices.size(),count);f.Exec(ctx,Cmd::Redo{});
    }});
    add("DEV-03_ComposeThreeLayers",[](auto* ctx,auto& f){for(bool light:{false,true}){
        f.Default(ctx,light);const auto count=f.w->project.devices.size();Click(ctx,ICON_FA_PLUS " New device");f.Popup(ctx,"New device###device-picker");f.PickerCombo(ctx,"Source","Compose from layers");f.Input(ctx,"Search","Silicon layer template");f.PickerCombo(ctx,"Tag","layer");
        ImGuiTestItemList items;ctx->GatherItems(&items,ctx->GetRef());ImGuiID entry=0;for(auto& item:items)if(std::string_view(item.DebugLabel).starts_with("Silicon layer template  ["))entry=item.ID;IM_CHECK_NE(entry,0u);if(entry)ctx->ItemClick(entry);ctx->Yield(3);for(int i=0;i<3;++i)Click(ctx,"Add layer");f.Screenshot(ctx,"DEV-03-compose",light);Click(ctx,"Create device");f.Idle(ctx);IM_CHECK_EQ(f.w->project.devices.size(),count+1);IM_CHECK_EQ(f.w->Current().draft->layers.size(),3u);IM_CHECK_EQ(f.w->Current().draft->assetUses.size(),3u);IM_CHECK(f.w->Current().draft->layers[0].id!=f.w->Current().draft->layers[1].id);f.Exec(ctx,Cmd::Undo{});IM_CHECK_EQ(f.w->project.devices.size(),count);f.Exec(ctx,Cmd::Redo{});
    }});
    add("DEV-04_ReopenWithoutLibrary",[](auto* ctx,auto& f){for(bool light:{false,true}){
        f.Default(ctx,light);auto state=std::make_shared<Library::State>(*f.w->library.state);auto catalog=Library::Empty("offline-source","Offline source");Assets::Metadata meta;meta.id="device";meta.name="Offline device";const auto d=f.w->Current().draft;catalog.Create(meta,std::make_shared<const Library::Payload>(Library::Device{d->project,d->classification,d}));state->libraries.emplace(catalog.id,Library::Mounted{catalog,{}});f.w->library.state=state;
        Library::Request r;r.action=Library::Action::NewDevice;r.libraryId="offline-source";r.itemId="device";f.Exec(ctx,Cmd::LibraryOperation::Make(r));const auto expected=ProjectNumbers(f.w->Current().draft->project);state=std::make_shared<Library::State>(*f.w->library.state);state->libraries.erase("offline-source");f.w->library.state=state;const auto file=(std::filesystem::current_path()/(light?"offline-light.scapslab":"offline-dark.scapslab")).string();f.Exec(ctx,Cmd::SaveProject::Make(file,false));f.Exec(ctx,Cmd::LoadProject::Make(file));IM_CHECK(!f.w->library.state->libraries.contains("offline-source"));IM_CHECK(ProjectNumbers(f.w->Current().draft->project)==expected);IM_CHECK_EQ(f.w->Current().draft->assetUses.back().source.libraryId,"offline-source");f.Default(ctx,light);f.Screenshot(ctx,"DEV-04-offline",light);
    }});
    add("SL_01_DefaultLayout",[](auto* ctx,auto& f){
        auto windows=f.app.GetEditorLayer().GetWindows();windows->BuildDefaultDockZones();ctx->Yield(10);int docked=0;
        for(auto& p:windows->Windows())if(p->IsVisible())if(auto* n=ImGui::FindWindowByName(p->ImGuiName().c_str())){IM_CHECK(n->Viewport==ImGui::GetMainViewport());docked+=n->DockNode!=nullptr;}
        ctx->LogInfo("Visible docked panels: %d",docked);IM_CHECK_GE(docked,5);
    });
    add("SL_02_RunExactAndDrag",[](auto* ctx,auto& f){
        f.Show(ctx,4);Exact(ctx,f.Number("Temperature [K]"),"310");f.Idle(ctx);IM_CHECK_EQ(f.w->Current().draft->project.temperature_K,310.);
        ctx->MouseMove(f.Number("Temperature [K]"));ctx->MouseDown();ctx->MouseMoveToPos(ImGui::GetMousePos()+ImVec2(35,0));ctx->MouseUp();f.Idle(ctx);IM_CHECK_NE(f.w->Current().draft->project.temperature_K,310.);
        const auto row=ImHashStr("iv",0,ImHashStr("Run Actions",0,ImGui::FindWindowByName("SL test surface")->ID));
        for(auto [cell,value]:{std::pair{"##from","-0.1"},{"##to","0.2"},{"##step","0.1"}})Exact(ctx,ImHashStr("##value",0,ImHashStr(cell,0,row)),value);
        f.Idle(ctx);const auto range=f.w->Current().runPlan->actions[1].range;IM_CHECK(range.has_value());if(range){IM_CHECK_EQ(range->minimum,-.1);IM_CHECK_EQ(range->maximum,.2);IM_CHECK_EQ(range->step,.1);}

    });
    add("SL_03_MantissaExponent",[](auto* ctx,auto& f){
        f.Show(ctx,1);ctx->ItemUncheck(f.Number("Donors [cm^-3]","##zero"));ctx->Yield(3);const auto m=f.Number("Donors [cm^-3]","##mantissa"),e=f.Number("Donors [cm^-3]","##exponent");Exact(ctx,e,"15");Exact(ctx,m,"2");f.Idle(ctx);
        IM_CHECK(std::abs(f.w->Current().draft->project.layers[0].Nd_m3/2e21-1)<1e-10);IM_CHECK_LT(ctx->ItemInfo(m).RectFull.Max.x,ctx->ItemInfo(e).RectFull.Max.x);
    });
    add("SL_04_AutoStatus",[](auto* ctx,auto& f){
        f.Shot(ctx);const auto before=f.w->Current().Iv();f.Exec(ctx,Cmd::SetAutoRecalculate::Make(true,true));f.Show(ctx,4);Exact(ctx,f.Number("Temperature [K]"),"301");
        Wait(ctx,[&]{return f.w->Current().Iv()!=before && !f.w->Pending() && !f.w->Current().needsRecalculate;});IM_CHECK(!f.w->Current().Stale());IM_CHECK(!f.w->Current().status.empty());
    });
    add("SL_05_DefectsAddEditRemove",[](auto* ctx,auto& f){
        f.Show(ctx,11);for(const auto* shape:{"Gaussian","CB tail","VB tail"}){Click(ctx,"Add defect");f.Idle(ctx);f.Choose(ctx,"Distribution",shape);Exact(ctx,f.Number("Et offset [eV]"),"0.4");Exact(ctx,f.Number("Characteristic energy [eV]","##mantissa"),"0.04");Exact(ctx,f.Number(std::string_view(shape)=="Gaussian"?"Gaussian span [Echar]":"Tail span [Echar]"),"5");f.Idle(ctx);if(ctx->IsError())return;const auto& defect=f.w->Current().draft->project.layers[0].defects.back();IM_CHECK_EQ(defect.energy_offset_eV,.4);IM_CHECK_EQ(defect.characteristic_energy_eV,.04);}
        Click(ctx,"Add defect");ctx->ItemCheck(f.Number("Amphoteric (+/0/-)"));ctx->Yield(3);f.Idle(ctx);IM_CHECK_EQ(f.w->Current().draft->project.layers[0].defects.size(),4u);IM_CHECK(f.w->Current().draft->project.layers[0].defects.back().amphoteric);
        Click(ctx,"Remove selected defect");f.Idle(ctx);IM_CHECK_EQ(f.w->Current().draft->project.layers[0].defects.size(),3u);f.Band(ctx);const auto& points=f.w->Current().Band()->points;IM_CHECK(!points.empty());if(!points.empty())IM_CHECK(points[0].details && !points[0].details->defect_previews.empty());
    });
    add("SL_06_InterfaceEditor",[](auto* ctx,auto& f){
        f.Show(ctx,12);Click(ctx,"Add defect");f.Idle(ctx);f.Choose(ctx,"Distribution","Gaussian");
        for(const auto* label:{"Left sigma n [cm^2]","Left sigma p [cm^2]","Right sigma n [cm^2]","Right sigma p [cm^2]"}){Exact(ctx,f.Number(label,"##exponent"),"-15");Exact(ctx,f.Number(label,"##mantissa"),"2");}
        f.Choose(ctx,"Sheet density convention","SCAPS peak / eV");f.Idle(ctx);IM_CHECK_EQ(f.w->Current().draft->project.interface_defects.size(),1u);const auto& d=f.w->Current().draft->project.interface_defects[0];IM_CHECK_EQ(d.energy_distribution,"gaussian");IM_CHECK_EQ(d.density_convention,"scaps_peak");IM_CHECK(d.peak_density_m2_eV>0);for(double sigma:{d.sigma_n_left_m2,d.sigma_p_left_m2,d.sigma_n_right_m2,d.sigma_p_right_m2})IM_CHECK(std::abs(sigma/2e-19-1)<1e-10);
        f.Band(ctx);auto graph=f.Capture(ctx,"Nt(E) and occupancy");if(graph)IM_CHECK(!graph->series.empty());const auto& preview=f.w->Current().Band()->points[0].details->defect_previews;IM_CHECK(!preview.empty());if(!preview.empty())IM_CHECK_EQ(preview[0].band_edges_eV.size(),4u);
    });
    add("SL_07_StructureSelectionAndUndo",[](auto* ctx,auto& f){
        f.Show(ctx,14);const int index=0;const auto edge=ImHashStr("##thickness-interface",0,ImHashData(&index,sizeof(index),ImGui::FindWindowByName("SL test surface")->ID));
        ctx->ItemClick(edge);ctx->Yield(3);IM_CHECK_EQ(f.w->Current().selectedInterface,0);const auto thickness=f.w->Current().draft->project.layers[0].thickness_m;
        ctx->MouseMove(edge);ctx->MouseDown();const auto start=ImGui::GetMousePos();ctx->MouseMoveToPos(start+ImVec2(-12,0));ctx->Yield(3);
        const auto liveThickness=f.w->Current().draft->project.layers[0].thickness_m;IM_CHECK_LT(liveThickness,thickness);
        ctx->MouseMoveToPos(start+ImVec2(-25,0));ctx->Yield(3);IM_CHECK_LT(f.w->Current().draft->project.layers[0].thickness_m,liveThickness);
        ctx->MouseUp();ctx->Yield(5);f.Idle(ctx);IM_CHECK_LT(f.w->Current().draft->project.layers[0].thickness_m,thickness);f.Exec(ctx,Cmd::Undo::With());IM_CHECK_EQ(f.w->Current().draft->project.layers[0].thickness_m,thickness);
    });
    add("SL_08_ResistanceAndArea",[](auto* ctx,auto& f){
        f.Show(ctx,13);Exact(ctx,f.Number("Device area [cm^2]","##exponent"),"0");Exact(ctx,f.Number("Device area [cm^2]","##mantissa"),"2");f.Idle(ctx);const auto area=f.w->Current().draft->project.external.area_m2;IM_CHECK(area>0 && area<1);
        ctx->ItemCheck(f.Number("Rs area [Ohm cm^2]","##zero"));ctx->Yield(3);f.Idle(ctx);IM_CHECK_EQ(f.w->Current().draft->project.external.series_ohm_m2,0.);
        ctx->ItemCheck(f.Number("Rsh infinite (open)"));ctx->Yield(3);f.Idle(ctx);IM_CHECK(std::isinf(f.w->Current().draft->project.external.shunt_ohm_m2));
    });
    add("SL_09_IVAxesAndValidity",[](auto* ctx,auto& f){
        auto d=CreateRef<ProjectDraft>(*f.w->Current().draft);d->project.voltage.start_V=-.5;d->project.voltage.stop_V=.8;d->project.voltage.step_V=.1;f.Exec(ctx,Cmd::EditDocument::Make(d));f.Shot(ctx);f.Show(ctx,10);auto graph=f.Capture(ctx,"I-V compare");if(!graph)return;
        IM_CHECK(!graph->series.empty());IM_CHECK(graph->axes[0].label.find("V")!=std::string::npos);IM_CHECK(!graph->axes[3].label.empty());for(const auto& [id,result]:*f.w->Current().runs)if(auto iv=std::dynamic_pointer_cast<const IvResult>(result)){IM_CHECK(!iv->empty());for(const auto& p:iv->points)IM_CHECK(!p.validity_status.empty());}
    });
    add("SL_10_BandsBiasAndLegend",[](auto* ctx,auto& f){
        f.Band(ctx);f.Show(ctx,5);auto graph=f.Capture(ctx,"Bands / contacts");if(!graph)return;for(const auto* label:{"Ec","Ev","EFn","EFp"})IM_CHECK(HasSeries(*graph,label));IM_CHECK(!graph->axes[0].label.empty());IM_CHECK(!graph->axes[3].label.empty());
    });
    add("SL_11_AcAndCsv",[](auto* ctx,auto& f){
        auto plan=CreateRef<RunPlan>();for(auto& a:plan->actions)a.include=false;for(int i:{2,3}){plan->actions[i].include=true;plan->actions[i].range=SweepRange{SweepSampling::Points,i==3,i==3?1e3:-.1,i==3?1e6:.1,1,3};plan->actions[i].frequency_Hz=1e6;}f.Exec(ctx,Cmd::SingleShot::Make(plan));
        IM_CHECK(!f.w->Current().Ac("cv")->empty());IM_CHECK(!f.w->Current().Ac("cf")->empty());auto result=f.w->Current().Ac("cv");const auto paths=ExportResults({{"ac","test","pn","cv",result}},std::filesystem::current_path()/"ac.csv","csv");IM_CHECK(!paths.empty());if(!paths.empty()){IM_CHECK_GT(std::filesystem::file_size(paths[0]),100u);std::ifstream csv(paths[0]);std::string header;std::getline(csv,header);for(const char* field:{"capacitance_F","valid","status","provenance_json"})IM_CHECK(header.find(field)!=std::string::npos);}
    });
    add("SL_12_IndependentDefectIds",[](auto* ctx,auto& f){
        f.Show(ctx,11);Click(ctx,"Add defect");Click(ctx,"Add defect");f.Idle(ctx);const auto original=f.w->Current().draft->project.layers[0].defects[0].energy_offset_eV;Exact(ctx,f.Number("Et offset [eV]"),"0.33");f.Idle(ctx);IM_CHECK_EQ(f.w->Current().draft->project.layers[0].defects[0].energy_offset_eV,original);IM_CHECK_EQ(f.w->Current().draft->project.layers[0].defects[1].energy_offset_eV,.33);
    });
    add("SL_13_BatchAndRecorder",[](auto* ctx,auto& f){
        auto batch=CreateRef<BatchDraft>();batch->axes[0].values=std::vector<double>{290,300};batch->threads=2;f.Exec(ctx,Cmd::SetBatchSettings::Make(batch,CreateRef<const RecorderDraft>()));f.Show(ctx,16);Click(ctx,"Run batch");f.Idle(ctx);const auto result=f.w->Current().batchResult.typed();IM_CHECK(result!=nullptr);if(result){IM_CHECK_EQ(result->rows.size(),2u);IM_CHECK_EQ(result->batchDraft->axes[0].values->at(0),290.);}
    });
    add("SL_14_ImportDefRoundTrip",[](auto* ctx,auto& f){
        const auto path=std::filesystem::path(SCAPSLAB_EXAMPLES).parent_path()/"tests/stage05-gaussian.def";f.Exec(ctx,Cmd::ImportDef::With({{"path",path.string()}}));IM_CHECK(!f.w->Current().draft->project.layers.empty());const auto exported=std::filesystem::current_path()/"exported.def";const auto expected=f.w->Current().draft;f.Exec(ctx,Cmd::ExportDef::With({{"path",exported.string()}}));IM_CHECK(std::filesystem::is_regular_file(exported));f.Exec(ctx,Cmd::ImportDef::With({{"path",exported.string()}}));IM_CHECK_EQ(f.w->Current().draft->project.layers.size(),expected->project.layers.size());IM_CHECK_EQ(f.w->Current().draft->project.layers[0].defects.size(),expected->project.layers[0].defects.size());
        const auto saved=std::filesystem::current_path()/"imported.scapslab";f.Exec(ctx,Cmd::SaveProject::Make(saved.string(),false));const auto layers=f.w->Current().draft->project.layers.size();f.Exec(ctx,Cmd::LoadProject::Make(saved.string()));IM_CHECK_EQ(f.w->Current().draft->project.layers.size(),layers);
    });
    add("SL_15_IlluminationAndQe",[](auto* ctx,auto& f){
        f.Exec(ctx,Cmd::LoadDocument::With({{"path",(ExamplesDirectory()/"08-pn-illumination.yaml").string()}}));auto plan=CreateRef<RunPlan>();for(auto& a:plan->actions)a.include=false;auto& qe=plan->actions[4];qe.include=true;qe.range=SweepRange{SweepSampling::Points,false,500,700,1,3};f.Exec(ctx,Cmd::SingleShot::Make(plan));const auto result=f.w->Current().Ac("qe");IM_CHECK_EQ(result->points.size(),3u);for(const auto& p:result->points){IM_CHECK(std::isfinite(p.EQE));IM_CHECK(p.valid);}f.Show(ctx,19);IM_CHECK_NE(Item(ctx,"##value"),0u);
    });
    add("SL_16_GenerationRecombination",[](auto* ctx,auto& f){
        f.Band(ctx);f.Show(ctx,22);const auto& points=f.w->Current().Band()->points;IM_CHECK(!points.empty());if(!points.empty()){IM_CHECK(points[0].details!=nullptr);if(points[0].details)IM_CHECK(!points[0].details->generation_recombination.x_m.empty());}
    });
    add("SL_17_SaveReopenResults",[](auto* ctx,auto& f){
        f.Shot(ctx);const auto count=f.w->Current().runs->size();const auto saved=std::filesystem::current_path()/"roundtrip.scapslab";f.Exec(ctx,Cmd::SaveProject::Make(saved.string(),true));IM_CHECK(std::filesystem::is_regular_file(saved));f.Exec(ctx,Cmd::NewProject::With());IM_CHECK(f.w->Current().runs->empty());f.Exec(ctx,Cmd::LoadProject::Make(saved.string()));IM_CHECK_EQ(f.w->Current().runs->size(),count);IM_CHECK(!f.w->Current().runs->empty());
    });
    add("SL_18_PnLayersSurviveEdits",[](auto* ctx,auto& f){
        IM_CHECK_EQ(f.w->Current().draft->project.layers.size(),2u);const auto ids=f.w->Current().draft->layers;f.Show(ctx,1);Exact(ctx,f.Number("Band gap [eV]"),"1.13");f.Idle(ctx);IM_CHECK_EQ(f.w->Current().draft->layers.size(),ids.size());for(std::size_t i=0;i<ids.size();++i)IM_CHECK_EQ(f.w->Current().draft->layers[i].id,ids[i].id);f.Exec(ctx,Cmd::Undo::With());f.Exec(ctx,Cmd::Redo::With());IM_CHECK_EQ(f.w->Current().draft->project.layers.size(),2u);
    });
    add("SL_19_Example07AndCompare",[](auto* ctx,auto& f){
        f.Exec(ctx,Cmd::LoadProject::Make((ExamplesDirectory()/"07-pn-compare-with-results.scapslab").string()));IM_CHECK_GE(f.w->project.devices.size(),2u);f.Show(ctx,26);ctx->Yield(10);int withResults=0;for(const auto& d:f.w->project.devices)withResults+=!d->Iv()->empty();IM_CHECK_GE(withResults,2);f.w->resetLayout=true;ctx->Yield(8);IM_CHECK_GE(f.w->project.devices.size(),2u);
    });
    add("SL_20_ZeroRestoresValue",[](auto* ctx,auto& f){
        f.Show(ctx,1);const auto zero=f.Number("Donors [cm^-3]","##zero");ctx->ItemCheck(zero);ctx->Yield(3);f.Idle(ctx);IM_CHECK_EQ(f.w->Current().draft->project.layers[0].Nd_m3,0.);ctx->ItemUncheck(zero);ctx->Yield(3);f.Idle(ctx);IM_CHECK_GT(f.w->Current().draft->project.layers[0].Nd_m3,0.);
    });
    add("SL_21_CompactLeftLabels",[](auto* ctx,auto& f){
        f.Show(ctx,1);const auto m=f.Number("Nc [cm^-3]","##mantissa"),e=f.Number("Nc [cm^-3]","##exponent");const auto a=ctx->ItemInfo(m),b=ctx->ItemInfo(e);
        IM_CHECK_EQ(a.RectFull.Min.y,b.RectFull.Min.y);IM_CHECK_LT(a.RectFull.Max.x,b.RectFull.Min.x);IM_CHECK_GT(a.RectFull.GetWidth(),100.f);IM_CHECK_GT(a.RectFull.Min.x,ImGui::FindWindowByName("SL test surface")->Pos.x+100);
        Exact(ctx,m,"2");f.Idle(ctx);IM_CHECK_GT(f.w->Current().draft->project.layers[0].material.Nc_ref_m3,0.);
    });
    add("SL_22_GlobalOnEditActions",[](auto* ctx,auto& f){
        auto plan=CreateRef<RunPlan>();for(int i:{1,2,3,4}){auto& a=plan->actions[i];a.onEdit=true;if(i>1)a.range=SweepRange{SweepSampling::Points,i==3,i==3?1e3:i==4?500:-.1,i==3?1e4:i==4?700:.1,1,3};}
        f.Exec(ctx,Cmd::SetRunPlan::Make(plan));f.Temperature(ctx,301);Wait(ctx,[&]{return !f.w->Pending() && !f.w->Current().needsRecalculate && !f.w->Current().Ac("qe")->empty();});
        for(const auto* k:{"cv","cf","qe"})IM_CHECK(!f.w->Current().Ac(k)->empty());IM_CHECK(!f.w->Current().Iv()->empty());
    });
    add("SL_23_DefectTriggersRecalculation",[](auto* ctx,auto& f){
        f.Exec(ctx,Cmd::SetAutoRecalculate::Make(true,true));f.Show(ctx,11);Click(ctx,"Add defect");f.Idle(ctx);Wait(ctx,[&]{return !f.w->Current().needsRecalculate && !f.w->Pending() && !f.w->Current().Iv()->empty();});
        const auto before=f.w->Current().Iv();Exact(ctx,f.Number("Et offset [eV]"),"0.32");Wait(ctx,[&]{return f.w->Current().Iv()!=before && !f.w->Pending() && !f.w->Current().needsRecalculate;});IM_CHECK(!f.w->Current().Stale());
    });
    add("SL_24_SolverKeepsFramesResponsive",[](auto* ctx,auto& f){
        f.Show(ctx,4);const auto started=std::chrono::steady_clock::now();Click(ctx,"Single shot");int frames=0;double worst=std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
        while(f.w->Pending() && !ctx->IsError()){const auto tick=std::chrono::steady_clock::now();ctx->Yield();worst=std::max(worst,std::chrono::duration<double>(std::chrono::steady_clock::now()-tick).count());++frames;if(std::chrono::steady_clock::now()-started>std::chrono::seconds(120)){IM_CHECK(false);break;}}
        ctx->LogInfo("Solver: frames=%d worst_yield_s=%.6f total_s=%.6f",frames,worst,std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count());IM_CHECK_LT(worst,1.);IM_CHECK(!f.w->Current().runs->empty());
    });
    add("SL_25_DopingChangesStructureColour",[](auto* ctx,auto& f){
        f.Show(ctx,14);auto count=[](ImU32 colour){int n=0;for(auto& v:ImGui::FindWindowByName("SL test surface")->DrawList->VtxBuffer)n+=v.col==colour;return n;};
        IM_CHECK_GT(count(IM_COL32(130,48,52,255)),0);IM_CHECK_GT(count(IM_COL32(40,75,130,255)),0);
        auto d=CreateRef<ProjectDraft>(*f.w->Current().draft);for(auto& l:d->project.layers){l.Nd_m3=1e21;l.Na_m3=0;}f.Exec(ctx,Cmd::EditDocument::Make(d));ctx->Yield(3);IM_CHECK_EQ(count(IM_COL32(130,48,52,255)),0);IM_CHECK_GT(count(IM_COL32(40,75,130,255)),0);
    });
    add("SL_26_StructureDefectTarget",[](auto* ctx,auto& f){
        f.Show(ctx,12);Click(ctx,"Add defect");f.Idle(ctx);IM_CHECK_EQ(f.w->Current().draft->project.interface_defects.size(),1u);f.Show(ctx,14);
        const int index=0;const auto edge=ImHashStr("##thickness-interface",0,ImHashData(&index,sizeof(index),ImGui::FindWindowByName("SL test surface")->ID));const auto rect=ctx->ItemInfo(edge).RectFull;
        ctx->MouseMoveToPos({rect.Min.x-6,rect.Min.y+12});ctx->MouseClick();ctx->Yield(4);IM_CHECK_EQ(f.w->Current().selectedInterface,0);bool editorVisible=false;for(auto& panel:f.app.GetEditorLayer().GetWindows()->Windows())if(panel->GetTitle()=="Interfaces")editorVisible=panel->IsVisible();IM_CHECK(editorVisible);
    });
    add("SL_27_ResultSelectionKeepsDefectEditor",[](auto* ctx,auto& f){
        f.Band(ctx);auto ws=f.app.GetEditorLayer().GetWindows();Ref<EditorWindow> defects,layers;for(auto& p:ws->Windows()){if(p->GetTitle()=="Defects")defects=p;if(p->GetTitle()=="Layers")layers=p;}
        IM_CHECK(defects && layers);if(!defects || !layers)return;defects->SetVisible(true);layers->SetVisible(true);IM_CHECK(bool(ws->Apply({WindowAction::Activate,defects->GetId()})));ctx->Yield(5);
        auto* editor=ImGui::FindWindowByName(defects->ImGuiName().c_str());IM_CHECK(editor && editor->DockNode && editor->DockNode->TabBar);if(!editor || !editor->DockNode || !editor->DockNode->TabBar)return;
        const auto tab=editor->TabId;IM_CHECK_EQ(editor->DockNode->TabBar->SelectedTabId,tab);f.Show(ctx,5);ImGuiTestItemList items;ctx->GatherItems(&items,ctx->GetRef());ImGuiID layer=0;float right=-INFINITY;for(auto& item:items)if(std::string_view(item.DebugLabel)=="##select-layer" && item.RectFull.Min.x>right){right=item.RectFull.Min.x;layer=item.ID;}IM_CHECK_NE(layer,0u);ctx->ItemClick(layer);ctx->Yield(5);IM_CHECK_EQ(f.w->Current().selectedLayer,1);IM_CHECK_EQ(editor->DockNode->TabBar->SelectedTabId,tab);
    });
    add("SL_28_AutoFitHasMargin",[](auto* ctx,auto& f){
        f.Shot(ctx);f.Show(ctx,10);auto g=f.Capture(ctx,"I-V compare");if(!g || g->series.empty())return;double lo=INFINITY,hi=-INFINITY;for(auto& s:g->series)for(double x:s.x)if(std::isfinite(x)){lo=std::min(lo,x);hi=std::max(hi,x);}IM_CHECK_LT(g->axes[0].min,lo);IM_CHECK_GT(g->axes[0].max,hi);
    });
    add("SL_29_BandColours",[](auto* ctx,auto& f){
        f.Band(ctx);f.Show(ctx,5);auto g=f.Capture(ctx,"Bands / contacts");if(!g)return;bool ec=false,ev=false;for(auto& s:g->series){if(s.label=="Ec_eV"){ec=true;IM_CHECK_GT(s.style.color[2],s.style.color[0]);}if(s.label=="Ev_eV"){ev=true;IM_CHECK_GT(s.style.color[0],s.style.color[2]);}}IM_CHECK(ec && ev);
    });
    add("SL_30_BandGapFilled",[](auto* ctx,auto& f){
        f.Band(ctx);f.Show(ctx,5);auto g=f.Capture(ctx,"Bands / contacts");if(!g)return;int n=0;for(auto* window:GImGui->Windows)if(window->Active && window->RootWindow->ID==ImHashStr("SL test surface"))for(auto& v:window->DrawList->VtxBuffer)n+=v.col==IM_COL32(255,90,90,28) || v.col==IM_COL32(90,150,255,28);IM_CHECK_GT(n,0);IM_CHECK(HasSeries(*g,"Ec_eV") && HasSeries(*g,"Ev_eV"));
    });
    add("SL_31_MaximizeRestorePin",[](auto* ctx,auto& f){
        auto ws=f.app.GetEditorLayer().GetWindows();Ref<EditorWindow> p;for(auto& w:ws->Windows())if(w->GetTitle()=="Layers")p=w;IM_CHECK(p!=nullptr);if(!p)return;p->SetVisible(true);
        for(auto action:{WindowAction::Maximize,WindowAction::Restore,WindowAction::Pin,WindowAction::Pin}){IM_CHECK(bool(ws->Apply({action,p->GetId()})));ctx->Yield(3);if(action==WindowAction::Maximize)IM_CHECK(p->GetState().mode==WindowMode::Maximized);if(action==WindowAction::Restore)IM_CHECK(p->GetState().mode==WindowMode::Normal);}
        IM_CHECK(!p->GetState().pinned);IM_CHECK(p->IsVisible());
    });
    add("SL_32_LayoutFilePersists",[](auto* ctx,auto& f){
        auto ws=f.app.GetEditorLayer().GetWindows();auto p=ws->Windows().front();p->SetVisible(true);IM_CHECK(bool(ws->Apply({WindowAction::Maximize,p->GetId()})));ctx->Yield(3);
        const auto path=std::filesystem::current_path()/"layout.json";IM_CHECK(bool(ws->SaveProjectSession(path,ws->CaptureProjectSession())));IM_CHECK_GT(std::filesystem::file_size(path.string()+".windows.json"),100u);IM_CHECK(bool(ws->Apply({WindowAction::Restore,p->GetId()})));IM_CHECK(bool(ws->LoadProjectSession(path)));ctx->Yield(4);IM_CHECK(p->GetState().mode==WindowMode::Maximized);
    });
    add("SL_33_CloseChildPlotIndependently",[](auto* ctx,auto& f){
        auto ws=f.app.GetEditorLayer().GetWindows();Ref<EditorWindow> plot,project;for(auto& p:ws->Windows()){if(p->GetTitle()=="Band diagram & profiles")plot=p;if(p->GetTitle()=="Project")project=p;}IM_CHECK(plot && project);if(!plot || !project)return;plot->SetVisible(true);project->SetVisible(true);IM_CHECK(bool(ws->Apply({WindowAction::Close,plot->GetId()})));ctx->Yield(4);IM_CHECK(!plot->IsVisible());IM_CHECK(project->IsVisible());
    });
    add("SL_34_ImportOnlyOnRequest",[](auto* ctx,auto& f){
        const auto requests=GuiTests::FileDialogRequests();ctx->Yield(10);IM_CHECK_EQ(GuiTests::FileDialogRequests(),requests);
        GuiTests::SetFileDialogAnswers({Path{(std::filesystem::path(SCAPSLAB_EXAMPLES).parent_path()/"tests/stage05-gaussian.def").string()}});f.w->fileAction="import_def";ctx->Yield(5);f.Idle(ctx);IM_CHECK_EQ(GuiTests::FileDialogRequests(),requests+1);IM_CHECK(!f.w->Current().draft->project.layers.empty());
    });
    add("SL_35_ProjectOpenRequest",[](auto* ctx,auto& f){
        const auto path=(ExamplesDirectory()/"07-pn-compare-with-results.scapslab").string();ctx->LogInfo("Startup --open: path=%s devices=%zu",f.startupPath.c_str(),f.startupDevices);IM_CHECK(std::filesystem::path(f.startupPath).lexically_normal()==(std::filesystem::path(SCAPSLAB_EXAMPLES)/"07-pn-compare-with-results.scapslab").lexically_normal());IM_CHECK_GE(f.startupDevices,2u);f.app.GetEventBusRef()->PublishNew<ProjectOpenRequested>(path);ctx->Yield(3);f.Idle(ctx);IM_CHECK_EQ(f.w->path,path);IM_CHECK_GE(f.w->project.devices.size(),2u);
    });
    add("SL_36_PlotToolbarAction",[](auto* ctx,auto& f){
        f.Exec(ctx,Cmd::RecalculateLive::Make(ActionKind::Iv));f.Show(ctx,10);const bool before=f.w->plotSession.settings.ivAbsoluteLog;const auto log=Item(ctx,ICON_FA_CHART_LINE);IM_CHECK_NE(log,0u);if(log){ctx->ItemClick(log);ctx->Yield(4);IM_CHECK_NE(f.w->plotSession.settings.ivAbsoluteLog,before);auto g=f.Capture(ctx,"I-V compare");if(g)IM_CHECK_EQ(g->axes[3].log,!before);}
    });
    add("SL_37_NoComputationModal",[](auto* ctx,auto& f){
        f.Show(ctx,4);Click(ctx,"Single shot");int frames=0;do{ctx->Yield();++frames;IM_CHECK(ImGui::GetTopMostPopupModal()==nullptr);}while(f.w->Pending() && !ctx->IsError() && frames<60000);f.Idle(ctx);IM_CHECK(!f.w->Current().runs->empty());
    });
    add("SL_38_LegendMatchesSeries",[](auto* ctx,auto& f){
        f.Shot(ctx);f.Show(ctx,10);auto g=f.Capture(ctx,"I-V compare");if(!g)return;auto* plot=GImPlot->Plots.GetByKey(ImGuiID(g->graph));IM_CHECK(plot!=nullptr);if(!plot)return;
        IM_CHECK_GT(plot->Items.GetLegendCount(),0);for(int i=0;i<plot->Items.GetLegendCount();++i){auto* item=plot->Items.GetLegendItem(i);if(!item->Show)continue;const std::string label=plot->Items.GetLegendLabel(i);const auto colour=ImGui::ColorConvertU32ToFloat4(item->Color);bool found=false;for(auto& series:g->series)if(series.label==label.substr(0,label.find("##"))){found=true;IM_CHECK(std::abs(series.style.color[0]-colour.x)<.001 && std::abs(series.style.color[2]-colour.z)<.001);}IM_CHECK(found);}
    });
    add("SL_39_EngineeringNumbers",[](auto* ctx,auto& f){
        f.Show(ctx,4);const auto id=f.Number("Temperature [K]");Exact(ctx,id,"300.125");f.Idle(ctx);IM_CHECK_EQ(f.w->Current().draft->project.temperature_K,300.125);const auto item=ctx->ItemInfo(id);IM_CHECK_GT(item.RectFull.GetWidth(),100.f);ctx->LogInfo("Formatted temperature text: %s",f.text.c_str());IM_CHECK(f.text.find("300.1")!=std::string::npos);IM_CHECK(f.text.find("300.125")==std::string::npos);IM_CHECK(f.text.find("[K]")!=std::string::npos);
    });
    add("SL_40_SingleShotBlueUndimmed",[](auto* ctx,auto& f){
        f.Shot(ctx);f.Show(ctx,10);auto g=f.Capture(ctx,"I-V compare");if(!g)return;bool blue=false;for(auto& s:g->series)if(s.x.size()>1 && s.style.color[2]>s.style.color[0] && s.style.color[3]==1)blue=true;IM_CHECK(blue);const auto saved=g;
        f.Temperature(ctx,301);ctx->Yield(8);auto edited=f.Capture(ctx,"I-V compare");if(!edited)return;bool retained=false;for(auto& a:saved->series)for(auto& b:edited->series)if(a.x.size()>1 && a.style.color[2]>a.style.color[0] && a.style.color[3]==1 && (b.label==a.label || b.label==a.label+" (previous)") && a.x==b.x && a.y==b.y && a.style.color==b.style.color)retained=true;IM_CHECK(retained);
    });
    add("SL_41_LiveOrangeMorph",[](auto* ctx,auto& f){
        f.Exec(ctx,Cmd::RecalculateLive::Make(ActionKind::Iv));f.width=620;f.Show(ctx,4);f.secondary=CreateRef<Panel>(f.w,10);ctx->Yield(5);f.Capture(ctx,"I-V compare");
        auto plan=CreateRef<RunPlan>(*f.w->Current().runPlan);plan->actions[1].onEdit=true;f.Exec(ctx,Cmd::SetRunPlan::Make(plan));
        const auto initial=f.w->Current().draft->project.temperature_K;ctx->MouseMove(f.Number("Temperature [K]"));ctx->MouseDown();bool interpolated=false;
        for(int frame=0;frame<24 && !ctx->IsError();++frame){ctx->MouseMoveToPos(ImGui::GetMousePos()+ImVec2(1,0));ctx->Yield(2);for(auto& [key,c]:f.w->plotSession.curves)interpolated|=c.elapsed>0 && c.elapsed<.1 && c.from!=c.target && c.y!=c.target;}
        ctx->MouseUp();Wait(ctx,[&]{return !f.w->Current().needsRecalculate && !f.w->Pending();});IM_CHECK_NE(f.w->Current().draft->project.temperature_K,initial);
        auto g=f.Capture(ctx,"I-V compare");if(!g)return;bool orange=false;for(auto& series:g->series)if(std::abs(series.style.color[0]-.9f)<.01 && std::abs(series.style.color[1]-.42f)<.01 && series.style.color[3]==1)orange=true;IM_CHECK(orange);IM_CHECK(interpolated);
    });
    add("SL_42_AxesExpandOnlyWhileEditing",[](auto* ctx,auto& f){
        f.Exec(ctx,Cmd::RecalculateLive::Make(ActionKind::Iv));f.width=620;f.Show(ctx,4);f.secondary=CreateRef<Panel>(f.w,10);ctx->Yield(5);f.Capture(ctx,"I-V compare");
        auto plan=CreateRef<RunPlan>(*f.w->Current().runPlan);plan->actions[1].onEdit=true;f.Exec(ctx,Cmd::SetRunPlan::Make(plan));
        auto prior=f.w->plotSession.runtime.at("I-V compare").axes[3].current;ctx->MouseMove(f.Number("Temperature [K]"));ctx->MouseDown();bool expanded=false,smoothed=false;
        for(int frame=0;frame<120 && !ctx->IsError();++frame){if(frame<24)ctx->MouseMoveToPos(ImGui::GetMousePos()-ImVec2(3,0));ctx->Yield(2);std::this_thread::sleep_for(std::chrono::milliseconds(2));const auto& a=f.w->plotSession.runtime.at("I-V compare").axes[3];IM_CHECK_LE(a.current.min,prior.min+1e-12);IM_CHECK_GE(a.current.max,prior.max-1e-12);expanded|=a.current!=prior;smoothed|=a.current!=a.target;prior=a.current;}
        ctx->MouseUp();Wait(ctx,[&]{return !f.w->Current().needsRecalculate && !f.w->Pending();});ctx->LogInfo("Axes: expanded=%d smoothed=%d T_K=%.6g",expanded,smoothed,f.w->Current().draft->project.temperature_K);IM_CHECK(expanded);IM_CHECK(smoothed);
    });
}
}
int main(int argc,char** argv) {
    _putenv_s("SCAPSLAB_NO_IDLE_THROTTLE","1");std::vector<std::string> arguments(argv,argv+argc);
    if(std::find(arguments.begin(),arguments.end(),"--open")==arguments.end()){arguments.push_back("--open");arguments.push_back((std::filesystem::path(SCAPSLAB_EXAMPLES)/"07-pn-compare-with-results.scapslab").string());}
    std::vector<char*> pointers;for(auto& argument:arguments)pointers.push_back(argument.data());
    return GuiTests::Run(int(pointers.size()),pointers.data(),SetupApplication,Register);
}
