#include "Core/dspch.hpp"
#include "Core/App/Application.hpp"
#include "Core/Presentation/EditorLayer.hpp"
#include "Presentation/Panels/WindowWorkspace.hpp"
#include "Presentation/Panels/MonteCarloScatterPanel.hpp"
#include "Presentation/Panels/CampaignPanel.hpp"
#include "Core/Commands/CommandRegistry.hpp"
#include <imgui.h>
#include <climits>
#include "Domain/JFMPrefitModels.hpp"
#include "Analysis/JFMFitEngine.hpp"

namespace SST::Prototypes::JFM {
CampaignPanel::CampaignPanel(Ref<JFMWorkspaceStore> store,Ref<JFMUserSettingsStore> settings,WeakRef<CommandRegistry> commands)
    :EditorWindow("jfm.campaigns","Campaigns",false,{.kind=PanelKind::Tool,.home=DockZone::Float}),
      m_Store(std::move(store)),m_Settings(std::move(settings)),m_Commands(std::move(commands)) {
    auto state=GetState();state.width=1000;state.height=700;ApplyState(state);
}
Ref<JFMCampaignResponse> CampaignPanel::Execute(JFMCampaignRequest request) {
    auto commands=m_Commands.lock();if(!commands)return {};
    auto out=CreateRef<JFMCampaignResponse>();CommandContext context;
    context.Set("request",std::move(request));context.Set("response",out);context.SetSource("Campaigns");
    auto result=commands->Execute(CommandID{JFMCampaignCommandId},std::move(context));
    if(!result){m_Status=result.Error().technicalDetails;return {};}
    return out;
}
void CampaignPanel::RenderContent() {
    const auto project=m_Store->GetActiveProjectHandle();
    if(project!=m_Project){m_Project=project;m_Preview.reset();m_SelectedCells.clear();m_SelectedRuns.clear();}
    ImGui::TextWrapped("Freeze model x noise x N x seeds x selected curves/T. Noise is assumed. Completion does not certify uncertainty.");
    if(ImGui::BeginTable("##campaign-settings",2,ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Label",ImGuiTableColumnFlags_WidthFixed,125.f);ImGui::TableSetupColumn("Control");
        const auto row=[](const char* label){ImGui::TableNextRow();ImGui::TableNextColumn();ImGui::TextUnformatted(label);ImGui::TableNextColumn();};
        row("Name");ImGui::InputText("##name",m_Name,sizeof(m_Name));
        row("Type");ImGui::TextUnformatted("Noise sensitivity");ImGui::SameLine();ImGui::Checkbox("##noise-sensitivity",&m_NoiseSensitivity);
        row("Models");
        const auto& models=PrefitModels;
        if(ImGui::BeginTable("##campaign-models",2,ImGuiTableFlags_SizingStretchSame)) {
            for(int i=0;i<static_cast<int>(models.size());++i){ImGui::TableNextColumn();ImGui::PushID(i);ImGui::TextUnformatted(models[i]);ImGui::SameLine();ImGui::Checkbox("##model",&m_Models[i]);ImGui::PopID();}
            ImGui::EndTable();
        }
        row("Noise [%]");
        for(std::size_t i=0;i<m_Noise.size();++i){ImGui::PushID(static_cast<int>(i));ImGui::DragFloat("##noise",&m_Noise[i],.1f,0.f,100.f,"%.3f %%",ImGuiSliderFlags_AlwaysClamp);ImGui::PopID();}
        if(ImGui::SmallButton("Add noise"))m_Noise.push_back(m_Noise.back()+1);
        ImGui::SameLine();if(ImGui::SmallButton("Remove noise") && m_Noise.size()>1)m_Noise.pop_back();
        row("N [draws]");
        for(std::size_t i=0;i<m_Counts.size();++i){ImGui::PushID(static_cast<int>(i));ImGui::DragInt("##count",&m_Counts[i],1,1,1000000,"%d",ImGuiSliderFlags_AlwaysClamp);ImGui::PopID();}
        if(ImGui::SmallButton("Add N"))m_Counts.push_back(m_Counts.back());
        ImGui::SameLine();if(ImGui::SmallButton("Remove N") && m_Counts.size()>1)m_Counts.pop_back();
        row("Seeds");
        for(std::size_t i=0;i<m_Seeds.size();++i){ImGui::PushID(static_cast<int>(i));ImGui::DragInt("##seed",&m_Seeds[i],1,0,INT_MAX,"%d",ImGuiSliderFlags_AlwaysClamp);ImGui::PopID();}
        if(ImGui::SmallButton("Add seed"))m_Seeds.push_back(m_Seeds.back()<INT_MAX?m_Seeds.back()+1:0);
        ImGui::SameLine();if(ImGui::SmallButton("Remove seed") && m_Seeds.size()>1)m_Seeds.pop_back();
        row("Backend");ImGui::Combo("##campaign-backend",&m_Backend,"CPU FP64\0GPU FP64 (validated LM 4p/6p)\0");
        row("Output preset");ImGui::TextUnformatted("Summary only");ImGui::SameLine();ImGui::Checkbox("##summary-only",&m_SummaryOnly);
        ImGui::SameLine();
        if(ImGui::TreeNode("##storage-options","Storage: %d draws / %d MiB",m_ChunkSize,m_DiskBudgetMiB)) {
            if(ImGui::BeginTable("##storage-settings",2)) {
                row("Chunk [draws]");ImGui::DragInt("##chunk-size",&m_ChunkSize,1,1,1048576,"%d",ImGuiSliderFlags_AlwaysClamp);
                row("Disk budget [MiB]");ImGui::DragInt("##disk-budget",&m_DiskBudgetMiB,1,1,1048576,"%d",ImGuiSliderFlags_AlwaysClamp);
                ImGui::EndTable();
            }
            ImGui::TreePop();
        }
        row("Curve/T set");ImGui::Text("%zu selected",m_Store->GetSelectedCharacteristicIds().size());
        ImGui::EndTable();
    }
    const auto build=[&](JFMCampaignOperation operation){
        JFMCampaignRequest r;r.project=project;r.operation=operation;
        auto& d=r.definition;d.backend=m_Backend==1?JFMCampaignBackend::GpuFp64:JFMCampaignBackend::CpuFp64;d.name=m_Name;d.curves=m_Store->GetSelectedCharacteristicIds();d.settings=m_Settings->GetSnapshot().fitMonteCarlo;
        d.type=m_NoiseSensitivity?JFMCampaignType::NoiseSensitivity:JFMCampaignType::MeasurementBootstrap;
        d.chunkSize=m_ChunkSize;d.diskBudgetBytes=static_cast<std::uint64_t>(m_DiskBudgetMiB)*1024*1024;
        d.output=m_SummaryOnly?JFMCampaignOutput::SummaryOnly:JFMCampaignOutput::ParameterSamples;
        const auto& models=PrefitModels;
        for(int i=0;i<static_cast<int>(models.size());++i)if(m_Models[i])d.models.push_back({models[i],{}});
        for(float n:m_Noise)d.noisePercent.push_back(n);d.sampleCounts=m_Counts;
        for(int seed:m_Seeds)d.seeds.push_back(static_cast<std::uint32_t>(seed));
        return r;
    };
    if(ImGui::Button("Preview plan")) {
        if(auto out=Execute(build(JFMCampaignOperation::Preview))){m_Preview=out->plan;m_SelectedCells.clear();m_Status="Preview only; Freeze campaign stores these inputs.";}
    }
    ImGui::SameLine();
    if(ImGui::Button("Freeze campaign")) {
        if(auto out=Execute(build(JFMCampaignOperation::Create))){m_Preview=out->plan;m_SelectedCells.clear();m_Status="Frozen. Later draft edits require a new campaign.";}
    }
    const auto snapshot=m_Store->GetProjectSnapshot(project);
    ImGui::TextUnformatted("Frozen campaign");ImGui::SameLine();
    if(ImGui::BeginCombo("##campaign-history",m_Preview?m_Preview->definition.name.c_str():"Choose frozen campaign")) {
        for(const auto& campaign:snapshot.campaigns) {
            ImGui::PushID(campaign->definition.id.c_str());
            if(ImGui::Selectable(campaign->definition.name.c_str(),m_Preview && m_Preview->definition.id==campaign->definition.id)) {
                m_Preview=campaign;m_SelectedCells.clear();
            }ImGui::PopID();
        }ImGui::EndCombo();
    }
    if(m_Preview) {
        const bool frozen=std::any_of(snapshot.campaigns.begin(),snapshot.campaigns.end(),[&](const auto& c){return c->definition.id==m_Preview->definition.id;});
        std::uint64_t draws=0,bytes=0;
        for(const auto& c:m_Preview->cells){draws+=c.input->settings.monteCarloSamples;bytes+=c.input->settings.monteCarloSamples*(JFMModelParameterNames(c.input->characteristic.info.prefit->modelId).size()+15)*sizeof(double);}
        ImGui::Text("%s | %zu cells | %llu requested draws | exact population cache",m_Preview->definition.backend==JFMCampaignBackend::GpuFp64?"GPU FP64":"CPU FP64",m_Preview->cells.size(),static_cast<unsigned long long>(draws));
        ImGui::Text("%zu point fits before reuse | sample table <= %.2f MiB uncompressed",m_Preview->cells.size(),double(bytes)/(1024*1024));
        if(ImGui::Button("Select all cells"))for(const auto& c:m_Preview->cells)m_SelectedCells.insert(c.id);
        ImGui::SameLine();if(ImGui::Button("Clear cells"))m_SelectedCells.clear();
        ImGui::BeginDisabled(!frozen || m_SelectedCells.empty());
        if(ImGui::Button("Queue selected cells")) {
            JFMCampaignRequest r;r.operation=JFMCampaignOperation::Submit;r.project=project;r.campaignId=m_Preview->definition.id;
            r.cellIds.assign(m_SelectedCells.begin(),m_SelectedCells.end());
            if(auto out=Execute(std::move(r)))m_Status="Queued "+std::to_string(out->runIds.size())+" new Runs.";
        }ImGui::EndDisabled();
        ImGui::BeginDisabled(!frozen);
        if(ImGui::Button("Purge cache")) {
            JFMCampaignRequest r;r.operation=JFMCampaignOperation::PurgeCache;r.project=project;r.campaignId=m_Preview->definition.id;
            if(Execute(std::move(r)))m_Status="Reuse cache cleared; unreferenced chunks removed. Run history is retained.";
        }
        ImGui::EndDisabled();
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Stops reuse of previous populations and removes orphan chunks. Referenced Run artifacts are retained.");
        if(ImGui::BeginTable("##campaign-matrix",7,ImGuiTableFlags_Borders|ImGuiTableFlags_RowBg|ImGuiTableFlags_ScrollY|ImGuiTableFlags_ScrollX|ImGuiTableFlags_Resizable|ImGuiTableFlags_SizingFixedFit,ImVec2(0,200))) {
            for(const auto* col:{"Curve","Selected","Model","T [K]","Noise [%]","N","Seed"})ImGui::TableSetupColumn(col);
            ImGui::TableHeadersRow();
            for(const auto& cell:m_Preview->cells) {
                const auto& input=*cell.input;ImGui::PushID(cell.id.c_str());ImGui::TableNextRow();
                ImGui::TableNextColumn();ImGui::TextUnformatted(input.characteristic.info.name.c_str());
                ImGui::TableNextColumn();bool selected=m_SelectedCells.contains(cell.id);
                if(ImGui::Checkbox("##selected",&selected)){if(selected)m_SelectedCells.insert(cell.id);else m_SelectedCells.erase(cell.id);}
                ImGui::TableNextColumn();ImGui::TextUnformatted(input.characteristic.info.prefit->modelId.c_str());
                ImGui::TableNextColumn();ImGui::Text("%.2f",*input.characteristic.info.temperatureK);
                ImGui::TableNextColumn();ImGui::Text("%.3f",input.settings.monteCarloNoisePercent);
                ImGui::TableNextColumn();ImGui::Text("%d",input.settings.monteCarloSamples);
                ImGui::TableNextColumn();ImGui::Text("%u",input.settings.monteCarloSeed);ImGui::PopID();
            }ImGui::EndTable();
        }
    }
    ImGui::SeparatorText("Queue / immutable Run history");
    if(ImGui::Button("Select active Runs"))for(const auto& r:snapshot.analysisRuns)if(!JFMRunFinished(r->status) && r->input->solverPolicy==JFMCampaignPointPolicy)m_SelectedRuns.insert(r->id);
    ImGui::BeginDisabled(m_SelectedRuns.empty());
    if(ImGui::Button("Cancel selected Runs")) {
        JFMCampaignRequest r;r.operation=JFMCampaignOperation::Cancel;r.project=project;r.runIds.assign(m_SelectedRuns.begin(),m_SelectedRuns.end());
        if(Execute(std::move(r)))m_Status="Cancellation requested; committed chunks are retained.";
    }ImGui::EndDisabled();
    ImGui::SameLine();ImGui::BeginDisabled(m_SelectedRuns.empty());
    if(ImGui::Button("Resume selected Runs")) {
        JFMCampaignRequest r;r.operation=JFMCampaignOperation::Resume;r.project=project;r.runIds.assign(m_SelectedRuns.begin(),m_SelectedRuns.end());
        if(Execute(std::move(r)))m_Status="Resuming verified committed chunks in the same Attempt.";
    }ImGui::EndDisabled();
    const float available=ImGui::GetContentRegionAvail().y;
    const float historyHeight=available>=2.f*ImGui::GetFrameHeightWithSpacing()?std::min(220.f,available-ImGui::GetTextLineHeightWithSpacing()):220.f;
    if(ImGui::BeginTable("##campaign-runs",6,ImGuiTableFlags_Borders|ImGuiTableFlags_RowBg|ImGuiTableFlags_ScrollY|ImGuiTableFlags_ScrollX|ImGuiTableFlags_Resizable|ImGuiTableFlags_SizingFixedFit,ImVec2(0,historyHeight))) {
        const char* columns[]={"Run / model","Selected","State","Attempted / N","Durable","Point fit"};
        const float widths[]={430,60,95,115,135,110};
        for(int i=0;i<6;++i)ImGui::TableSetupColumn(columns[i],ImGuiTableColumnFlags_WidthFixed,widths[i]);
        ImGui::TableHeadersRow();
        for(auto it=snapshot.analysisRuns.rbegin();it!=snapshot.analysisRuns.rend();++it) {
            const auto& r=**it;ImGui::PushID(r.id.c_str());ImGui::TableNextRow();ImGui::TableNextColumn();
            ImGui::Text("%s / %s / %.3f %%",r.input->characteristic.info.name.c_str(),r.input->characteristic.info.prefit->modelId.c_str(),r.input->settings.monteCarloNoisePercent);
            if(ImGui::IsItemHovered())ImGui::SetTooltip("Run: %s\nAttempt: %s\nWork: %s\nModel: %s\nNoise: %.3f %%\n%s\n%s",r.id.c_str(),r.attemptId.c_str(),r.workId.c_str(),r.input->characteristic.info.prefit->modelId.c_str(),r.input->settings.monteCarloNoisePercent,r.error.c_str(),r.summary.sampleSaveError.c_str());
            ImGui::Text("%s [%s]",r.id.c_str(),r.input->settings.preferGpu?"GPU FP64":"CPU FP64");
            // Completed populations keep a document's Run binding immutable during resume.
            ImGui::BeginDisabled(r.status!=JFMRunStatus::Completed);
            if(ImGui::SmallButton("Open result documents")) {
                for(const auto& window:Application::Get().GetEditorLayer().GetWindows()->Windows())
                    if(auto plots=std::dynamic_pointer_cast<MonteCarloScatterPanel>(window);plots && plots->GetTitle()=="Monte Carlo") {
                        plots->OpenRunDocuments(project,r);break;
                    }
            }
            ImGui::EndDisabled();
            ImGui::TableNextColumn();bool selected=m_SelectedRuns.contains(r.id);
            if(ImGui::Checkbox("##selected",&selected)){if(selected)m_SelectedRuns.insert(r.id);else m_SelectedRuns.erase(r.id);}
            ImGui::TableNextColumn();ImGui::TextUnformatted(JFMRunStatusName(r.status));
            ImGui::TableNextColumn();
            const float pending=JFMRunFinished(r.status)?0.f:float((std::max)(0,r.attempted-r.durable));
            const float progress=r.input->settings.monteCarloSamples?(float(r.durable)+.5f*pending)/r.input->settings.monteCarloSamples:0.f;
            ImGui::ProgressBar(r.status==JFMRunStatus::Completed?1.f:std::clamp(progress,0.f,.99f));
            ImGui::Text("%d / %d",r.attempted,r.input->settings.monteCarloSamples);
            ImGui::TableNextColumn();ImGui::Text("%d committed",r.durable);ImGui::Text("%d running",r.running);
            ImGui::TableNextColumn();ImGui::TextWrapped("%s",!r.reusedPopulationRunId.empty()?"population cached":r.reusedPointRunId.empty()?"computed":"point reused");ImGui::PopID();
        }ImGui::EndTable();
    }
    ImGui::TextWrapped("%s",m_Status.c_str());
}
}
