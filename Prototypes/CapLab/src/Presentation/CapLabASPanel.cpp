#include "Core/dspch.hpp"
#include "Presentation/CapLabPrototypePanel.hpp"
#include "Presentation/SelectionLabel.hpp"
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <sst/physics/materials.hpp>
#include <cstdlib>
#include <cstdio>
#include <cmath>
namespace SST::Prototypes::CapLab {
void CapLabPrototypePanel::RenderAS() {
    if (!ImGui::CollapsingHeader("AS / defects / Arrhenius",ImGuiTreeNodeFlags_DefaultOpen)) return;
    auto &p=state->Document().project;
    auto &sample=state->Document().selectedSample;
    auto &measurement=state->Document().selectedMeasurement;
    // Analysis values are saved in the project (panelDefaults.as); buffers and drafts are view state (panelView).
    auto &as=p.panelDefaults.as;
    auto &name=panelView.defectName;
    auto &provenance=panelView.pointProvenance;
    auto &addFrequency=panelView.addFrequency;
    if (panelView.asSelectionProject != state->workspace.active) { panelView.asSelectionProject=state->workspace.active; state->pendingCandidate=nullptr; }
    auto &manualT=as.manualT, &manualF=as.manualF, &gamma=as.gamma;
    auto &gammaSource=as.gammaSource;
    auto &useGamma=as.useGamma;
    auto &smoothing=as.smoothing, &compare=as.compare, &compat=as.compat;
    auto &window=as.window, &degree=as.degree;
    // AS automation (experimental): peak quality gate and multi-Gaussian fit of the spectrum.
    auto &peakFilter=as.peakFilter, &gaussFit=as.gaussFit, &gaussBaseline=as.gaussBaseline, &manualMode=as.manualMode;
    auto &peakSettings=as.peakSettings;
    auto &maxComponents=as.maxComponents, &spectrumChoice=as.spectrumChoice;
    auto &manualFrequencies=as.manualFrequencies;
    auto edit=[&](Json value) {
        CommandContext context; context.Set("edit",std::move(value));
        (void)commands->Execute(CommandID{"caplab.defect"},std::move(context));
    };
    if (sst::ui::widgets::BeginCombo("AS sample", SelectionLabel(p,sample).c_str())) {
        for (const auto &s : p.samples) if (ImGui::Selectable((SelectionLabel(p,s.id)+"##"+std::to_string(s.id)).c_str(),sample==s.id)) {SelectObject("sample",s.id); selectedDefect=0; state->pendingCandidate=nullptr;}
        sst::ui::widgets::EndCombo();
    }
    sst::ui::widgets::Text("Defect name", name, sizeof(name));
    if (ImGui::Button("Create defect")) {edit({{"action","create"},{"sample_id",sample},{"name",name}}); return;}
    if (sst::ui::widgets::BeginCombo("AS measurement", SelectionLabel(p,measurement).c_str())) {
        for (const auto &m : p.measurements) if (m.sample_id==sample && m.metadata.kind=="FrequencySweep") {
            const auto id=m.id;
            if (ImGui::Selectable((SelectionLabel(p,id)+"##"+std::to_string(id)).c_str(),measurement==id)) SelectObject("measurement",id);
        }
        for (const auto &m : p.sweeps) if (m.sample_id==sample)
            if (ImGui::Selectable((SelectionLabel(p,m.id)+"##"+std::to_string(m.id)).c_str(),measurement==m.id)) SelectObject("measurement",m.id);
        sst::ui::widgets::EndCombo();
    }
    sst::ui::widgets::Checkbox("Savitzky-Golay smoothing", &smoothing);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Sample index; derivative uses ln f.");
    if (smoothing) {sst::ui::widgets::Int("Smoothing window (odd)", &window); sst::ui::widgets::Int("Smoothing degree", &degree);}
    sst::ui::widgets::Checkbox("Peak quality filter (noise, prominence, width, persistence)", &peakFilter);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Candidates are accepted only above the noise floor, wide enough and stable under light smoothing. Rejected peaks stay listed with the reason. Thresholds are experimental.");
    if (peakFilter) {
        sst::ui::widgets::Double("Minimum prominence / noise [1]", &peakSettings.min_snr, .1f, "%.4g");
        sst::ui::widgets::Double("Minimum width (decades of f)", &peakSettings.min_width_decades, .01f, "%.4g");
        sst::ui::widgets::Double("Minimum persistence under smoothing [0..1]", &peakSettings.min_persistence, .05f, "%.3g");
        sst::ui::widgets::Int("Maximum accepted peaks", &peakSettings.max_peaks);
    }
    sst::ui::widgets::Checkbox("Gaussian fit of the AS spectrum (components chosen by BIC)", &gaussFit);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Fits a sum of Gaussians to the spectrum against ln f. f_t of each component with its standard error goes to the candidate list; Arrhenius then weights points by it. No defect is assigned automatically.");
    if (gaussFit) {
        sst::ui::widgets::Combo("Spectrum", &spectrumChoice, "-dC/dln f\0G/omega\0");
        sst::ui::widgets::Int("Maximum components", &maxComponents, 1, 1, 8);
        sst::ui::widgets::Checkbox("Constant baseline", &gaussBaseline);
        if (manualMode) {
            ImGui::TextWrapped("Manual component list: %zu components.", manualFrequencies.size());
            if (ImGui::Button("Back to automatic (BIC)")) {manualMode=false; manualFrequencies.clear();}
        }
        sst::ui::widgets::LogValue("Add component at f (Hz)", &addFrequency);
        ImGui::SameLine();
        if (ImGui::Button("Add component")) {manualFrequencies.push_back(addFrequency); manualMode=true;}
    }
    const bool calculate=ImGui::Button("Preview AS derivative / candidates");
    if (measurement && AnalysisMeasurement(p,measurement).metadata.kind=="FrequencySweep" && (state->Document().selectionKind!="defect" || calculate)) {
        Json asOptions{{"type","AS"},{"measurement_id",measurement},
            {"smoothing",smoothing ? Json{{"method","Savitzky-Golay"},{"window",window},{"degree",degree}} : Json{{"method","none"}}}};
        if (peakFilter || gaussFit) asOptions["peak_detection"]={{"min_snr",peakSettings.min_snr},{"min_width_decades",peakSettings.min_width_decades},
            {"min_persistence",peakSettings.min_persistence},{"max_peaks",peakSettings.max_peaks}};
        if (gaussFit) asOptions["gaussian_fit"]={{"spectrum",spectrumChoice?"G/omega":"-dC/dlnf"},{"max_components",maxComponents},{"baseline",gaussBaseline},
            {"component_frequencies_Hz",manualMode ? Json(manualFrequencies) : Json::array()}};
        PreviewAfterEdit(asOptions,calculate);
    }
    // Draft (preview) components: remove one to switch to a manual list; BIC values show why the count was chosen.
    if (gaussFit && state->analysisDraft && !state->analysisDraft->analyses.empty() && state->analysisDraft->analyses.back().type=="AS" && state->analysisDraft->analyses.back().gaussian_fit) {
        const auto &fit=*state->analysisDraft->analyses.back().gaussian_fit;
        ImGui::SeparatorText("Gaussian components (preview)");
        ImGui::TextWrapped("%s: %d component(s) by %s; rss %.4g F^2, dof %d, noise %.4g F; covariance %s.",fit.status.c_str(),fit.components_selected,fit.selection.c_str(),fit.rss,fit.dof,fit.noise_sigma,fit.covariance_status.c_str());
        std::string bic="BIC by count:";
        for (std::size_t k=0;k<fit.bic_by_count.size();++k) bic+=std::isfinite(fit.bic_by_count[k]) ? " "+std::to_string(k+1)+": "+std::to_string(fit.bic_by_count[k]).substr(0,8) : " "+std::to_string(k+1)+": n/a";
        ImGui::TextWrapped("%s",bic.c_str());
        for (std::size_t c=0;c<fit.components.size();++c) {
            const auto &comp=fit.components[c]; ImGui::PushID(static_cast<int>(c));
            ImGui::TextWrapped("%zu: f_t = %s Hz, FWHM %.3g decades, amplitude %.4g F",c+1,WithStandardError(comp.frequency_Hz,comp.frequency_standard_error_Hz).c_str(),comp.fwhm_decades,comp.amplitude_F);
            ImGui::SameLine();
            if (ImGui::Button("Remove component")) {
                manualFrequencies.clear();
                for (std::size_t o=0;o<fit.components.size();++o) if (o!=c) manualFrequencies.push_back(fit.components[o].frequency_Hz);
                manualMode=!manualFrequencies.empty(); ImGui::PopID(); return;
            }
            ImGui::PopID();
        }
        for (const auto &note : fit.notes) ImGui::TextWrapped("%s",note.c_str());
        if (!manualMode && ImGui::Button("Freeze components as manual list")) {
            manualFrequencies.clear(); for (const auto &comp : fit.components) manualFrequencies.push_back(comp.frequency_Hz); manualMode=true;
        }
    }
    if (sst::ui::widgets::BeginCombo("Active defect", SelectionLabel(p,selectedDefect,"no defects yet").c_str())) {
        for (const auto &d : p.defects) if (d.sample_id==sample)
            if (ImGui::Selectable((SelectionLabel(p,d.id)+"##"+std::to_string(d.id)).c_str(),d.id==selectedDefect)) {selectedDefect=d.id; SelectObject("defect",selectedDefect);}
        sst::ui::widgets::EndCombo();
    }
    if (selectedDefect) {
        if (ImGui::Button("Rename defect")) {edit({{"action","rename"},{"defect_id",selectedDefect},{"name",name}}); return;}
        ImGui::SameLine();
        if (ImGui::Button("Delete defect")) {edit({{"action","delete"},{"defect_id",selectedDefect}}); selectedDefect=0; return;}
        sst::ui::widgets::Double("Manual T (K)", &manualT, .01f, "%.6g"); sst::ui::widgets::LogValue("Manual f (Hz)", &manualF);
        sst::ui::widgets::Text("Point provenance", provenance, sizeof(provenance));
        if (ImGui::Button("Add manual point")) {
            edit({{"action","add"},{"defect_id",selectedDefect},{"point",{{"measurement_id",nullptr},{"row_id",nullptr},
                {"temperature_K",manualT},{"frequency_Hz",manualF},{"provenance",provenance}}}}); return;
        }
        if (!state->pendingCandidate.is_null()) {
            ImGui::Text("Candidate: T=%s K, f=%s Hz",state->pendingCandidate.at("temperature_K").dump().c_str(),state->pendingCandidate.at("frequency_Hz").dump().c_str());
            if (ImGui::Button("Assign candidate to active defect")) {
                edit({{"action","add"},{"defect_id",selectedDefect},{"point",state->pendingCandidate}}); state->pendingCandidate=nullptr; return;
            }
        }
        // Edits replace the document; return immediately to avoid invalidating iterators.
        for (const auto &d : p.defects) if (d.id==selectedDefect) for (const auto &point : d.points) {
            const auto id=point.id; ImGui::PushID(static_cast<int>(id));
            bool enabled=point.enabled;
            if (point.contains("moved_from")) ImGui::TextWrapped("Measurement moved; point disabled. Original IDs: %s",RecordFieldJson(point.moved_from).dump().c_str());
            if (sst::ui::widgets::Checkbox("Enabled", &enabled)) {edit({{"action","enable"},{"defect_id",selectedDefect},{"point_id",id},{"enabled",enabled}}); ImGui::PopID(); return;}
            ImGui::Text("%s K / %s Hz",PhysicalText(point.temperature_K).c_str(),PhysicalText(point.frequency_Hz).c_str());
            ImGui::SameLine(); if (ImGui::Button("Remove")) {edit({{"action","remove"},{"defect_id",selectedDefect},{"point_id",id}}); ImGui::PopID(); return;}
            ImGui::PopID();
        }
        sst::ui::widgets::Checkbox("Compare both Arrhenius models", &compare);
        if (!compare) sst::ui::widgets::Checkbox("Use ProPho-compat ln(f)", &compat);
        sst::ui::widgets::Checkbox("Explicit gamma for default-model sigma", &useGamma);
        if (useGamma) {
            sst::ui::widgets::LogValue("gamma (cm^-2 s^-1 K^-2)", &gamma);
            sst::ui::widgets::Text("gamma source", &gammaSource);
        }
        Json settings{{"type","Arrhenius"},{"defect_id",selectedDefect},
            {"models",compare ? Json{"omega-T2","ProPho-compat"} : Json{compat ? "ProPho-compat" : "omega-T2"}}};
        if (useGamma) {settings["gamma_cm_2_s_K_2"]=gamma; settings["gamma_source"]=gammaSource;}
        const bool calculateArrhenius=ImGui::Button("Preview Arrhenius");
        if (state->Document().selectionKind=="defect" || calculateArrhenius) PreviewAfterEdit(settings,calculateArrhenius);

    }
    ImGui::TextWrapped("Candidates require approval. Select a candidate below or Ctrl+click its marker on the D-f graph (screen distance, 10 px). Default fit uses omega=2*pi*f; sigma needs explicit gamma. ProPho-compat uses Ncv=2e18 cm^-3 and vth=1e7 cm/s.");
    for (const auto &a : p.analyses) if ((a.type=="AS" || a.type=="Arrhenius") && AnalysisSample(a)==sample) {
        ImGui::PushID(static_cast<int>(a.id));
        if (ImGui::TreeNode((a.model+" / "+a.status).c_str())) {
            if (a.type=="AS") for (std::size_t ci=0;ci<a.candidates.size();++ci) {
                const auto &c=a.candidates[ci];
                ImGui::PushID(static_cast<int>(ci));
                std::string label=PhysicalText(c.temperature_K)+" K / "+std::to_string(c.frequency_Hz)+" Hz";
                if (c.ln_frequency_standard_error) label+=" (ln f +/- "+std::to_string(*c.ln_frequency_standard_error).substr(0,7)+")";
                if (c.snr) label+="; SNR "+std::to_string(*c.snr).substr(0,5);
                if (c.accepted && !*c.accepted) ImGui::TextDisabled("%s rejected: %s",label.c_str(),c.reason.value_or("").c_str());
                else if (a.status=="valid" && ImGui::Selectable(label.c_str())) {
                    state->pendingCandidate=RecordFieldJson(c); state->pendingCandidate["analysis_id"]=a.id;
                    for (const char *key : {"accepted","reason","snr","prominence_F","width_decades","persistence"}) state->pendingCandidate.erase(key);
                }
                ImGui::PopID();
            }
            if (a.gaussian_fit) {
                const auto &g=*a.gaussian_fit;
                ImGui::TextWrapped("Gaussian fit (%s): %d component(s) by %s; noise %.4g F; covariance %s.",g.spectrum.c_str(),g.components_selected,g.selection.c_str(),g.noise_sigma,g.covariance_status.c_str());
                for (const auto &comp : g.components) ImGui::TextWrapped("f_t = %s Hz; FWHM %.3g decades",WithStandardError(comp.frequency_Hz,comp.frequency_standard_error_Hz).c_str(),comp.fwhm_decades);
            }
            if (a.contains("fits")) for (const auto &fit : a.fits) {
                ImGui::TextWrapped("%s: Ea: %s eV; dof=%d",fit.model.c_str(),
                    WithStandardError(fit.E_a_eV,fit.E_a_standard_error_eV).c_str(),fit.dof);
                ImGui::TextWrapped("Prefactor: %s %s",WithStandardError(fit.prefactor,fit.prefactor_standard_error).c_str(),fit.prefactor_unit.c_str());
                ImGui::TextWrapped("Capture cross-section sigma: %s cm^2. SE is standard error from residual covariance.",PhysicalText(fit.sigma_cm2).c_str());
            }
            for (const auto &d : a.diagnostics) ImGui::TextWrapped("%s",AnalysisDiagnosticMessage(d).c_str());
            for (const auto &g : a.graphs) {
                auto id=g;
                if (ImGui::Button((p.engine->object(id).name+"##"+std::to_string(id)).c_str())) {p.graph=id; state->view={}; state->Document().Changed();}
            }
            if (ImGui::TreeNode("AS / fit details and provenance")) {auto detail=RecordFieldJson(a); detail.erase("inputs"); ImGui::TextWrapped("%s",detail.dump(2).c_str()); ImGui::TreePop();}
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
}
}

