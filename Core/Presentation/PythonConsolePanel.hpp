#pragma once
#include "Core/Presentation/PlotTransferJobs.hpp"
#include "Core/ScientificRuntime/Python/PythonConsole.hpp"
#include "Core/Presentation/Panels/EditorWindow.hpp"
#include <imgui.h>
namespace SST {
class ConsoleJob final:public IJob {
public:
    std::string source,output;
    std::string GetName() const override{return "Python Console";}
    std::string GetType() const override{return "python.console";}
    bool UsesPythonRuntime() const override{return true;}
    void Execute(JobContext& context) override{context.ThrowIfCancellationRequested();output=EvaluatePythonConsole(source);}
};

class PythonConsolePanel final: public EditorWindow {
    Ref<JobSystem> jobs; Ref<CommandRegistry> commands;
    std::array<char,4096> input{};
    std::string output;
    std::vector<std::string> history; int historyAt=0;
    bool focus=false;
    Ref<ConsoleJob> consoleJob; JobId consoleId=0;
    static void Label(const char* label){ImGui::AlignTextToFramePadding();ImGui::TextUnformatted(label);ImGui::SameLine(130);ImGui::SetNextItemWidth(-1);}
public:
    PythonConsolePanel(Ref<JobSystem> jobs,Ref<CommandRegistry> commands):EditorWindow("python.console","Console",false,{.home=DockZone::Bottom}),jobs(std::move(jobs)),commands(std::move(commands)){}
    void FocusInput(){SetVisible(true);focus=true;}
protected:
    void RenderContent() override {
            if(consoleId)if(auto state=jobs->TryGetStatus(consoleId);state && (*state==JobStatus::Completed || *state==JobStatus::Failed || *state==JobStatus::Cancelled)) {
                output+=*state==JobStatus::Completed?consoleJob->output:jobs->GetJob(consoleId)->errorMessage+"\n";consoleId=0;consoleJob.reset();
            }
            ImGui::BeginChild("Output",{0,-ImGui::GetFrameHeightWithSpacing()},ImGuiChildFlags_Borders);ImGui::TextUnformatted(output.c_str());ImGui::EndChild();
            Label("Python");if(focus){ImGui::SetKeyboardFocusHere();focus=false;}
            ImGui::BeginDisabled(consoleId!=0);
            const bool enter=ImGui::InputText("##input",input.data(),input.size(),ImGuiInputTextFlags_EnterReturnsTrue|ImGuiInputTextFlags_CallbackHistory,[](ImGuiInputTextCallbackData* data){
                auto& self=*static_cast<PythonConsolePanel*>(data->UserData);if(data->EventKey==ImGuiKey_UpArrow)self.historyAt=std::max(0,self.historyAt-1);else self.historyAt=std::min(int(self.history.size()),self.historyAt+1);
                data->DeleteChars(0,data->BufTextLen);if(self.historyAt<int(self.history.size()))data->InsertChars(0,self.history[self.historyAt].c_str());return 0;
            },this);
            ImGui::EndDisabled();
            if(enter && input[0]){consoleJob=CreateRef<ConsoleJob>();consoleJob->source=input.data();output+=std::string(">>> ")+input.data()+"\n";history.emplace_back(input.data());historyAt=int(history.size());auto id=CreateRef<JobId>(0);CommandContext context;context.Set("plot.transfer.job",std::static_pointer_cast<IJob>(consoleJob));context.Set("plot.transfer.id",id);auto result=commands->Execute(CommandID{"plot.transfer.submit"},std::move(context));consoleId=*id;if(!result)output+=result.Error().userMessage;input[0]=0;focus=true;}
    }
};
}
