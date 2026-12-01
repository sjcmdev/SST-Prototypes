#pragma once
#include "PlotTools.hpp"
#include <sst/plotlab/host/PlotToolsView.hpp>
namespace SST::ScapsLab {
class ToolWindow final:public EditorWindow {
    Workflow& w;int kind;
    std::array<char,4096> input{};
    std::string output;
    std::vector<std::string> history;int historyAt=0;
    bool focus=false;
    PlotToolsView plotTools;
    Ref<ConsoleJob> consoleJob;JobId consoleId=0;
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
        PlotToolsView::Host host{w.plotSession.activePlot,w.settings,*w.jobs,
            [this](double width,double height){auto& s=w.plotSession;s.exportSnapshot.reset();s.exportWidthMm=width;s.exportHeightMm=height;s.exportRequested=true;},
            [this]{return std::exchange(w.plotSession.exportSnapshot,{});},
            [this](PaletteRequest request){CommandContext c;c.Set("args",std::move(request));const auto result=w.commands->Execute(CommandID{"scapslab.palette.apply"},std::move(c));if(!result)w.status=result.Error().userMessage;},
            [this](Ref<PlotExportJob> job){auto id=CreateRef<JobId>(0);CommandContext c;c.Set("job",std::move(job));c.Set("job_id",id);const auto result=w.commands->Execute(CommandID{"scapslab.plot.export"},std::move(c));if(!result)throw std::runtime_error(result.Error().userMessage);return *id;},
            [this]{w.SaveSettings();},[this](std::string error){w.status=std::move(error);}};
        plotTools.Render(kind,host);
    }
};
}
