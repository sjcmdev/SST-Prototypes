#include "Core/dspch.hpp"
#include "Presentation/CapLabPrototypePanel.hpp"
#include "Domain/CapLabBranchTracking.hpp"
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <imgui.h>
#include <cstdio>

// Ranking 5 UI: Arrhenius branches over temperature from the accepted AS Gaussian components. Everything is a proposal;
// the owner names and approves each branch (one Undo step); outliers are proposed, never removed; no defect is assigned.
namespace SST::Prototypes::CapLab {
void CapLabPrototypePanel::RenderBranches() {
    namespace w=sst::ui::widgets;
    if(!ImGui::CollapsingHeader("Arrhenius branch tracking (proposal, provisional thresholds)")) return;
    ImGui::PushID("BranchTracking");
    auto& doc=state->Document();
    auto& p=doc.project;
    struct Ui {std::optional<BranchProposal> proposal; std::uint64_t project=0,revision=0; BranchSettings settings; std::vector<char> outliers; char name[8][96]{}; double seedT=200,seedF=1000;};
    static Ui ui;
    if(ui.project!=state->workspace.active){ui=Ui{};ui.project=state->workspace.active;}
    ImGui::TextWrapped("Follows f_t(T) of the AS Gaussian components over temperature (each with its ln f standard error). Nothing is assigned to a defect and no point is disabled; you approve every branch.");
    w::Double("Gate [sigma] (provisional)",&ui.settings.gate_sigma,.1f,"%.3g","Step accepted within this many combined sigmas of the running line. Not calibrated.");
    w::Double("Sigma floor [ln f] (provisional)",&ui.settings.sigma_floor_ln_f,.01f,"%.3g","Unmodelled scatter added to each point.");
    w::Double("Max first-step Ea [eV] (provisional)",&ui.settings.max_activation_energy_eV,.05f,"%.3g");
    w::Double("Outlier [sigma] (provisional)",&ui.settings.outlier_sigma,.1f,"%.3g","Leave-one-out standardised residual flagged as a proposed outlier.");
    w::Int("Minimum points (provisional)",&ui.settings.min_points,1,2,50);
    w::Double("Seed T [K]",&ui.seedT,1.f,"%.4g"); w::Double("Seed f [Hz]",&ui.seedF,10.f,"%.4g");
    if(ImGui::Button("Add seed")) ui.settings.seeds.emplace_back(ui.seedT,ui.seedF);
    ImGui::SameLine(); if(ImGui::Button("Clear seeds")) ui.settings.seeds.clear();
    ImGui::SameLine(); ImGui::Text("%zu seed(s); without seeds the strongest components start the branches",ui.settings.seeds.size());
    const auto points=CollectBranchPoints(p.analyses,doc.selectedSample);
    ImGui::Text("Components available: %zu",points.size());
    if(ImGui::Button("Track branches")) {ui.proposal=TrackArrheniusBranches(points,ui.settings);ui.revision=doc.revision;ui.outliers.assign(8,0);}
    if(!ui.proposal){ImGui::PopID();return;}
    if(ui.revision!=doc.revision) ImGui::TextColored(ImVec4(.95f,.75f,.2f,1),"The project changed after tracking; track again before approving.");
    for(const auto& warning:ui.proposal->warnings) ImGui::TextColored(ImVec4(.95f,.75f,.2f,1),"%s",warning.c_str());
    ImGui::Text("%zu branch(es), %zu unassigned component(s), %d temperature layers",ui.proposal->branches.size(),ui.proposal->unassigned.size(),ui.proposal->layers);
    for(const auto& branch:ui.proposal->branches) {
        const auto i=static_cast<std::size_t>(branch.index)%8;
        ImGui::PushID(branch.index);
        char title[160];
        if(branch.fit) std::snprintf(title,sizeof title,"Branch %d [%s]: Ea = %.4g eV%s, %zu points",branch.index,BranchStatusName(branch.status),branch.fit->E_a_eV,branch.fit->weighted?" (weighted)":" (unweighted)",branch.points.size());
        else std::snprintf(title,sizeof title,"Branch %d [%s]: %zu points",branch.index,BranchStatusName(branch.status),branch.points.size());
        if(ImGui::TreeNodeEx(title,ImGuiTreeNodeFlags_DefaultOpen)) {
            if(branch.fit && branch.fit->E_a_standard_error_eV) ImGui::Text("Ea standard error %.3g eV, dof %d",*branch.fit->E_a_standard_error_eV,branch.fit->dof);
            else if(branch.fit) ImGui::TextDisabled("Ea standard error unavailable (dof %d)",branch.fit->dof);
            if(branch.fit_without_outliers) ImGui::Text("Without proposed outliers: Ea = %.4g eV",branch.fit_without_outliers->E_a_eV);
            for(const auto& n:branch.notes) ImGui::TextDisabled("%s",n.c_str());
            if(ImGui::BeginTable("pts",5,ImGuiTableFlags_Borders|ImGuiTableFlags_SizingFixedFit)) {
                ImGui::TableSetupColumn("T [K]");ImGui::TableSetupColumn("f_t [Hz]");ImGui::TableSetupColumn("SE ln f");ImGui::TableSetupColumn("LOO [sigma]");ImGui::TableSetupColumn("Flag");ImGui::TableHeadersRow();
                for(const auto& info:branch.points) {
                    ImGui::TableNextRow();ImGui::TableNextColumn();ImGui::Text("%.1f",info.point.temperature_K);
                    ImGui::TableNextColumn();ImGui::Text("%.4g",info.point.frequency_Hz);
                    ImGui::TableNextColumn();ImGui::Text(std::isfinite(info.point.ln_f_standard_error)?"%.3g":"n/a",info.point.ln_f_standard_error);
                    ImGui::TableNextColumn();ImGui::Text(std::isfinite(info.loo_standardised)?"%.2f":"n/a",info.loo_standardised);
                    ImGui::TableNextColumn();ImGui::TextUnformatted(info.proposed_outlier?"proposed outlier":info.ambiguous?"ambiguous":"");
                }
                ImGui::EndTable();
            }
            bool include=ui.outliers[i]!=0;
            if(w::Checkbox("Keep proposed outliers enabled",&include,"Off: outliers are added to the defect disabled (never dropped).")) ui.outliers[i]=include?1:0;
            w::Text("Name of the approved defect",ui.name[i],sizeof ui.name[i]);
            const bool stale=ui.revision!=doc.revision;
            if(stale) ImGui::BeginDisabled();
            if(ImGui::Button("Approve branch as defect (one Undo step)")) {
                CommandContext context;
                context.Set("branch_approval",MakeBranchApproval(branch,doc.selectedSample,ui.name[i],include));
                (void)commands->Execute(CommandID{"caplab.approve_branch"},std::move(context));
            }
            if(stale) ImGui::EndDisabled();
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    ImGui::PopID();
}
}
