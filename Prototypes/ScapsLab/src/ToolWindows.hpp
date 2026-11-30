#pragma once
#include "PlotTools.hpp"
namespace SST::ScapsLab {
class ToolWindow final:public EditorWindow {
    Workflow& w;int kind;
    std::array<char,4096> input{};
    std::array<char,1024> path{};
    std::string output;
    std::vector<std::string> history;int historyAt=0;
    bool focus=false,pendingExport=false;
    int format=0,palette=0,background=0;
    bool asShown=true;
    float width=120,height=90,dpi=300;
    Ref<ConsoleJob> consoleJob;JobId consoleId=0,exportId=0;
    std::vector<PlotColour> userColours{{0,0,0,1},{1,.5f,0,1}};
    std::array<char,256> paletteName{"Custom"};
    static void Label(const char* label){ImGui::AlignTextToFramePadding();ImGui::TextUnformatted(label);ImGui::SameLine(130);ImGui::SetNextItemWidth(-1);}
public:
    ToolWindow(Workflow& w,int kind):EditorWindow(kind==0?"scapslab.export":kind==1?"scapslab.palettes":"scapslab.console",kind==0?"Export":kind==1?"Palettes":"Console",kind!=2,WindowCapabilities{.home=DockZone::Bottom}),w(w),kind(kind){}
    void FocusInput(){SetVisible(true);focus=true;}
    void Render() override {if(focus)RequestActivation();EditorWindow::Render();}
protected:
    void RenderContent() override {
        if(focus && kind!=2)focus=false;
        if(kind==2) {
            if(consoleId)if(auto state=w.jobs->TryGetStatus(consoleId);state && (*state==JobStatus::Completed || *state==JobStatus::Failed || *state==JobStatus::Cancelled)) {
                output+=*state==JobStatus::Completed?consoleJob->output:w.jobs->GetJob(consoleId)->errorMessage+"\n";consoleId=0;consoleJob.reset();
            }
            ImGui::BeginChild("Output",{0,-ImGui::GetFrameHeightWithSpacing()},ImGuiChildFlags_Borders);ImGui::TextUnformatted(output.c_str());ImGui::EndChild();
            Label("Python");if(focus){ImGui::SetKeyboardFocusHere();focus=false;}
            ImGui::BeginDisabled(consoleId!=0);
            const bool enter=ImGui::InputText("##input",input.data(),input.size(),ImGuiInputTextFlags_EnterReturnsTrue|ImGuiInputTextFlags_CallbackHistory,[](ImGuiInputTextCallbackData* data){
                auto& self=*static_cast<ToolWindow*>(data->UserData);if(data->EventKey==ImGuiKey_UpArrow)self.historyAt=std::max(0,self.historyAt-1);else self.historyAt=std::min(int(self.history.size()),self.historyAt+1);
                data->DeleteChars(0,data->BufTextLen);if(self.historyAt<int(self.history.size()))data->InsertChars(0,self.history[self.historyAt].c_str());return 0;
            },this);
            ImGui::EndDisabled();
            if(enter && input[0]){consoleJob=CreateRef<ConsoleJob>();consoleJob->source=input.data();output+=std::string(">>> ")+input.data()+"\n";history.emplace_back(input.data());historyAt=int(history.size());auto id=CreateRef<JobId>(0);CommandContext context;context.Set("job",consoleJob);context.Set("job_id",id);auto result=w.commands->Execute(CommandID{"scapslab.console.run"},std::move(context));consoleId=*id;if(!result)output+=result.Error().userMessage;input[0]=0;focus=true;}
            return;
        }
        if(kind==1) {
            Label("Palette");ImGui::Combo("##palette",&palette,"Okabe-Ito (colour-blind safe)\0Viridis\0Custom\0");
            if(palette==2){Label("Name");ImGui::InputText("##name",paletteName.data(),paletteName.size());for(std::size_t i=0;i<userColours.size();++i){ImGui::PushID(int(i));Label(("Colour "+std::to_string(i+1)).c_str());ImGui::ColorEdit4("##colour",userColours[i].data(),ImGuiColorEditFlags_NoInputs);ImGui::PopID();}if(userColours.size()<64 && ImGui::Button("Add colour"))userColours.push_back({.5f,.5f,.5f,1});}
            const auto colours=palette==0?std::vector<PlotColour>{{0,0,0,1},{.9f,.6f,0,1},{.35f,.7f,.9f,1},{0,.6f,.5f,1},{.95f,.9f,.25f,1},{0,.45f,.7f,1},{.8f,.4f,0,1},{.8f,.6f,.7f,1}}:palette==1?std::vector<PlotColour>{{.267f,.005f,.329f,1},{.23f,.322f,.546f,1},{.128f,.567f,.551f,1},{.369f,.789f,.383f,1},{.993f,.906f,.144f,1}}:userColours;
            if(ImGui::Button("Apply to active plot") && !w.plotSession.activePlot.empty()){CommandContext context;context.Set("args",PaletteRequest{w.plotSession.activePlot,colours});(void)w.commands->Execute(CommandID{"scapslab.palette.apply"},std::move(context));}
            if(ImGui::Button("Apply to all plots")){CommandContext context;context.Set("args",PaletteRequest{"*",colours});(void)w.commands->Execute(CommandID{"scapslab.palette.apply"},std::move(context));}
            if(palette==2 && ImGui::Button("Save user palette")){w.settings["user_palettes"][paletteName.data()]=userColours;w.SaveSettings();}
            if(w.settings.contains("user_palettes"))for(auto it=w.settings["user_palettes"].begin();it!=w.settings["user_palettes"].end();++it)if(ImGui::Button(it.key().c_str())){userColours=it->get<std::vector<PlotColour>>();std::snprintf(paletteName.data(),paletteName.size(),"%s",it.key().c_str());palette=2;}
            return;
        }
        ImGui::Text("Active plot: %s",w.plotSession.activePlot.c_str());
        Label("Format");ImGui::Combo("##format",&format,"PNG\0SVG\0PDF\0CSV\0");
        Label("As shown");ImGui::Checkbox("##as-shown",&asShown);
        Label("Background");ImGui::Combo("##background",&background,"White\0Transparent\0As shown\0");
        ImGui::BeginDisabled(asShown);
        Label("Width [mm]");ImGui::DragFloat("##width",&width,.5f,1,2000);
        Label("Height [mm]");ImGui::DragFloat("##height",&height,.5f,1,2000);
        ImGui::EndDisabled();
        Label("DPI");ImGui::DragFloat("##dpi",&dpi,1,36,2400);
        Label("Destination");ImGui::InputText("##path",path.data(),path.size());
        if(ImGui::Button("Export as shown")) {
            static const char* formats[]={"png","svg","pdf","csv"};
            if(!path[0]){if(auto file=SaveFileDialog({"Plot",formats[format]},("plot."+std::string(formats[format])).c_str()))std::snprintf(path.data(),path.size(),"%s",file->Utf8().c_str());}
            if(path[0]){w.plotSession.exportSnapshot.reset();w.plotSession.exportWidthMm=asShown?0:width;w.plotSession.exportHeightMm=asShown?0:height;w.plotSession.exportRequested=true;pendingExport=true;}
        }
        if(pendingExport && w.plotSession.exportSnapshot) {
            auto job=CreateRef<PlotExportJob>();job->snapshot=std::move(w.plotSession.exportSnapshot);job->path=path.data();job->format=std::array{"png","svg","pdf","csv"}[format];job->dpi=dpi;const auto c=background==2?ImGui::GetStyleColorVec4(ImGuiCol_FrameBg):ImVec4(1,1,1,background==1?0.f:1.f);
            job->writer=[colour=PlotColour{c.x,c.y,c.z,c.w}](const auto& data,const auto& target,const auto& type,double resolution){WritePlotWithBackground(data,target,type,resolution,colour);};
            auto id=CreateRef<JobId>(0);CommandContext context;context.Set("job",job);context.Set("job_id",id);auto result=w.commands->Execute(CommandID{"scapslab.plot.export"},std::move(context));exportId=*id;if(!result)w.status=result.Error().userMessage;pendingExport=false;w.plotSession.exportSnapshot.reset();
        }
        if(exportId)if(auto status=w.jobs->TryGetStatus(exportId);status){if(*status==JobStatus::Completed)ImGui::TextUnformatted("Export complete");else if(*status==JobStatus::Failed)ImGui::TextWrapped("%s",w.jobs->GetJob(exportId)->errorMessage.c_str());else ImGui::TextUnformatted("Exporting...");}
    }
};
}
