#include "BatchAnalysisPanel.hpp"
#include "PlotWorkflow.hpp"
#include "Core/Platform/NativeFileDialog.hpp"
#include <imgui.h>
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <algorithm>
#include <cctype>
#include <sstream>

namespace SST::Prototypes::PlotLab {
namespace widgets=sst::ui::widgets;
namespace {
const char* const dataExtensions[]={".csv",".tsv",".txt",".dat"};
std::string Join(const std::vector<std::string>& values) {std::string out;for(const auto& v:values)out+=(out.empty()?"":", ")+v;return out;}
std::vector<std::string> Split(const std::string& text) {
    std::vector<std::string> out;std::stringstream in(text);std::string item;
    while(std::getline(in,item,',')){const auto a=item.find_first_not_of(' '),b=item.find_last_not_of(' ');if(a!=std::string::npos)out.push_back(item.substr(a,b-a+1));}
    return out;
}
}
void BatchAnalysisPanel::AddFolder(const std::filesystem::path& folder) {
    std::vector<std::filesystem::path> found;
    for(const auto& entry:std::filesystem::directory_iterator(folder)) {
        auto ext=entry.path().extension().string();std::transform(ext.begin(),ext.end(),ext.begin(),[](unsigned char c){return char(std::tolower(c));});
        if(entry.is_regular_file() && std::find(std::begin(dataExtensions),std::end(dataExtensions),ext)!=std::end(dataExtensions))found.push_back(entry.path());
    }
    std::sort(found.begin(),found.end());   // deterministic row order
    auto& files=document.workflowState.batchFiles;
    for(const auto& path:found){const auto text=path.u8string();const std::string file(text.begin(),text.end());if(std::find(files.begin(),files.end(),file)==files.end())files.push_back(file);}
    Changed();
}
void BatchAnalysisPanel::Draw(PlotWorkflow& workflow) {
    auto& open=document.workflowState.batchOpen;   // persisted with the project like the analysis editor
    if(!open)return;
    auto& t=document.workflowState.batchTemplate;auto& files=document.workflowState.batchFiles;
    if(Split(metadataText)!=t.metadata)metadataText=Join(t.metadata);   // template replaced by Open/Python
    ImGui::SetNextWindowSize({620,640},ImGuiCond_FirstUseEver);
    const bool shown=ImGui::Begin("Batch Processing",&open);
    if(!open)Changed();
    if(!shown){ImGui::End();return;}
    const auto& status=workflow.batchAnalysis.Poll();
    if(widgets::Text("Name",&t.name,0,"Summary workbook name; a rerun with the same name refreshes it in place (graphs keep working) and reuses unchanged files"))Changed();
    // Import: the same typed recipe as the Import dialog or a saved import profile.
    if(widgets::BeginCombo("Import",t.import.name.c_str(),0,"Import settings applied to every file")) {
        if(ImGui::Selectable("Current Import dialog settings")){t.import=document.importUi.recipe;Changed();}
        for(const auto& [name,recipe]:document.importPresets)if(ImGui::Selectable(name.c_str(),t.import==recipe)){t.import=recipe;Changed();}
        widgets::EndCombo();
    }
    if(widgets::Text("X column",&t.x,0,"Column name after import (mapping output name or header)"))Changed();
    if(widgets::Text("Y column",&t.y,0,"Column name after import"))Changed();
    if(widgets::Text("Sigma column",&t.sigma,0,"Optional uncertainty column; empty = none"))Changed();
    if(widgets::Text("Metadata",&metadataText,0,"Comma-separated metadata fields copied into the summary (e.g. T); a missing field fails that row")){t.metadata=Split(metadataText);Changed();}
    if(widgets::BeginLabelledRow("Analysis","Operation of the analysis editor; curves are never produced in batch")) {
        ImGui::AlignTextToFramePadding();ImGui::TextUnformatted(pl::scientificOperationIds[static_cast<unsigned>(t.analysis.operation)]);ImGui::SameLine();
        if(ImGui::Button("Use analysis editor settings")){t.analysis=workflow.panel.Recipe().settings;Changed();}
        widgets::EndLabelledRow();
    }
    ImGui::SeparatorText("Files");
    if(ImGui::Button("Add files...")){for(const auto& path:OpenFilesDialog({"Delimited data","csv,tsv,txt,dat"})){const auto file=path.Utf8();if(std::find(files.begin(),files.end(),file)==files.end())files.push_back(file);}Changed();}
    ImGui::SameLine();if(ImGui::Button("Add folder...")){for(const auto& folder:PickFoldersDialog(false))try{AddFolder(folder.Native());}catch(const std::exception& e){message=e.what();}}
    ImGui::SameLine();ImGui::BeginDisabled(files.empty());if(ImGui::Button("Clear")){files.clear();Changed();}ImGui::EndDisabled();
    ImGui::SameLine();ImGui::Text("%zu files",files.size());
    if(ImGui::BeginChild("##files",{0,160},ImGuiChildFlags_Borders)) {
        ImGuiListClipper clipper;clipper.Begin(static_cast<int>(files.size()));
        while(clipper.Step())for(int i=clipper.DisplayStart;i<clipper.DisplayEnd;++i) {
            const auto path=std::filesystem::u8path(files[i]);const auto shown=(path.parent_path().filename()/path.filename()).u8string();
            ImGui::TextUnformatted(std::string(shown.begin(),shown.end()).c_str());if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",files[i].c_str());
        }
    }ImGui::EndChild();
    const bool running=status.stage==BatchStage::Running;
    ImGui::BeginDisabled(running || files.empty() || t.x.empty() || t.y.empty());
    if(ImGui::Button("Run")) {
        message.clear();std::vector<std::filesystem::path> paths;for(const auto& f:files)paths.push_back(std::filesystem::u8path(f));
        try{workflow.batchAnalysis.Submit(t,std::move(paths));}catch(const std::exception& e){message=e.what();}
    }
    ImGui::EndDisabled();
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && !running && (files.empty() || t.x.empty() || t.y.empty()))ImGui::SetTooltip("Add files and choose the X and Y columns");
    ImGui::SameLine();ImGui::BeginDisabled(!running);if(ImGui::Button("Cancel"))workflow.batchAnalysis.Cancel();ImGui::EndDisabled();
    ImGui::SameLine();ImGui::ProgressBar(running?status.progress:status.stage==BatchStage::Published?1.f:0.f,{-1,0},running?"Processing":"");
    // Fixed status line: the last result stays visible while the next run is computing.
    ImGui::TextWrapped("%s",message.empty()?status.message.c_str():message.c_str());
    if(status.workbook && document.project->objects().contains(status.workbook))ImGui::Text("Summary: %s",document.project->object(status.workbook).name.c_str());
    ImGui::End();
}
}
