#include "Core/dspch.hpp"
#include "Presentation/CapLabPrototypePanel.hpp"
#include "Presentation/SelectionLabel.hpp"
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <imgui.h>
#include <cstdio>

// Ranking 3 UI: plan the series (grouping + replica policy) -> user accepts the plan -> the rule runs per item ->
// the user chooses which results to preview; Accept (the shared preview bar) is one Undo step.
namespace SST::Prototypes::CapLab {
namespace {
ImVec4 StatusColor(BatchItemStatus s) {
    switch(s){case BatchItemStatus::Ready:return {.35f,.8f,.4f,1};case BatchItemStatus::NeedsDecision:return {.95f,.75f,.2f,1};
        case BatchItemStatus::Refused:return {.9f,.4f,.35f,1};default:return {.65f,.65f,.65f,1};}
}
}
void CapLabPrototypePanel::RenderBatch(BatchRule rule) {
    namespace w=sst::ui::widgets;
    const bool cv=rule==BatchRule::CVAutoRange;
    auto& ui=batchUI[cv?0:1];
    auto& doc=state->Document();
    auto& p=doc.project;
    ImGui::PushID(cv?"BatchCV":"BatchAS");
    if(!ImGui::CollapsingHeader(cv?"Series batch: CV Auto range":"Series batch: AS peaks and Gaussian fit")){ImGui::PopID();return;}
    if(ui.project!=state->workspace.active){ui=BatchUI{};ui.project=state->workspace.active;}
    ImGui::TextWrapped("%s",cv?"Applies the CV Auto range rule to every measurement of the series, each with its own window. Nothing is accepted automatically."
        :"Applies the AS peak filter and Gaussian fit to every temperature of the series. f_t(T) with its standard error goes to Arrhenius only after you accept. No defect is assigned.");
    if(w::Combo("Replica policy",&ui.policy,"Keep separate (recommended)\0Keep first only\0Exclude repeated\0",-1,
        "A repeated temperature is a separate acquisition. Replicas are never averaged automatically.")&&ui.plan)
        ApplyReplicaPolicy(*ui.plan,static_cast<ReplicaPolicy>(ui.policy));
    BatchRunSettings settings;
    if(cv) {
        settings.cv=cvUI;settings.cv.excluded_row_ids.clear();settings.cv.measurement_id=0;
        if(!settings.cv.cv_range){settings.cv.cv_range=CVRangeSettings{};settings.cv.include("cv_range");}
        w::Double("Maximum N spread between windows [1] (provisional)",&ui.maxSpread,.01f,"%.3g",
            "Different admissible windows moving N by more than this ask for a decision. Not calibrated.");
        settings.max_cv_N_spread=ui.maxSpread;
        ImGui::TextWrapped("Material: %s (set in the CV panel). Thresholds are the CV Auto thresholds (experimental).",settings.cv.material.empty()?"not selected":settings.cv.material.c_str());
    } else {
        if(ImGui::TreeNode("Rule thresholds (provisional, shared with the AS panel defaults)")) {
            w::Double("Minimum prominence / noise [1]",&ui.peaks.min_snr,.1f,"%.4g");
            w::Double("Minimum width (decades of f)",&ui.peaks.min_width_decades,.01f,"%.4g");
            w::Double("Minimum persistence [0..1]",&ui.peaks.min_persistence,.05f,"%.3g");
            w::Int("Maximum components",&ui.gauss.max_components,1,1,8);
            ImGui::TreePop();
        }
        settings.as.peak_detection=ui.peaks;settings.as.include("peak_detection");
        settings.as.gaussian_fit=ui.gauss;settings.as.include("gaussian_fit");
    }
    if(ImGui::Button("Plan series")){ui.plan=PlanBatch(CollectBatchMetadata(p),rule,static_cast<ReplicaPolicy>(ui.policy));ui.planRevision=doc.revision;}
    if(ui.plan) {
        const bool stale=ui.planRevision!=doc.revision;
        if(stale)ImGui::TextColored({.95f,.75f,.2f,1},"The project changed after planning; plan again.");
        ImGui::SeparatorText("Series preview");
        for(const auto& warning:ui.plan->warnings)ImGui::TextWrapped("%s",warning.c_str());
        for(const auto& [id,why]:ui.plan->unusable)ImGui::TextDisabled("%s: unusable (%s)",SelectionLabel(p,id).c_str(),why.c_str());
        for(std::size_t g=0;g<ui.plan->groups.size();++g) {
            auto& group=ui.plan->groups[g];
            ImGui::PushID(static_cast<int>(g));
            int included=0;for(const auto& item:group.items)included+=item.included;
            const std::string title=group.label+" - "+std::to_string(included)+" of "+std::to_string(group.items.size())+" included";
            if(ImGui::TreeNodeEx(title.c_str(),ImGuiTreeNodeFlags_DefaultOpen)) {
                for(auto& item:group.items) {
                    ImGui::PushID(static_cast<int>(item.measurement_id));
                    const bool hasTemperature=item.temperature_K.has_value();
                    ImGui::BeginDisabled(!hasTemperature);
                    ImGui::Checkbox("##include",&item.included);
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                    std::string line=SelectionLabel(p,item.measurement_id)+" / "+(hasTemperature?PhysicalText(item.temperature_K)+" K":std::string("no T"));
                    if(item.replica_index)line+=" / replica "+std::to_string(item.replica_index);
                    if(!item.note.empty())line+=" - "+item.note;
                    ImGui::TextUnformatted(line.c_str());
                    ImGui::PopID();
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        const bool noMaterial=cv && settings.cv.material.empty();
        ImGui::BeginDisabled(stale || state->activeJob!=0 || ui.plan->IncludedCount()==0 || noMaterial);
        if(ImGui::Button("Accept grouping and run the rule")){const auto r=state->RequestBatch(*ui.plan,settings);if(!r)state->status=r.Error().technicalDetails;}
        ImGui::EndDisabled();
        if(ui.plan->IncludedCount()==0)ImGui::TextDisabled("Nothing included: no measurement fits this rule or all are excluded.");
        else if(noMaterial)ImGui::TextDisabled("Select the material in the CV panel first.");
    }
    if(state->batchRun && state->batchRevision==doc.revision && state->batchRun->rule==rule) {
        const auto& run=*state->batchRun;
        if(ui.serial!=state->batchSerial){
            ui.serial=state->batchSerial;ui.checked.clear();
            for(std::size_t i=0;i<run.items.size();++i)if(run.items[i].status==BatchItemStatus::Ready)ui.checked.insert(i);
        }
        ImGui::SeparatorText("Batch results (preview)");
        ImGui::TextWrapped("%d ready, %d need a decision, %d refused%s.",run.ready,run.needs_decision,run.refused,run.cancelled?"; stopped, finished items kept":"");
        if(ImGui::BeginTable("batch-results",6,ImGuiTableFlags_Borders|ImGuiTableFlags_RowBg|ImGuiTableFlags_Resizable|ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("Use",ImGuiTableColumnFlags_WidthFixed,36);ImGui::TableSetupColumn("Measurement");ImGui::TableSetupColumn("T (K)");
            ImGui::TableSetupColumn("Status");ImGui::TableSetupColumn("Result");ImGui::TableSetupColumn("Reason");ImGui::TableHeadersRow();
            for(std::size_t i=0;i<run.items.size();++i) {
                const auto& item=run.items[i];
                ImGui::PushID(static_cast<int>(i));ImGui::TableNextRow();
                ImGui::TableNextColumn();
                bool use=ui.checked.contains(i);
                ImGui::BeginDisabled(!item.result);
                if(ImGui::Checkbox("##use",&use)){if(use)ui.checked.insert(i);else ui.checked.erase(i);}
                ImGui::EndDisabled();
                ImGui::TableNextColumn();ImGui::TextUnformatted(SelectionLabel(p,item.measurement_id).c_str());
                if(item.replica_index){ImGui::SameLine();ImGui::TextDisabled("(replica %d)",item.replica_index);}
                ImGui::TableNextColumn();ImGui::TextUnformatted(PhysicalText(item.temperature_K).c_str());
                ImGui::TableNextColumn();ImGui::TextColored(StatusColor(item.status),"%s",BatchStatusName(item.status));
                ImGui::TableNextColumn();
                if(cv){if(item.N_m3)ImGui::Text("N %.3g m^-3, Vint %.3g V",*item.N_m3,item.V_int_V.value_or(0));}
                else for(std::size_t c=0;c<item.frequency_Hz.size();++c){
                    if(c)ImGui::SameLine();
                    if(std::isfinite(item.ln_frequency_standard_error[c]))ImGui::Text("f_t %.4g Hz (ln f +/- %.2g)",item.frequency_Hz[c],item.ln_frequency_standard_error[c]);
                    else ImGui::Text("f_t %.4g Hz (no SE)",item.frequency_Hz[c]);
                }
                ImGui::TableNextColumn();ImGui::TextWrapped("%s",item.reason.c_str());
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        if(ImGui::Button("Select all ready")){ui.checked.clear();for(std::size_t i=0;i<run.items.size();++i)if(run.items[i].status==BatchItemStatus::Ready)ui.checked.insert(i);}
        ImGui::SameLine();
        if(ImGui::Button("Clear selection"))ui.checked.clear();
        ImGui::BeginDisabled(ui.checked.empty() || state->activeJob!=0 || state->analysisDraft.has_value());
        if(ImGui::Button("Preview selected results (one Undo step)")){
            const auto r=state->DraftBatch(std::vector<std::size_t>(ui.checked.begin(),ui.checked.end()));if(!r)state->status=r.Error().technicalDetails;
        }
        ImGui::EndDisabled();
        if(state->analysisDraft.has_value())ImGui::TextDisabled("Accept or discard the current preview below first.");
    }
    ImGui::PopID();
}
}
