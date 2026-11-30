#pragma once
#include "PlotTransferJobs.hpp"
#include "Core/Input/KeymapResolver.hpp"
#include "Core/Input/KeyBinding.hpp"
#include "Core/Input/ContextManager.hpp"
#include "Core/Platform/NativeFileDialog.hpp"
#include <imgui.h>
#include <implot.h>
#include <shellapi.h>
#include <glad/gl.h>
#include <chrono>

namespace SST {
class PlotTransferUi {
public:
    void OfferImage(const std::filesystem::path& path){try{if(importId)throw std::runtime_error("Wait for the current image import");importJob=CreateRef<PlotImportJob>();importJob->path=path;importId=Submit(importJob);}catch(const std::exception& e){error=e.what();}}
    struct Host {
        std::function<std::string()> active;
        std::function<std::vector<std::string>(int)> names;
        std::function<void(const std::vector<std::string>&)> capture;
        std::function<std::vector<NamedPlot>()> take;
        std::function<void(std::shared_ptr<const PlotClipboard::Snapshot>)> open;
        std::function<void()> persist;
        std::function<void()> cancel;
    } host;
private:
    JobSystem& jobs;CommandRegistry& commands;PlotClipboard::Json& config;
    PlotClipboard::Settings settings;
    bool copyDialog=false,sendDialog=false,openCopy=false,openSend=false,pending=false,page=true,copyWhenReady=false,emf=true;
    int scope=0;std::vector<std::string> chosen;
    std::vector<NamedPlot> captured;
    Ref<PlotCopyJob> copyJob;JobId copyId=0,officeId=0;
    Ref<PlotImportJob> importJob;JobId importId=0;bool pendingPaste=false;
    std::shared_ptr<const PlotClipboard::Snapshot> paste;
    std::string error,completed;
    std::array<char,128> presetName{"My theme"};
    std::array<char,2048> destination{};
    std::string theme="<Last used>";
    template<class F> void Try(F&& action){try{action();}catch(const std::exception& e){error=e.what();}}
    Ref<PlotCopyJob> previewJob;JobId previewId=0;
    GLuint previewTexture=0;int previewWidth=0,previewHeight=0;
    PlotClipboard::Settings previewSettings;bool havePreviewSettings=false;
    static void Row(const char* name){ImGui::TableNextRow();ImGui::TableSetColumnIndex(0);ImGui::AlignTextToFramePadding();ImGui::TextUnformatted(name);ImGui::TableSetColumnIndex(1);ImGui::SetNextItemWidth(-1);}
    void Persist(){config["last_used"]=PlotClipboard::WriteSettings(settings);if(host.persist)host.persist();}
    void CancelCapture(){if(pending && host.cancel)host.cancel();pending=false;captured.clear();if(previewId){(void)jobs.RequestCancel(previewId);previewId=0;previewJob.reset();}}
    void RequestCapture(bool all=false){host.capture(all?chosen:std::vector<std::string>{host.active()});pending=true;}
    void StartCopy(){if(captured.empty())throw std::runtime_error("Activate a plot first");copyJob=CreateRef<PlotCopyJob>();copyJob->snapshot=captured.front().snapshot;copyJob->settings=settings;copyJob->page=page;copyId=Submit(copyJob);copyWhenReady=true;Persist();}
    void Preview() {
        if(captured.empty()){ImGui::TextUnformatted("Waiting for the active plot to render...");return;}
        if(previewId)if(auto status=jobs.TryGetStatus(previewId);status && (*status==JobStatus::Completed || *status==JobStatus::Failed || *status==JobStatus::Cancelled)) {
            const auto id=std::exchange(previewId,0);if(*status==JobStatus::Completed) {
                const auto& image=previewJob->image;if(!previewTexture)glGenTextures(1,&previewTexture);
                GLint previous=0;glGetIntegerv(GL_TEXTURE_BINDING_2D,&previous);glBindTexture(GL_TEXTURE_2D,previewTexture);
                glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
                glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,image.width,image.height,0,GL_BGRA,GL_UNSIGNED_BYTE,image.dibV5.data()+sizeof(BITMAPV5HEADER));glBindTexture(GL_TEXTURE_2D,previous);
                previewWidth=image.width;previewHeight=image.height;
            }else error=jobs.GetJob(id)->errorMessage;previewJob.reset();
        }
        const auto equal=[](const auto& a,const auto& b){return a.format==b.format && a.units==b.units && a.quality==b.quality && a.width==b.width && a.height==b.height && a.dpi==b.dpi && a.asShown==b.asShown && a.transparent==b.transparent;};
        if(!previewId && (!havePreviewSettings || !equal(settings,previewSettings))) {
            previewSettings=settings;havePreviewSettings=true;auto options=settings;
            const auto [w,h]=PlotClipboard::Dimensions(*captured.front().snapshot,options);const double scale=std::min(1.,480./std::max(w,h));
            options.asShown=false;options.units=0;options.width=float(w*scale);options.height=float(h*scale);options.dpi=std::max(36.f,float(options.dpi*scale));
            previewJob=CreateRef<PlotCopyJob>();previewJob->snapshot=captured.front().snapshot;previewJob->settings=options;previewJob->previewOnly=true;previewId=Submit(previewJob);
        }
        if(previewTexture){const float scale=std::min(480.f/previewWidth,260.f/previewHeight);ImGui::Image(ImTextureRef(ImTextureID(previewTexture)),{previewWidth*scale,previewHeight*scale});}
        else ImGui::Dummy({480,260});
    }
    void DrawCopy() {
        if(openCopy){ImGui::OpenPopup("Copy Graph as Image");openCopy=false;}
        ImGui::SetNextWindowSize({580,0},ImGuiCond_Appearing);
        ImGui::SetNextWindowSizeConstraints({580,0},{580,1200});
        if(ImGui::BeginPopupModal("Copy Graph as Image",&copyDialog,ImGuiWindowFlags_AlwaysAutoResize)) {
            if(ImGui::BeginTable("copy-settings",2,ImGuiTableFlags_SizingStretchProp,{550,0})) {
                ImGui::TableSetupColumn("Label",ImGuiTableColumnFlags_WidthFixed,215);ImGui::TableSetupColumn("Control",ImGuiTableColumnFlags_WidthStretch);
                Row("Theme");if(ImGui::BeginCombo("##theme",theme.c_str())) {
                    if(ImGui::Selectable("<Last used>"))LoadTheme("<Last used>");
                    if(ImGui::Selectable("<Default>"))LoadTheme("<Default>");
                    if(config.contains("presets"))for(auto it=config["presets"].begin();it!=config["presets"].end();++it)if(ImGui::Selectable(it.key().c_str()))LoadTheme(it.key());
                    ImGui::EndCombo();
                }
                Row("Format");ImGui::Combo("##format",&settings.format,"PNG\0JPEG\0SVG\0EMF\0");
                Row("Size");int size=settings.asShown?0:1;if(ImGui::Combo("##size",&size,"As shown on screen\0Fixed size\0"))settings.asShown=size==0;
                ImGui::BeginDisabled(settings.asShown);
                Row("Units");const int oldUnits=settings.units;if(ImGui::Combo("##units",&settings.units,"px\0cm\0in\0")){const auto factor=[&](int u){return u==0?1.f:u==1?settings.dpi/2.54f:settings.dpi;};const float ratio=factor(oldUnits)/factor(settings.units);settings.width*=ratio;settings.height*=ratio;}
                const char* units[]={"px","cm","in"};Row((std::string("Width [")+units[settings.units]+"]").c_str());ImGui::DragFloat("##width",&settings.width,settings.units==0?1.f:.1f,.01f,16000);
                Row((std::string("Height [")+units[settings.units]+"]").c_str());ImGui::DragFloat("##height",&settings.height,settings.units==0?1.f:.1f,.01f,16000);ImGui::EndDisabled();
                Row("DPI");ImGui::DragFloat("##dpi",&settings.dpi,1,36,2400);
                Row("Transparent background");ImGui::BeginDisabled(settings.format==1);ImGui::Checkbox("##transparent",&settings.transparent);ImGui::EndDisabled();
                Row("JPEG quality [%]");ImGui::BeginDisabled(settings.format!=1);ImGui::SliderInt("##quality",&settings.quality,1,100);ImGui::EndDisabled();
                Row("Preset name");ImGui::InputText("##preset",presetName.data(),presetName.size());
                ImGui::EndTable();
            }
            if(ImGui::Button("Save theme") && presetName[0]){config["presets"][presetName.data()]=PlotClipboard::WriteSettings(settings);host.persist();}
            ImGui::SameLine();if(ImGui::Button("Save as default")){config["default"]=PlotClipboard::WriteSettings(settings);host.persist();}
            Try([&]{Preview();});
            ImGui::BeginDisabled(pending || copyId!=0);
            if(ImGui::Button("Copy"))Try([&]{page=false;StartCopy();});
            ImGui::SameLine();if(ImGui::Button("Save image..."))Try([&] {
                const char* types[]={"png","jpg","svg","emf"};auto path=SaveFileDialog({"Graph image",types[settings.format]},("plot."+std::string(types[settings.format])).c_str());
                if(path){copyJob=CreateRef<PlotCopyJob>();copyJob->snapshot=captured.front().snapshot;copyJob->settings=settings;copyJob->fileOnly=true;completed=path->Utf8();copyWhenReady=false;copyId=Submit(copyJob);Persist();}
            });
            ImGui::EndDisabled();ImGui::SameLine();if(ImGui::Button("Close")){CancelCapture();copyDialog=false;ImGui::CloseCurrentPopup();}
            if(!error.empty())ImGui::TextWrapped("%s",error.c_str());
            ImGui::EndPopup();
        }
    }
    void DrawSend() {
        if(openSend){ImGui::OpenPopup("Send Graphs to Office");openSend=false;}
        ImGui::SetNextWindowSize({620,0},ImGuiCond_Appearing);
        ImGui::SetNextWindowSizeConstraints({620,0},{620,1200});
        if(ImGui::BeginPopupModal("Send Graphs to Office",&sendDialog,ImGuiWindowFlags_AlwaysAutoResize)) {
            if(ImGui::BeginTable("send-settings",2,ImGuiTableFlags_SizingStretchProp,{590,0})) {
                ImGui::TableSetupColumn("Label",ImGuiTableColumnFlags_WidthFixed,150);ImGui::TableSetupColumn("Control",ImGuiTableColumnFlags_WidthStretch);
                Row("Plots");if(ImGui::Combo("##scope",&scope,"Active\0Selected in tree\0All open\0All in project\0"))chosen=host.names(scope);
                Row("Picture");int type=emf?0:1;if(ImGui::Combo("##picture",&type,"EMF (vector)\0PNG\0"))emf=type==0;
                Row("Destination");ImGui::InputText("##destination",destination.data(),destination.size());
                ImGui::EndTable();
            }
            if(ImGui::BeginTable("chosen-plots",2)) {for(const auto& name:host.names(scope)){ImGui::PushID(name.c_str());Row(name.substr(0,name.find("###")).c_str());bool selected=std::find(chosen.begin(),chosen.end(),name)!=chosen.end();if(ImGui::Checkbox("##selected",&selected)){if(selected)chosen.push_back(name);else std::erase(chosen,name);}ImGui::PopID();}ImGui::EndTable();}
            if(ImGui::Button("Choose PPTX..."))Try([&]{if(auto file=SaveFileDialog({"PowerPoint","pptx"},"Graphs.pptx"))std::snprintf(destination.data(),destination.size(),"%s",file->Utf8().c_str());});
            ImGui::SameLine();if(ImGui::Button("Choose DOCX..."))Try([&]{if(auto file=SaveFileDialog({"Word","docx"},"Graphs.docx"))std::snprintf(destination.data(),destination.size(),"%s",file->Utf8().c_str());});
            ImGui::TextWrapped("Existing files: append plots. One plot per slide or paragraph, with its name.");
            ImGui::BeginDisabled(pending || officeId!=0 || !destination[0] || chosen.empty());
            if(ImGui::Button("Send"))Try([&]{captured.clear();RequestCapture(true);});
            ImGui::EndDisabled();ImGui::SameLine();if(ImGui::Button("Close")){CancelCapture();sendDialog=false;ImGui::CloseCurrentPopup();}
            if(!error.empty())ImGui::TextWrapped("%s",error.c_str());
            ImGui::EndPopup();
        }
    }
public:
    const PlotClipboard::Settings& CurrentSettings() const{return settings;}
    void LoadTheme(const std::string& name){Try([&]{settings=PlotClipboard::ReadSettings(name=="<Last used>"?config.value("last_used",PlotClipboard::Json()):name=="<Default>"?config.value("default",PlotClipboard::Json()):config.at("presets").at(name));theme=name;});}
    PlotTransferUi(JobSystem& jobs,CommandRegistry& commands,PlotClipboard::Json& config,Host host):host(std::move(host)),jobs(jobs),commands(commands),config(config){if(!config.is_object())config=PlotClipboard::Json::object();if(config.contains("last_used"))try{settings=PlotClipboard::ReadSettings(config["last_used"]);}catch(const std::exception& e){error=e.what();}}
    ~PlotTransferUi(){if(previewTexture && glDeleteTextures)glDeleteTextures(1,&previewTexture);}
    JobId Submit(Ref<IJob> job) {
        auto id=CreateRef<JobId>(0);CommandContext c;c.Set("plot.transfer.job",std::move(job));c.Set("plot.transfer.id",id);
        auto result=commands.Execute(CommandID{"plot.transfer.submit"},std::move(c));if(!result)throw std::runtime_error(result.Error().userMessage);return *id;
    }
    void Register(KeymapResolver& keys) {
        const auto check=[](const auto& r){if(!r)throw std::runtime_error(r.Error().userMessage);};
        for(const auto& [id,label,chord,menu,action]:{
            std::tuple{"plot.copy_page","Copy Page","Ctrl+J","Edit/Copy Page",0},
            std::tuple{"plot.copy_image","Copy Graph as Image...","Ctrl+Alt+J","Edit/Copy Graph as Image...",1},
            std::tuple{"plot.send_powerpoint","Send Graphs to PowerPoint...","","File/Send Graphs to PowerPoint...",2},
            std::tuple{"plot.send_word","Send Graphs to Word...","","File/Send Graphs to Word...",3},
            std::tuple{"plot.paste","Open clipboard as editable plot","","Edit/Open clipboard as editable plot",4}}) {
            class Action final:public ICommand {PlotTransferUi& ui;int action;public:Action(PlotTransferUi& ui,int action):ui(ui),action(action){}Result<void> Execute(CommandContext&)override{ui.Request(action);return {};}std::string Description()const override{return "Plot transfer";}};
            check(commands.Register({CommandID{id},label,"Plots"},[this,action](CommandContext&){return CreateUnique<Action>(*this,action);}));
            check(commands.SetMenu(CommandID{id},menu,chord));if(*chord)check(keys.RegisterBinding({id,*ParseKeyChord(chord),CommandID{id}}));
        }
    }
    void Request(int action) {
        try {
            error.clear();if(action==4){pendingPaste=true;return;}
            if(pending || copyId || officeId)throw std::runtime_error("Wait for the current plot transfer");
            if(action>=2){sendDialog=openSend=true;scope=0;chosen=host.names(0);std::snprintf(destination.data(),destination.size(),"Graphs.%s",action==2?"pptx":"docx");return;}
            if(host.active().empty())throw std::runtime_error("Activate a plot first");
            copyDialog=openCopy=action==1;page=action==0;captured.clear();havePreviewSettings=false;RequestCapture();
        }catch(const std::exception& e){error=e.what();}
    }
    void DrawPreferences() {
        if(ImGui::BeginTable("plot-copy-preferences",2)) {Row("Ctrl+C on an active plot");int mode=config.value("ctrl_c",0);if(ImGui::Combo("##ctrl-c",&mode,"Off\0Copy Page\0Copy Graph as Image <last used>\0")){config["ctrl_c"]=mode;host.persist();}ImGui::EndTable();}
    }
    void Draw(bool activePlotFocused) {
        try {
            if(pendingPaste && !importId){pendingPaste=false;importJob=CreateRef<PlotImportJob>();importJob->clipboard=true;importId=Submit(importJob);}
            if(importId)if(auto status=jobs.TryGetStatus(importId);status && (*status==JobStatus::Completed || *status==JobStatus::Failed || *status==JobStatus::Cancelled)){const auto id=std::exchange(importId,0);if(*status==JobStatus::Completed)paste=std::move(importJob->snapshot);else error=jobs.GetJob(id)->errorMessage;importJob.reset();}
            auto& io=ImGui::GetIO();if(activePlotFocused && !io.WantTextInput && !ImGui::IsAnyItemActive() && io.KeyCtrl && !io.KeyAlt && !io.KeyShift){
                const int mode=config.value("ctrl_c",0);if(mode && ImGui::IsKeyPressed(ImGuiKey_C,false)){Request(0);page=mode==1;}
                if(ImGui::IsKeyPressed(ImGuiKey_V,false))Request(4);
            }
            if(pending){auto ready=host.take();if(!ready.empty()){captured=std::move(ready);pending=false;
                if(sendDialog){auto job=CreateRef<PlotOfficeJob>();job->plots=std::move(captured);job->settings=settings;job->path=std::filesystem::u8path(destination.data());job->emf=emf;officeId=Submit(job);completed=destination.data();}
                else if(!copyDialog)StartCopy();}}
            if(copyId)if(auto status=jobs.TryGetStatus(copyId);status && (*status==JobStatus::Completed || *status==JobStatus::Failed || *status==JobStatus::Cancelled)){
                const auto id=std::exchange(copyId,0);if(*status==JobStatus::Completed){if(copyWhenReady)PlotClipboard::Copy(copyJob->image,copyJob->page,copyJob->settings.format);else PlotClipboard::Save(copyJob->image,std::filesystem::u8path(completed),copyJob->settings.format);error=copyWhenReady?"Copied":"Image saved";}else error=jobs.GetJob(id)->errorMessage;copyJob.reset();}
            if(officeId)if(auto status=jobs.TryGetStatus(officeId);status && (*status==JobStatus::Completed || *status==JobStatus::Failed || *status==JobStatus::Cancelled)){const auto id=std::exchange(officeId,0);if(*status==JobStatus::Completed)error="Saved "+completed;else{error=jobs.GetJob(id)->errorMessage;completed.clear();}}
            const bool hadCopy=copyDialog,hadSend=sendDialog;DrawCopy();DrawSend();if((hadCopy && !copyDialog) || (hadSend && !sendDialog))CancelCapture();
            if(paste){ImGui::OpenPopup("Editable SST plot");if(ImGui::BeginPopupModal("Editable SST plot",nullptr,ImGuiWindowFlags_AlwaysAutoResize)){ImGui::TextUnformatted("This image contains an SST plot snapshot.");if(ImGui::Button("Open as editable plot")){host.open(std::move(paste));ImGui::CloseCurrentPopup();}ImGui::SameLine();if(ImGui::Button("Cancel")){paste.reset();ImGui::CloseCurrentPopup();}ImGui::EndPopup();}}
            if((!error.empty() || pending) && !copyDialog && !sendDialog){ImGui::Begin("Plot transfer status",nullptr,ImGuiWindowFlags_AlwaysAutoResize);ImGui::TextWrapped("%s",pending?"Capturing active plot...":error.c_str());if(!completed.empty() && ImGui::Button("Show in Explorer"))ShellExecuteW(nullptr,L"open",L"explorer.exe",(L"/select,\""+std::filesystem::u8path(completed).wstring()+L"\"").c_str(),nullptr,SW_SHOWNORMAL);if(pending){if(ImGui::Button("Cancel")){CancelCapture();error.clear();}}else if(ImGui::Button("Dismiss"))error.clear();ImGui::End();}
        }catch(const std::exception& e){error=e.what();pending=false;}
    }
};
}
