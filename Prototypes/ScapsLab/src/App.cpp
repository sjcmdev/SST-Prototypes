#include "Core/dspch.hpp"
#include <glad/gl.h>
#include "Core/App/Application.hpp"
#include "Core/Platform/NativeFileDialog.hpp"
#include "Core/IO/TextFileIO.hpp"
#include <GLFW/glfw3.h>
#include "Core/Presentation/EditorLayer.hpp"
#include "Panel.hpp"
#include "ToolWindows.hpp"
#include "sst/plotlab/host/PlotTransferUi.hpp"
#include "sst/plotlab/host/EditablePlotWindow.hpp"
#include "Core/Platform/ProcessRunner.hpp"
#include "PlotUi.hpp"
#include "Io.hpp"
#include "Core/IO/IOLayer.hpp"
#include <imgui.h>
#include <implot.h>
#include <imgui_internal.h>
#include <cstdlib>
#include <cstdio>
#include <chrono>
#include <iostream>
#include <thread>
namespace {std::string startupFile;}
namespace SST {
namespace {
class DefaultLayout final : public Layer {
    std::vector<Ref<ScapsLab::Panel>> panels;
    bool done=false, focus=false, force;
    Ref<WindowWorkspace> workspace;
    std::string layoutKey=ScapsLab::ExperimentalPanels()?"dockz1-full":"dockz1-basic";
public:
    DefaultLayout(std::vector<Ref<ScapsLab::Panel>> panels,bool force,Ref<WindowWorkspace> workspace):Layer("ScapsLab layout"),panels(std::move(panels)),force(force),workspace(std::move(workspace)) {}
    void OnImGuiRender() override {
        // The deferred Core settings payload must load before the default layout is built.
        if(ImGui::GetFrameCount()<4) return;
        if(done) {
            if(auto *fw=panels[0]->GetWorkflow();fw->focusPanel>=0) {ImGui::SetWindowFocus(panels[fw->focusPanel]->ImGuiName().c_str());fw->focusPanel=-1;}
            auto *w=panels[0]->GetWorkflow();
            if(w->focusLayers) {ImGui::SetWindowFocus(panels[w->Current().selectedInterface>=0?12:1]->ImGuiName().c_str());w->focusLayers=false;}
            if(w->revealView>=0 && w->revealView<int(panels.size())) {
                auto& p=panels[w->revealView];auto state=p->GetState();state.visible=true;if(state.mode==WindowMode::Minimized)state.mode=WindowMode::Normal;p->ApplyState(state);
                if(auto* native=ImGui::FindWindowByName(p->ImGuiName().c_str());native && native->DockNode && native->DockNode->TabBar)native->DockNode->TabBar->NextSelectedTabId=native->TabId;
                w->revealView=-1;
            }
            if(w->focusView>=0 && w->focusView<int(panels.size()) && !ScapsLab::PanelShown(w->focusView)) w->focusView=-1;
            if(w->focusView>=0 && w->focusView<int(panels.size()) && !w->dragging && !w->interacting && !ImGui::IsAnyItemActive() && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                if(w->focusView==18)w->RestoreResultFocus();
                auto &p=panels[w->focusView];p->RequestActivation();w->focusView=-1;
            }
            if(w->resetLayout) {w->plotSession.ResetRanges();w->plotSession.settings.layout.clear();w->plotSession.settings.panels.clear();w->projectDirty=true;w->RefreshDirty();w->resetLayout=false;(void)w->commands->Execute(CommandID{"app.layout.reset"});force=true;done=false;}
            else if(focus) {panels[4]->RequestActivation();ImGui::SetWindowFocus(panels[5]->ImGuiName().c_str());focus=false;}return;} done=true;
        // SettingsIniData is only filled by a save, so it is empty right after the loaded layout; serialize the live settings instead.
        const std::string ini=ImGui::SaveIniSettingsToMemory();
        // Live windows always get a section, so require a saved dock assignment for a known panel.
        const auto section=ini.find("[Window][sst-window-"+std::to_string(panels[0]->GetId())+"]");
        if(!force && !panels[0]->GetWorkflow()->plotSession.settings.layout.empty() && ScapsLab::ValidDockLayout(panels[0]->GetWorkflow()->plotSession.settings.layout)) return;
        if(auto *w=panels[0]->GetWorkflow();!layoutKey.empty() && !w->settingsPath.empty()) {
            // Rebuild once when the panel set (or the default layout) changed since the saved layout was made.
            if(w->settings.value("layout_key",std::string{})!=layoutKey) {force=true;w->settings["layout_key"]=layoutKey;w->SaveSettings();}
        }
        if(!force && ScapsLab::ValidDockLayout(ini) && section!=std::string::npos && ini.substr(section,ini.find("\n[",section+1)-section).find("DockId=")!=std::string::npos) return;
        workspace->BuildDefaultDockZones(); focus=true;
    }
};
class ScapsCloseGuard final : public Layer {
    Application &app;ScapsLab::Workflow &w;
    bool requested=false,saving=false,closing=false,creating=false;
    std::vector<Ref<ScapsLab::Panel>> panels;
    std::unique_ptr<PlotTransferUi> plotTransfers;
    int transferScope=0;
    bool captureHidden=false,captureDone=false;
    std::vector<std::string> transferRequested;
    std::set<WindowId> transferPanels;
    std::vector<std::filesystem::path> droppedPlots;
    inline static ScapsCloseGuard* dropOwner=nullptr;
    GLFWdropfun previousDrop=nullptr;
    ScapsLab::PlotSettings loadedSettings,observedSettings,persistedSettings;
    unsigned appliedEpoch=~0u;
    std::chrono::steady_clock::time_point changedAt=std::chrono::steady_clock::now(),capturedAt{};
    void CaptureSession() {
        auto &s=w.plotSession.settings;
        for(const auto &panel:panels)if(panel->GetId())s.panels[panel->GetTitle()]=panel->IsVisible();
        ScapsLab::CaptureDockLayout(s,closing);
        capturedAt=std::chrono::steady_clock::now();
    }
    void PersistSession(bool force=false) {
        const auto now=std::chrono::steady_clock::now();
        for(const auto &panel:panels)if(panel->GetId())w.plotSession.settings.panels[panel->GetTitle()]=panel->IsVisible();
        // Exit flushes the last good frame; it must never sample a dismantled dock tree.
        if(!force && now-capturedAt>std::chrono::seconds(1))CaptureSession();
        const auto &s=w.plotSession.settings;
        if(s!=observedSettings){observedSettings=s;changedAt=now;}
        if(s!=persistedSettings && (force || now-changedAt>std::chrono::milliseconds(750))){w.settings["session"]=s.Write();w.SaveSettings();persistedSettings=s;}
    }
    void ApplySession() {
        auto &s=w.plotSession.settings;
        s.Read(w.project.ui);w.plotSession.runtime.clear();w.plotSession.epoch=w.epoch;appliedEpoch=w.epoch;loadedSettings=s;
        ScapsLab::ApplyDockLayout(s,*app.GetEditorLayer().GetWindows());
        for(auto &panel:panels)if(const auto it=s.panels.find(panel->GetTitle());it!=s.panels.end())panel->SetVisible(it->second);
        observedSettings=s;changedAt=std::chrono::steady_clock::now();
    }
    std::string opening;
    std::string settingsPlot;
    bool exporting=false, exportAll=false;
    int exportFormat=0, selectedRun=0;
    char exportPath[2048]="scapslab-results.csv";
    bool Save(bool saveAs=false) {
        try {
            auto target=w.path;
            if(saveAs || target.empty()) {const auto file=SaveFileDialog({"ScapsLab project","scapslab"},"Untitled.scapslab");if(!file)return false;target=file->Utf8();}
            if(std::filesystem::path(target).extension()!=".scapslab") target+=".scapslab";
            CaptureSession();w.plotSession.settings.WriteChanges(w.project.ui,loadedSettings);PersistSession(true);
            app.GetEventBusRef()->PublishNew<ScapsLab::ProjectSaveRequested>(target,w.includeResults);return w.ioResult.value("ok",false);
        } catch(const std::exception &e) {w.status=e.what();return false;}
    }
    void Proceed() {
        if(!w.recoveryPath.empty() && opening!=w.recoveryPath) w.DropRecovery(w.path);
        if(closing) {PersistSession(true);w.dirty=false;glfwSetWindowShouldClose(glfwGetCurrentContext(),GLFW_TRUE);}
        else if(creating) {ScapsLab::Json request={{"operation","project_new"}};if(!w.newTemplate.empty())request["template"]=std::exchange(w.newTemplate,std::string{});(void)w.Dispatch(request);creating=false;}
        else if(!opening.empty()) {app.GetEventBusRef()->PublishNew<ScapsLab::ProjectOpenRequested>(opening);opening.clear();}
    }
public:
    ScapsCloseGuard(Application &app,ScapsLab::Workflow &w,std::vector<Ref<ScapsLab::Panel>> panels):Layer("ScapsLab file actions"),app(app),w(w),panels(std::move(panels)) {
        PlotRaster::Start();
        PlotTransferUi::Host host;
        host.active=[this]{return this->w.plotSession.activePlot;};
        host.names=[this](int scope){transferScope=scope;std::vector<std::string> names;auto& s=this->w.plotSession;
            if(scope==0){if(!s.activePlot.empty())names.push_back(s.activePlot);}
            else if(scope==1){for(const auto& [device,runs]:this->w.selectedPlotRuns)for(const auto& run:runs)names.push_back(device+"/"+run);if(names.empty())names.push_back(this->w.Current().id+"/"+this->w.Current().selectedRun);}
            else for(const auto& [name,r]:s.runtime)if(r.hasData){const auto owner=s.plotOwners.find(name);if(owner==s.plotOwners.end())continue;for(const auto& panel:this->panels)if(panel->GetId()==owner->second.panel && (scope==3 || panel->IsVisible()) && (panel->Capabilities().kind==PanelKind::Document || owner->second.frame>=ImGui::GetFrameCount()-1)){names.push_back(name);break;}}return names;};
        host.capture=[this](const std::vector<std::string>& names){transferRequested=names;auto& s=this->w.plotSession;s.transferSnapshots.clear();s.transferTargets={names.begin(),names.end()};s.transferCapturing=true;
            s.transferPanel=transferScope==0?s.activePlotPanel:0;transferPanels.clear();
            if(transferScope==2 || transferScope==3)for(const auto& name:names){const auto owner=s.plotOwners.find(name);if(owner==s.plotOwners.end() || !owner->second.panel)throw std::runtime_error("Plot owner is unavailable");transferPanels.insert(owner->second.panel);}
            for(const auto& name:names)DS_LOG_INFO("Plot transfer capture requested: {} (scope {})",name,transferScope);
            if(transferScope==0 && s.externalSnapshot){auto snapshot=s.externalSnapshot();if(!snapshot)throw std::runtime_error("Imported plot has been closed");s.transferSnapshots[s.activePlot]=std::move(snapshot);s.transferTargets.clear();}
            captureHidden=transferScope!=0;captureDone=false;};
        host.take=[this]{auto& s=this->w.plotSession;std::vector<NamedPlot> out;if(!s.transferCapturing || (!captureDone && !s.transferTargets.empty()))return out;
            for(auto& [name,snapshot]:s.transferSnapshots)out.push_back({name,std::move(snapshot)});s.transferSnapshots.clear();s.transferCapturing=false;s.transferPanel=0;
            if(transferScope==2 && out.size()!=transferRequested.size())throw std::runtime_error("Some selected plots have no current data; activate them and try again");
            if(out.empty())throw std::runtime_error("No rendered plot data in the selected scope");return out;};
        host.open=[this](auto snapshot){auto window=CreateRef<EditablePlotWindow>(std::move(snapshot));this->app.GetEditorLayer().RegisterWindow(window);
            window->onActivated=[this,weak=WeakRef<EditablePlotWindow>(window)]{if(auto p=weak.lock()){auto& s=this->w.plotSession;s.activePlot=p->GetTitle();s.activePlotWindow=ImGui::GetCurrentWindow()->ID;s.externalSnapshot=[weak]{auto p=weak.lock();return p?p->Capture():std::shared_ptr<const sst::plotlab::GraphSnapshot>{};};}};
            window->RequestActivation();};
        host.persist=[this]{this->w.SaveSettings();};
        host.cancel=[this]{auto& s=this->w.plotSession;s.transferTargets.clear();s.transferSnapshots.clear();s.transferCapturing=false;s.transferPanel=0;captureHidden=false;};
        plotTransfers=std::make_unique<PlotTransferUi>(*w.jobs,*w.commands,w.settings["plot_copy"],std::move(host));
        if(auto keys=app.GetKeymapResolverHandle().lock())plotTransfers->Register(*keys);
        w.plotSession.transferAction=[this](int action){plotTransfers->Request(action);};
        app.GetEditorLayer().RegisterSettingsTab({"scapslab.plots","Plots",[this]{plotTransfers->DrawPreferences();}});
        dropOwner=this;previousDrop=glfwSetDropCallback(glfwGetCurrentContext(),[](GLFWwindow* window,int count,const char** paths){if(!dropOwner)return;for(int i=0;i<count;++i){const auto path=std::filesystem::u8path(paths[i]);if(path.extension()==".png" || path.extension()==".svg")dropOwner->droppedPlots.push_back(path);else if(dropOwner->previousDrop){const char* file=paths[i];dropOwner->previousDrop(window,1,&file);}}});
        if(!std::getenv("SCAPSLAB_GALLERY_EXPORT") && !std::getenv("SCAPSLAB_NO_IDLE_THROTTLE")) app.SetIdleWaitProvider([this,generation=w.plotGen,busy=w.Pending()]() mutable ->double { // idle: sleep until input; keep result/morph frames active
            const bool changed=std::exchange(generation,this->w.plotGen)!=this->w.plotGen;
            const bool pending=this->w.Pending(),finished=std::exchange(busy,pending) && !pending;
            if(changed || finished || this->w.plotSession.morphFrame==ImGui::GetFrameCount() || ImGui::IsAnyItemActive() || ImGui::GetIO().WantTextInput || this->w.tutorial.Active() || this->requested || this->exporting) return 0.;
            return pending || this->w.warmJob ? 0.05 : 0.5;});
        app.SetCloseGuard([this] {if(!this->w.dirty && !this->w.Pending()){PersistSession(true);return true;}creating=false;closing=true;requested=true;return false;});
        persistedSettings=w.plotSession.settings;
        if(const auto config=app.GetConfigManager().lock()) w.SetRecentPath((config->GetConfigDirectory()/Path{"scapslab-recent.json"}).Utf8()); // async read/write; Workflow::OnUpdate persists changes
    }
    ~ScapsCloseGuard() override{PlotRaster::Stop();ResetGraphExportUi();w.plotSession.transferAction={};if(dropOwner==this){if(glfwGetCurrentContext())glfwSetDropCallback(glfwGetCurrentContext(),previousDrop);dropOwner=nullptr;}}
    void OnUpdate(float) override {
        if(ImGui::GetFrameCount()>=3 && appliedEpoch!=w.epoch)ApplySession();
    }
    void OnImGuiRender() override {
        if(captureHidden) {
            captureHidden=false;auto& s=w.plotSession;s.transferAll=transferScope==1;
            const auto activeDevice=w.project.active_device;const auto activePlot=s.activePlot;
            ImGui::PushStyleVar(ImGuiStyleVar_Alpha,0);ImGui::SetNextWindowSize({1000,800});
            ImGui::Begin("##SST plot capture",nullptr,ImGuiWindowFlags_NoInputs|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoFocusOnAppearing|ImGuiWindowFlags_NoBringToFrontOnFocus|ImGuiWindowFlags_NoDocking);
            if(transferScope==2){for(const auto& panel:panels)if(transferPanels.contains(panel->GetId())){ImGui::PushID(int(panel->GetId()));ImGui::SetCursorPos({10,30});panel->RenderContent();ImGui::PopID();}}
            else for(const auto& device:w.project.devices) {
                w.project.active_device=device->id;const auto run=device->selectedRun;std::set<std::string> runs;
                if(transferScope==1){if(const auto it=w.selectedPlotRuns.find(device->id);it!=w.selectedPlotRuns.end())runs=it->second;if(runs.empty() && device->id==activeDevice)runs.insert(run);}
                else {runs.insert("");for(const auto& item:device->history)runs.insert(item.at("run_id").get<std::string>());}
                for(const auto& selected:runs){if(transferScope==1 && std::find(transferRequested.begin(),transferRequested.end(),device->id+"/"+selected)==transferRequested.end())continue;device->selectedRun=selected;s.transferPrefix=device->id+"/"+(selected.empty()?"Live":selected)+"/";++w.plotGen;
                    if(transferScope==3)s.transferTargets={transferRequested.begin(),transferRequested.end()};
                    for(const auto& panel:panels)if(transferScope==3?transferPanels.contains(panel->GetId()):panel==panels[18]){ImGui::PushID(int(panel->GetId()));ImGui::SetCursorPos({10,30});panel->RenderContent();ImGui::PopID();}}
                device->selectedRun=run;
            }
            ImGui::End();ImGui::PopStyleVar();w.project.active_device=activeDevice;s.activePlot=activePlot;++w.plotGen;
            s.transferAll=false;s.transferPrefix.clear();s.transferTargets.clear();captureDone=true;
        }
        for(const auto& path:droppedPlots)plotTransfers->OfferImage(path);droppedPlots.clear();
        bool plotFocused=false;for(const auto& panel:panels)if(panel->Capabilities().kind==PanelKind::Document)if(auto* native=ImGui::FindWindowByName(panel->ImGuiName().c_str());native && GImGui->NavWindow && ImGui::IsWindowChildOf(GImGui->NavWindow,native,false,false))plotFocused=true;
        const auto& rect=w.plotSession.activePlotRect;const auto mouse=ImGui::GetIO().MousePos;
        if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) && (mouse.x<rect[0] || mouse.y<rect[1] || mouse.x>rect[2] || mouse.y>rect[3]))w.plotSession.copyFocus=false;
        plotTransfers->Draw(plotFocused && w.plotSession.copyFocus);
        RenderGraphExportDialog(w.commands,w.jobs,false);
        w.interacting=ImGui::IsAnyItemActive();w.dragging=std::exchange(w.dragSeen,false); // dragSeen: a slider was held last frame
        ScapsLab::Library::DrawDropChoice(w);
        if(ImGui::GetFrameCount()<3)return; // apply after Core's deferred window settings
        if(std::getenv("SCAPSLAB_PERF")) { // frame-time log: avg/max over 2 s windows
            static double sum=0,mx=0;static int n=0;static auto last=std::chrono::steady_clock::now();
            const double ms=ImGui::GetIO().DeltaTime*1000.;sum+=ms;mx=std::max(mx,ms);++n;
            if(std::chrono::steady_clock::now()-last>std::chrono::seconds(2)) {std::fprintf(stderr,"[perf] frames %d avg %.2f ms max %.2f ms | %s\n",n,sum/n,mx,w.MemoryReport().c_str());sum=mx=0;n=0;last=std::chrono::steady_clock::now();}
        }
        if(appliedEpoch!=w.epoch)return;
        PersistSession();
        if(w.plotPreferences){
            ImGui::SetNextWindowSize(ImVec2(470,360),ImGuiCond_FirstUseEver);
            if(ImGui::Begin("Plot settings",&w.plotPreferences) && ImGui::BeginTable("plot_preferences",2)){
                ImGui::TableNextRow();ImGui::TableSetColumnIndex(0);ImGui::AlignTextToFramePadding();ImGui::TextUnformatted("Auto-fit margin [%]");ImGui::TableSetColumnIndex(1);ImGui::SetNextItemWidth(-1);
                double margin=w.plotSession.settings.margin;if(ScapsLab::DrawBoundValue("##auto_fit_margin",margin,"plot_margin_percent")){w.plotSession.settings.margin=float(margin);++w.plotSession.revision;w.projectDirty=true;w.RefreshDirty();}
                auto &session=w.plotSession;
                const auto row=[](const char *label){ImGui::TableNextRow();ImGui::TableSetColumnIndex(0);ImGui::AlignTextToFramePadding();ImGui::TextUnformatted(label);ImGui::TableSetColumnIndex(1);ImGui::SetNextItemWidth(-1);};
                row("Plot");if(ImGui::BeginCombo("##plot",settingsPlot.empty()?"Select a plot":settingsPlot.c_str())){for(const auto &[id,v]:session.settings.plots)if(ImGui::Selectable(id.c_str(),id==settingsPlot))settingsPlot=id;ImGui::EndCombo();}
                if(!settingsPlot.empty()){
                    auto &v=session.settings.plots[settingsPlot];const auto &r=session.runtime[settingsPlot];bool changed=false;
                    const char *axes[]={"Log X1","Log X2","Log X3","Log Y1","Log Y2","Log Y3"};
                    for(int i=0;i<6;++i)if(r.enabled[i]){row(axes[i]);ImGui::PushID(i);bool log=v.log[i].value_or(r.logBefore[i]);if(ImGui::Checkbox("##log",&log)){v.log[i]=log;changed=true;}ImGui::PopID();}
                    row("Legend shown");bool shown=v.legend.value_or(r.legendShown);if(ImGui::Checkbox("##legend",&shown)){v.legend=shown;changed=true;}
                    row("Legend position");const int locations[]={ImPlotLocation_NorthWest,ImPlotLocation_North,ImPlotLocation_NorthEast,ImPlotLocation_West,ImPlotLocation_Center,ImPlotLocation_East,ImPlotLocation_SouthWest,ImPlotLocation_South,ImPlotLocation_SouthEast};
                    int location=0;for(int i=0;i<9;++i)if(locations[i]==v.legendLocation.value_or(r.legendLocation))location=i;
                    if(ImGui::Combo("##legend_position",&location,"Top left\0Top\0Top right\0Left\0Center\0Right\0Bottom left\0Bottom\0Bottom right\0")){v.legendLocation=locations[location];changed=true;}
                    if(changed){++session.revision;w.projectDirty=true;w.RefreshDirty();}
                }
                ImGui::EndTable();
            }ImGui::End();
        }
        if(auto *window=glfwGetCurrentContext()) glfwSetWindowTitle(window,(w.project.name+(w.dirty?" *":"")+" - ScapsLab").c_str());
        if(w.inputContexts) {
            const bool historyKeys=!ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId);
            w.inputContexts->SetActive("scapslab.undo.available",historyKeys && w.CanUndo());
            w.inputContexts->SetActive("scapslab.redo.available",historyKeys && w.CanRedo());
        }
        if(!ImGui::GetIO().WantTextInput) {
            if(ImGui::IsKeyPressed(ImGuiKey_F,false) && !ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeyShift && !ImGui::GetIO().KeyAlt) w.fineLock=!w.fineLock; // F = fine slider mode (touchpads)
        }
        if((!w.openRequest.empty() || !w.fileAction.empty()) && w.Pending()) w.status="Project action queued; waiting for the current calculation or pending edits";
        if(!w.fileAction.empty() && !w.Pending()) {
            const auto action=std::exchange(w.fileAction,std::string{});
            if(action=="new") {creating=true;closing=false;if(w.dirty)requested=true;else Proceed();}
            else if(action=="exit") {if(!w.dirty){PersistSession(true);glfwSetWindowShouldClose(glfwGetCurrentContext(),GLFW_TRUE);}else {creating=false;closing=true;requested=true;}}
            else if(action=="export_results") exporting=true;
            else if(action=="recover") w.openRequest=w.recoveryPath;
            else if(action=="save" || action=="save_as") (void)Save(action=="save_as");
            else if(action=="import_def" || action=="export_def") {try {const auto file=action=="import_def"?OpenFileDialog({"SCAPS definition","def"}):SaveFileDialog({"SCAPS definition","def"},"device.def");if(file)(void)w.Dispatch({{"operation",action},{"path",file->Utf8()}});}catch(const std::exception &e){w.status=e.what();}}
            else if(action=="open") {try {if(const auto file=OpenFileDialog({"ScapsLab / device","scapslab,yaml,yml"})) w.openRequest=file->Utf8();}catch(const std::exception &e){w.status=e.what();}}
        }
        if(std::getenv("SCAPSLAB_GALLERY_EXPORT")) exporting=true;
        if(exporting) {
            if(std::getenv("SCAPSLAB_GALLERY_EXPORT"))ImGui::SetNextWindowFocus();
            ImGui::SetNextWindowSize(ImVec2(720,400),ImGuiCond_FirstUseEver);
            if(ImGui::Begin("Export results",&exporting)) {
                const auto runs=w.ResultRuns();
                const char *formats[]={"csv","json","png","svg","pdf"};
                ImGui::TextUnformatted("Saved snapshots only. Export does not calculate or change solver settings.");
                if(ImGui::BeginTable("export_fields",2,ImGuiTableFlags_SizingStretchProp)) {
                    ImGui::TableSetupColumn("Label",0,.25f);ImGui::TableSetupColumn("Control",0,.75f);
                    auto row=[](const char *label){ImGui::TableNextRow();ImGui::TableSetColumnIndex(0);ImGui::TextUnformatted(label);ImGui::TableSetColumnIndex(1);ImGui::SetNextItemWidth(-1);};
                    row("Format");if(ImGui::Combo("##format",&exportFormat,"CSV\0JSON\0PNG\0SVG\0PDF\0")) {auto path=std::filesystem::path(exportPath).replace_extension(formats[exportFormat]);std::snprintf(exportPath,sizeof(exportPath),"%s",path.string().c_str());}
                    row("All saved runs");ImGui::Checkbox("##all",&exportAll);
                    row("Selected run");ImGui::BeginDisabled(exportAll || runs.empty());
                    selectedRun=std::clamp(selectedRun,0,std::max(0,int(runs.size())-1));
                    const std::string preview=runs.empty()?"No saved results":runs[selectedRun].runId;
                    if(ImGui::BeginCombo("##run",preview.c_str())) {for(int i=0;i<int(runs.size());++i) if(ImGui::Selectable(runs[i].runId.c_str(),i==selectedRun))selectedRun=i;ImGui::EndCombo();}ImGui::EndDisabled();
                    row("Destination");ImGui::InputText("##destination",exportPath,sizeof(exportPath),ImGuiInputTextFlags_AutoSelectAll);
                    ImGui::EndTable();
                }
                if(ImGui::Button("Browse...")) {try {if(const auto file=SaveFileDialog({"Results export",formats[exportFormat]},exportPath))std::snprintf(exportPath,sizeof(exportPath),"%s",file->Utf8().c_str());}catch(const std::exception &e){w.status=e.what();}}
                ImGui::TextWrapped("CSV/JSON include point status, provenance and effective settings. Plots: PNG/SVG/PDF via PlotLab (one file per run).");
                ImGui::BeginDisabled(w.Busy() || runs.empty());
                if(ImGui::Button("Export")) {std::vector<std::string> ids;if(!exportAll)ids.push_back(runs[selectedRun].runId);app.GetEventBusRef()->PublishNew<ScapsLab::ProjectExportRequested>(exportPath,formats[exportFormat],exportAll,ids);}
                ImGui::EndDisabled();ImGui::SameLine();if(ImGui::Button("Close"))exporting=false;
                ImGui::TextWrapped("%s",w.status.c_str());
            }ImGui::End();
        }
        if(!w.openRequest.empty() && !w.Pending()) {opening=std::exchange(w.openRequest,std::string{});creating=false;closing=false;if(w.dirty)requested=true;else Proceed();}
        if(requested) {ImGui::OpenPopup("Unsaved ScapsLab project");requested=false;}
        if(ImGui::BeginPopupModal("Unsaved ScapsLab project",nullptr,ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted(closing?"Save changes before closing?":creating?"Save changes before creating a new project?":"Save changes before opening another project?");
            ImGui::TextWrapped("%s",w.status.c_str());
            if(w.Saving()) ImGui::TextUnformatted("Saving the project, please wait...");
            else if(closing && !w.dirty && !w.Busy() && !saving) {Proceed();ImGui::CloseCurrentPopup();} // save finished while the close popup was up
            if(w.Busy()) ImGui::TextUnformatted("Wait for the active operation or cancel it in Devices / Run.");
            ImGui::BeginDisabled(w.Busy() || saving);
            if(ImGui::Button("Save and continue")) saving=Save();
            ImGui::SameLine();if(ImGui::Button("Discard")) {Proceed();ImGui::CloseCurrentPopup();}
            ImGui::EndDisabled();ImGui::SameLine();if(ImGui::Button("Keep editing")) {saving=false;opening.clear();creating=false;closing=false;ImGui::CloseCurrentPopup();}
            if(saving && !w.Pending()) {saving=false;if(w.response.value("ok",false) && !w.dirty) {Proceed();ImGui::CloseCurrentPopup();}}
            ImGui::EndPopup();
        }
    }
};
}
void SetupApplication(Application &app) {
    using namespace ScapsLab;
    RegisterPython();
    std::string startupSettings;
    if(const auto config=app.GetConfigManager().lock()) {
        UiSettingsPath()=(config->GetConfigDirectory()/Path{"scapslab-ui.json"}).Utf8();
        startupSettings=UiSettingsPath(); // read below, once the Workflow exists (start-up read, before the first frame)
    }
    if(std::getenv("SCAPSLAB_EXPERIMENTAL")) ExperimentalPanels()=std::string(std::getenv("SCAPSLAB_EXPERIMENTAL"))=="1";
    if(auto jobs=app.GetJobSystemHandle().lock()) {
        const auto hardware=std::thread::hardware_concurrency();
        if(hardware>1 && jobs->GetThreadCount()<hardware-1)(void)jobs->SetThreadCount(hardware-1);
    }
    if(const auto config=app.GetConfigManager().lock()) {
        const auto executable=Platform::CurrentExecutablePath();
        const auto defaults=executable?(Path{executable.Value().Native().parent_path()}/Path{"parameter_bounds.yaml"}).Utf8():std::string{};
        const auto diagnostic=InitializeParameterBounds(defaults,(config->GetPaths().userConfigDirectory/Path{"scapslab/parameter_bounds.yaml"}).Utf8());
        if(!diagnostic.empty())app.GetNotifierRef()->Warning("Parameter bounds",diagnostic,NotificationCategory::Project);
    }
    auto state=CreateUnique<Workflow>(app.GetJobSystemHandle().lock(),app.GetCommandRegistryHandle().lock(),app.GetEventBusRef(),app.GetNotifierRef()); auto *w=state.get();
    w->RegisterIo(app.GetIOLayer());
    if(!startupSettings.empty()) {
        w->settingsPath=startupSettings;std::string text,error;
        if(Io::Load(startupSettings,text,error)) {try {w->settings=Json::parse(text);}catch(...) {}}
        if(!w->settings.is_object()) w->settings=Json::object();
        ExperimentalPanels()=w->settings.value("experimental_panels",false);
        if(w->settings.contains("session"))w->plotSession.settings.Read(w->settings["session"]);
    }
    w->Current().SetDocument(NewDeviceDocument()); w->Current().name=w->Current().Document().at("case_id");w->path="";
    if(!startupFile.empty()) {(void)w->Dispatch({{"operation","project_load"},{"path",startupFile}});while(w->Pending()){w->OnUpdate(0);std::this_thread::sleep_for(std::chrono::milliseconds(5));}}
    const char *gallery=std::getenv("SCAPSLAB_GALLERY_PANEL");
    w->lightResponse=true;w->viewIdleSeconds=5; // S4: Json views of idle results are freed (typed results stay)
    w->autoRecalculateBand=true;
    w->autoRecalculate=true;
    ImGui::GetIO().ConfigDebugHighlightIdConflicts=true;
    if(gallery && std::atoi(gallery)>=11 && std::atoi(gallery)<=14) {
        auto draft=w->Current().Document();
        draft["layers"][0]["defects"]=Json::array();
        for(const auto *shape:{"gaussian","cb_tail","vb_tail"}) {
            auto d=NewDefect();d["scapslab_id"]=std::string("preview-")+shape;d["energy_distribution"]=shape;d["Nt_m3"]=1e17;
            if(std::string(shape)=="cb_tail") d["energy_reference"]="relative_to_Ec";
            if(std::string(shape)=="vb_tail") d["energy_reference"]="relative_to_Ev";
            draft["layers"][0]["defects"].push_back(d);
        }
        auto second=draft["layers"][0];second["scapslab_id"]="layer-preview-2";second["name"]="Window";second["thickness_m"]=2e-7;
        second["defects"]=Json::array();second["material"]["chi_eV"]=4.1;second["material"]["Eg_eV"]=1.4;draft["layers"].push_back(second);
        auto sheet=NewDefect(true);sheet["id"]="interface-preview";sheet["energy_distribution"]="gaussian";sheet["energy_offset_eV"]=0.5;sheet["Nt_m2"]=1e11;
        draft["interface_defects"]=Json::array({sheet});draft["external"]["area_m2"]=1e-4;draft["external"]["series_ohm_m2"]=1e-5;draft["external"]["shunt_ohm_m2"]=1.;
        (void)w->Dispatch({{"operation","edit"},{"document",draft}});
        while(w->Pending()) {w->OnUpdate(0);std::this_thread::sleep_for(std::chrono::milliseconds(5));}
        w->Current().selectedInterface=0;
    }
    if(gallery && (std::atoi(gallery)>=19 || std::getenv("SCAPSLAB_GALLERY_PN")) && startupFile.empty()) {
        (void)w->Dispatch({{"operation","edit"},{"document",ReadProject((ExamplesDirectory()/"08-pn-illumination.yaml").string())}});
        while(w->Pending()){w->OnUpdate(0);std::this_thread::sleep_for(std::chrono::milliseconds(5));}
    }
    if(gallery && std::atoi(gallery)==22 && startupFile.empty()) {
        auto draft=w->Current().Document();draft["external"]["series_ohm_m2"]=1e-5;draft["external"]["shunt_ohm_m2"]=1.;
        for(int i=0;i<2;++i) {auto defect=NewDefect();defect["scapslab_id"]="gr-defect-"+std::to_string(i);defect["Nt_m3"]=1e17;draft["layers"][0]["defects"].push_back(defect);}
        for(auto &layer:draft["layers"]) layer["recombination"]={{"radiative_cm3_s",1e-14},{"auger_n_cm6_s",2.8e-31},{"auger_p_cm6_s",1e-31}};
        auto sheet=NewDefect(true);sheet["id"]="gr-interface";sheet["Nt_m2"]=1e10;draft["interface_defects"].push_back(sheet);
        (void)w->Dispatch({{"operation","edit"},{"document",draft}});
        while(w->Pending()){w->OnUpdate(0);std::this_thread::sleep_for(std::chrono::milliseconds(5));}
        w->Current().selectedBias=10;
    }
    if(gallery && startupFile.empty()) {
        (void)w->Dispatch({{"operation",std::atoi(gallery)>=11 && std::atoi(gallery)<19?"band":"run"},{"voltage_V",0.05}});
        while(w->Pending()) {w->OnUpdate(0);std::this_thread::sleep_for(std::chrono::milliseconds(5));}
    }
    if(gallery && std::atoi(gallery)==19 && std::getenv("SCAPSLAB_OPTICAL_TAB") && std::string(std::getenv("SCAPSLAB_OPTICAL_TAB"))=="2") {
        (void)w->Dispatch({{"operation","edit"},{"patch",{{"external",{{"series_ohm_m2",1e-5},{"shunt_ohm_m2",1.}}}}}});
        while(w->Pending()){w->OnUpdate(0);std::this_thread::sleep_for(std::chrono::milliseconds(5));}
        (void)w->Dispatch({{"operation","qe"},{"start_nm",300.},{"stop_nm",1500.},{"points",61}});
        while(w->Pending()){w->OnUpdate(0);std::this_thread::sleep_for(std::chrono::milliseconds(5));}
    }
    if(gallery && std::atoi(gallery)>=16 && std::atoi(gallery)<=18) {
        auto settings=BatchDefaults();settings["axes"][0]["count"]=5;
        (void)w->Dispatch({{"operation","batch_settings"},{"spec",settings}});
        while(w->Pending()){w->OnUpdate(0);std::this_thread::sleep_for(std::chrono::milliseconds(5));}
        (void)w->Dispatch({{"operation","run_batch"}});
        while(w->Pending()){w->OnUpdate(0);std::this_thread::sleep_for(std::chrono::milliseconds(5));}
    }
    const bool single=gallery && std::string(gallery)!="default";
    if(gallery && startupFile.empty() && (!single || (std::atoi(gallery)>=6 && std::atoi(gallery)<10))) {
        for(const auto *kind:{"cv","cf"}) {
            (void)w->Dispatch({{"operation",kind},{"start_V",-0.5},{"stop_V",0.5},{"step_V",0.05},{"frequency_Hz",1e4},
                {"voltage_V",0.0},{"start_Hz",10.0},{"stop_Hz",1e7},{"points",61},{"temperature_K",w->Current().Document().at("temperature_K")}});
            while(w->Pending()) {w->OnUpdate(0);std::this_thread::sleep_for(std::chrono::milliseconds(5));}
        }
    }
    if(std::getenv("SCAPSLAB_GALLERY_DIRTY")) {
        (void)w->Dispatch({{"operation","project_edit"},{"name",w->project.name+" (edited)"}});
        while(w->Pending()) {w->OnUpdate(0);std::this_thread::sleep_for(std::chrono::milliseconds(5));}
    }
    auto &editor=app.GetEditorLayer();
    w->livePreviewStride=std::clamp(w->settings.value("live_preview_stride",4),0,4);
    editor.RegisterSettingsTab({"scapslab.live_preview","Live preview",[w]{
        if(ImGui::BeginTable("live-preview-settings",2)) {
            ImGui::TableNextColumn();ImGui::AlignTextToFramePadding();ImGui::TextUnformatted("Live preview resolution");ImGui::TableNextColumn();ImGui::SetNextItemWidth(-1);
            int stride=w->livePreviewStride;if(ImGui::Combo("##resolution",&stride,"Auto\0Every point\0Every 2nd point\0Every 3rd point\0Every 4th point\0")){(void)w->Exec(Cmd::LivePreviewResolution::Make(stride));}
            if(ImGui::IsItemHovered())ImGui::SetTooltip("For drag and typed edits: every 4th sweep point by default. Auto targets 30 solves/s using measured solve time, capped at every 4th sweep point. Keeps both endpoints. Spatial mesh stays fixed for smooth profiles. Release always computes the full, exact result.");
            ImGui::EndTable();
        }
    }});
    editor.RegisterSettingsTab({"scapslab.parameter_bounds","Parameter bounds",[w]{DrawParameterBoundsPreferences(*w);}});
    std::vector<Ref<Panel>> panels;
    for(int v=0;v<32;++v) if(!single || std::atoi(gallery)==v) {
        auto panel=CreateRef<Panel>(w,v,single); panels.push_back(panel);
        if(!single)panel->SeparateViews();
        if(!single && !PanelShown(v)) continue; // hidden in basic mode: kept only so panel indices stay valid, never registered or docked
        const auto id=editor.RegisterWindow(panel);
        for(PanelId i=1;i<id;++i) if(auto existing=editor.FindPanel(i).lock();existing && existing->GetTitle()=="Logging Panel") existing->SetVisible(false);
    }
    if(!single) {
        for(int tool=0;tool<3;++tool) {
            auto window=CreateRef<ToolWindow>(*w,tool);editor.RegisterWindow(window);
            {
                class FocusTool final:public ICommand {
                    Ref<ToolWindow> window;
                public:
                    explicit FocusTool(Ref<ToolWindow> window):window(std::move(window)){}
                    Result<void> Execute(CommandContext&) override{window->FocusInput();return {};}
                    std::string Description() const override{return "Focus plot tool";}
                };
                const CommandID id{tool==0?"scapslab.export.focus":tool==1?"scapslab.palettes.focus":"scapslab.console.focus"};
                const std::string name=tool==0?"Plot Export":tool==1?"Plot Palettes":"Python Console";
                (void)w->commands->Register({id,name,"Window"},[window](CommandContext&){return CreateUnique<FocusTool>(window);});
                (void)w->commands->SetMenu(id,"Window/"+name,tool==2?"Ctrl+`":"");
                if(tool==2)if(auto keymap=app.GetKeymapResolverHandle().lock())(void)keymap->RegisterBinding({"scapslab.console.focus",*ParseKeyChord("Ctrl+`"),id});
            }
        }
        auto workspace=editor.GetWindows();workspace->EnableDockZones();
        workspace->RegisterBuiltinWorkspace("Simulation",{},panels[4]->GetId());
        workspace->RegisterBuiltinWorkspace("Analysis",{panels[18]->GetId(),panels[26]->GetId(),panels[27]->GetId()});
    }
    if(!single) app.InsertLayerBefore(LayerId::ImGui,CreateUnique<DefaultLayout>(panels,gallery!=nullptr,editor.GetWindows()));
    app.InsertLayerBefore(LayerId::ImGui,CreateUnique<ScapsCloseGuard>(app,*w,panels));
    InstallTutorialUi(app,*w,panels);
    app.InsertLayerBefore(LayerId::ImGui,std::move(state));
}
}



int main(int argc,char **argv) {
    for(int i=1;i<argc;++i) if(std::string(argv[i])=="--tutorial-verify") {
        try {
            if(i+1>=argc || std::string(argv[i+1]).starts_with("--")) throw std::invalid_argument("--tutorial-verify requires a tutorial ID");
            const std::string id=argv[i+1];
            std::string reportPath="tutorial-report.json";
            for(int j=1;j<argc;++j) if(std::string(argv[j])=="--tutorial-report") {if(j+1>=argc)throw std::invalid_argument("--tutorial-report requires a JSON path");reportPath=argv[j+1];}
            const auto report=SST::ScapsLab::VerifyTutorial(id);
            std::string error;
            if(!SST::TextFileIO::Save(SST::Path{reportPath},report.dump(2),error)) throw std::runtime_error(error);
            std::cout<<report.dump(2)<<std::endl;return report.value("ok",false)?0:1;
        } catch(const std::exception &e) {std::cerr<<e.what()<<std::endl;return 2;}
    }
    for(int i=1;i<argc;++i) {const std::filesystem::path p=argv[i];if(p.extension()==".scapslab" || p.extension()==".yaml" || p.extension()==".yml") {startupFile=std::filesystem::absolute(p).string();break;}}
    auto app=SST::Application::Create(argc,argv,SST::SetupApplication);return app.Run();
}
