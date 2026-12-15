#include "Core/dspch.hpp"
#include "Presentation/CapLabPrototypePanel.hpp"
#include "Presentation/SelectionLabel.hpp"
#include "Domain/CapLabWalterLink.hpp"
#include "Domain/CapLabWalterAuto.hpp"
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <sst/physics/materials.hpp>
#include <cstdlib>
#include <cstdio>
namespace SST::Prototypes::CapLab {
void CapLabPrototypePanel::RenderWalter() {
    if (const auto gallery = std::getenv("SST_CAPLAB_GALLERY_SECTION"))
        ImGui::SetNextItemOpen(std::string_view(gallery) == "Walter", ImGuiCond_Once);
    if (!ImGui::CollapsingHeader("Walter apparent DOS / integration")) return;
    ImGui::PushID("Walter");
    auto &p=state->Document().project;
    auto &sample=state->Document().selectedSample;
    // Analysis values are saved in the project (panelDefaults.walter); the chosen fits, selection and last auto run are view state.
    auto &w=p.panelDefaults.walter;
    auto &cv=panelView.walterCv, &arrhenius=panelView.walterArrhenius, &dlcp=panelView.walterDlcp, &xdMeasurement=panelView.walterXdMeasurement, &previousSample=panelView.walterPreviousSample;
    auto &selected=panelView.walterSelected;
    auto &selectionProject=panelView.walterSelectionProject;
    if (selectionProject != state->workspace.active) { selectionProject=state->workspace.active; cv=arrhenius=dlcp=xdMeasurement=0; selected.clear(); }
    if (previousSample!=sample) {previousSample=sample; selected.clear(); cv=arrhenius=dlcp=xdMeasurement=0;}
    auto &model=w.model, &source=w.source, &policy=w.policy;
    auto &vb=w.vb, &ef=w.ef, &prefactor=w.prefactor, &width=w.width, &bias=w.bias;
    auto &tlo=w.tlo, &thi=w.thi, &flo=w.flo, &fhi=w.fhi, &elo=w.elo, &ehi=w.ehi, &ilo=w.ilo, &ihi=w.ihi;
    auto &provenance=w.provenance, &emissionSource=w.emissionSource, &description=w.description;
    if (sst::ui::widgets::BeginCombo("Sample", std::to_string(sample).c_str())) {
        for (const auto &s : p.samples) if (ImGui::Selectable(s.name.c_str(),s.id==sample)) {SelectObject("sample",s.id); selected.clear(); cv=arrhenius=dlcp=xdMeasurement=0;}
        sst::ui::widgets::EndCombo();
    }
    sst::ui::widgets::Combo("Model", &model, "Walter1996-linear-field\0ProPho-compat\0");
    Json options{{"type","Walter"},{"model",model ? "ProPho-compat" : "Walter1996-linear-field"}};
    for (const auto &m : p.measurements) if (m.sample_id==sample && m.metadata.kind=="FrequencySweep") {
        const auto id=m.id; bool enabled=selected.contains(id);
        const std::string label=std::to_string(id)+" @ "+PhysicalText(m.metadata.temperature_K)+" K";
        if (sst::ui::widgets::Checkbox(label.c_str(), &enabled)) {if (enabled) selected.insert(id); else selected.erase(id);}
    }
    for (const auto &m : p.sweeps) if (m.sample_id==sample) {
        bool enabled=selected.contains(m.id);
        if (sst::ui::widgets::Checkbox((std::to_string(m.id)+" @ AS").c_str(), &enabled)) {if (enabled) selected.insert(m.id); else selected.erase(m.id);}
    }
    if (!selected.empty() && ImGui::TreeNodeEx("Link approved sources (provisional rules)", ImGuiTreeNodeFlags_DefaultOpen)) {
        const std::vector<pl::Id> ids(selected.begin(),selected.end());
        const auto proposal=ProposeWalterLinks(p,ids);
        ImGui::TextWrapped("A source is compatible when sample, treatment, illumination and temperature (+-2 K, provisional) match. Several usable sources: you choose. Nothing is picked silently.");
        static const WalterLinkRole roles[]={WalterLinkRole::CVFit,WalterLinkRole::ArrheniusFit,WalterLinkRole::DLCPFit,WalterLinkRole::WidthMeasurement};
        for (const auto role:roles) {
            const auto list=proposal.For(role);
            if (list.empty()) continue;
            ImGui::PushID(static_cast<int>(role));
            ImGui::TextUnformatted(WalterLinkRoleName(role));
            if (const auto it=proposal.proposed.find(role); it!=proposal.proposed.end() && it->second) {
                ImGui::SameLine(); ImGui::TextColored(ImVec4(.35f,.8f,.4f,1),"proposed: %llu",static_cast<unsigned long long>(*it->second));
                ImGui::SameLine();
                if (ImGui::SmallButton("Use proposed")) {auto& t=role==WalterLinkRole::CVFit?cv:role==WalterLinkRole::ArrheniusFit?arrhenius:role==WalterLinkRole::DLCPFit?dlcp:xdMeasurement; t=*it->second;}
            } else if (const auto nc=proposal.needs_choice.find(role); nc!=proposal.needs_choice.end() && nc->second) {
                ImGui::SameLine(); ImGui::TextColored(ImVec4(.95f,.75f,.2f,1),"choose one");
            }
            for (const auto* c:list) {
                ImGui::PushID(static_cast<int>(c->id));
                auto& target=role==WalterLinkRole::CVFit?cv:role==WalterLinkRole::ArrheniusFit?arrhenius:role==WalterLinkRole::DLCPFit?dlcp:xdMeasurement;
                const bool usable=c->fit!=WalterLinkFit::Incompatible;
                if (!usable) ImGui::BeginDisabled();
                if (ImGui::RadioButton("##pick",target==c->id)) target=c->id;
                if (!usable) ImGui::EndDisabled();
                ImGui::SameLine(); ImGui::Text("%s [%s]",c->label.c_str(),WalterLinkFitName(c->fit));
                for (const auto& r:c->reasons) {ImGui::Indent(); ImGui::TextDisabled("%s",r.c_str()); ImGui::Unindent();}
                ImGui::PopID();
            }
            ImGui::PopID();
        }
        ImGui::TreePop();
    }
    auto chooseFit=[&](const char *label, const char *type, pl::Id &value) {
        if (sst::ui::widgets::BeginCombo(label, value ? std::to_string(value).c_str() : "Manual")) {
            if (ImGui::Selectable("Manual",value==0)) value=0;
            for (const auto &a : p.analyses) if (a.type==type && a.status=="valid") {
                const auto sid=a.contains("sample_id") ? a.sample_id : a.inputs.at(0).sample_id;
                if (sid==sample && ImGui::Selectable(std::to_string(a.id).c_str(),a.id==value)) value=a.id;
            }
            sst::ui::widgets::EndCombo();
        }
    };
    chooseFit("CV fit", "CV",cv);
    if (cv) options["cv_fit_id"]=cv;
    else {sst::ui::widgets::Double("V_b (V)", &vb, .01f, "%.6g"); sst::ui::widgets::Double("E_F infinity (eV)", &ef, .01f, "%.6g"); options["V_b_V"]=vb; options["E_F_eV"]=ef;}
    if (!model) chooseFit("Arrhenius / defect fit", "Arrhenius",arrhenius);
    if (!model && arrhenius) options["arrhenius_fit_id"]=arrhenius;
    else {sst::ui::widgets::LogValue(model ? "B (s^-1)" : "zeta (s^-1 K^-2)", &prefactor); options[model ? "B_s_1" : "zeta_s_1_K_2"]=prefactor;}
    sst::ui::widgets::Text("Parameter source", &provenance); options["parameter_source"]=provenance;
    if (model) {sst::ui::widgets::Text("B source (required)", &emissionSource); options["emission_source"]=emissionSource;}
    sst::ui::widgets::Combo("x_d source", &source, "CV at AS bias\0DLCP at V=0\0Manual\0");
    sst::ui::widgets::Combo("Missing point policy", &policy, "Block\0Linear interpolation\0Nearest point (warning)\0");
    options["xd_source"]=source==0 ? "CV" : source==1 ? "DLCP" : "manual";
    options["xd_policy"]=policy==0 ? "block" : policy==1 ? "linear" : "nearest";
    if (source==1) {
        chooseFit("Raw DLCP width fit", "DLCPPolynomial",dlcp);
        if (dlcp) options["dlcp_fit_id"]=dlcp;
    }
    if (source==2) {
        sst::ui::widgets::Double("x_d (um)", &width, .01f, "%.6g"); sst::ui::widgets::Text("x_d description", &description);
        options["xd_manual_m"]=width*1e-6; options["xd_description"]=description;
    } else {
        if (sst::ui::widgets::BeginCombo("Width measurement", std::to_string(xdMeasurement).c_str())) {
            for (const auto &m : p.measurements) if (m.sample_id==sample && m.metadata.kind!="FrequencySweep")
                if (ImGui::Selectable(std::to_string(m.id).c_str(),m.id==xdMeasurement)) xdMeasurement=m.id;
            sst::ui::widgets::EndCombo();
        }
        if (xdMeasurement) options["xd_measurement_id"]=xdMeasurement;
        if (source==0) {
            sst::ui::widgets::Double("Confirmed AS bias (V)", &bias, .01f, "%.6g"); options["as_bias_V"]=bias;
            auto &material=w.material;
            std::vector<std::string> names{"ProPho-compat"};
            const sst::physics::MaterialLibrary library;
            for (const auto &m : library.list()) if (m.eps_r) names.push_back(m.name);
            int mat=-1;
            for (std::size_t i=0;i<names.size();++i) if (names[i]==material) mat=int(i);
            if (sst::ui::widgets::BeginCombo("Width material", mat<0 ? "Select material" : names.at(mat).c_str())) {
                for (std::size_t i=0;i<names.size();++i) if (ImGui::Selectable(names[i].c_str(),mat==int(i))) {mat=int(i); material=names[i];}
                sst::ui::widgets::EndCombo();
            }
            if (mat>=0) options["material"]=names.at(mat);
        }
    }
    sst::ui::widgets::Double("Minimum T (K)", &tlo, .01f, "%.6g"); sst::ui::widgets::Double("Maximum T (K)", &thi, .01f, "%.6g");
    sst::ui::widgets::LogValue("Minimum f (Hz)", &flo); sst::ui::widgets::LogValue("Maximum f (Hz)", &fhi);
    sst::ui::widgets::Double("Minimum E (eV)", &elo, .01f, "%.6g"); sst::ui::widgets::Double("Maximum E (eV)", &ehi, .01f, "%.6g");
    sst::ui::widgets::Double("Integral minimum E (eV)", &ilo, .01f, "%.6g"); sst::ui::widgets::Double("Integral maximum E (eV)", &ihi, .01f, "%.6g");
    options["temperature_range_K"]={tlo,thi}; options["frequency_range_Hz"]={flo,fhi};
    options["energy_range_eV"]={elo,ehi}; options["integration_range_eV"]={ilo,ihi}; options["measurement_ids"]=selected;
    const bool calculate=ImGui::Button("Preview Walter");
    if (!selected.empty() && ImGui::TreeNodeEx("Walter Auto: shared smoothing and uncertainty bands (provisional)", ImGuiTreeNodeFlags_DefaultOpen)) {
        auto &smooth=w.smooth;
        auto &window=w.window, &degree=w.degree, &realizations=w.realizations;
        auto &autoResult=panelView.walterAutoResult;
        auto &autoRevision=panelView.walterAutoRevision;
        auto &autoError=panelView.walterAutoError;
        ImGui::TextWrapped("Uses the AS smoothing (Savitzky-Golay on C) and propagates the capacitance noise (sigma_C from second differences) into a 1-sigma band per point. V_b, E_F and the emission prefactor are taken as exact: their uncertainty is not in the band. Thresholds are provisional.");
        sst::ui::widgets::Checkbox("Savitzky-Golay smoothing (as in AS)", &smooth);
        sst::ui::widgets::Int("Smoothing window (odd)", &window, 2.f, 3, 101); sst::ui::widgets::Int("Smoothing degree", &degree, 1.f, 0, 8);
        sst::ui::widgets::Int("Noise realisations (provisional)", &realizations, 8.f, 8, 512);
        if (ImGui::Button("Run Walter Auto")) {
            try {
                AnalysisSettings typed; auto json=options; ReadRecordField(json,typed);
                typed.source_analyses.clear(); typed.include("source_analyses");
                for (const auto id : {cv,arrhenius,dlcp}) if (id) for (const auto &a : p.analyses) if (a.id==id && a.status=="valid") typed.source_analyses.push_back(a);
                std::vector<AnalysisMeasurementData> inputs; for (const auto id : selected) inputs.push_back(AnalysisMeasurement(p,id));
                AnalysisMeasurementData xd; if (xdMeasurement) xd=AnalysisMeasurement(p,xdMeasurement);
                else for (const auto &a : typed.source_analyses) if (a.type=="CV" && !a.inputs.empty()) xd=AnalysisMeasurement(p,a.inputs.front().id);
                WalterAutoSettings autoSettings; autoSettings.realizations=realizations;
                if (smooth) {autoSettings.smoothing.method="Savitzky-Golay"; autoSettings.smoothing.window=window; autoSettings.smoothing.degree=degree;} else autoSettings.smoothing.method="none";
                JobContext context({}, {}, {}, {}, []{return false;});
                autoResult=RunWalterAuto(inputs.front(),typed,xd,inputs,autoSettings,context); autoRevision=state->Document().revision; autoError.clear();
            } catch (const std::exception &e) {autoResult.reset(); autoError=e.what();}
        }
        if (!autoError.empty()) ImGui::TextColored(ImVec4(.9f,.4f,.35f,1),"%s",autoError.c_str());
        if (autoResult) {
            if (autoRevision!=state->Document().revision) ImGui::TextColored(ImVec4(.95f,.75f,.2f,1),"The project changed after this run; run Walter Auto again.");
            if (ImGui::BeginTable("walterAuto",5,ImGuiTableFlags_Borders|ImGuiTableFlags_SizingFixedFit)) {
                ImGui::TableSetupColumn("T [K]"); ImGui::TableSetupColumn("sigma_C [F]"); ImGui::TableSetupColumn("Points with band"); ImGui::TableSetupColumn("Unstable"); ImGui::TableSetupColumn("Proposed window [eV]"); ImGui::TableHeadersRow();
                for (std::size_t i=0;i<autoResult->bands.size();++i) {
                    const auto &b=autoResult->bands[i]; const auto &w=autoResult->windows.at(i); int with=0; for (double v : b.lower) with+=std::isfinite(v);
                    ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::Text("%.1f",b.temperature_K); ImGui::TableNextColumn(); ImGui::Text("%.3g",b.sigma_C_F);
                    ImGui::TableNextColumn(); ImGui::Text("%d / %zu",with,b.lower.size()); ImGui::TableNextColumn(); ImGui::Text("%d",b.unstable_points);
                    ImGui::TableNextColumn(); if (w.found) ImGui::Text("%.3f .. %.3f%s",w.lo_eV,w.hi_eV,w.partial?" (partial)":""); else ImGui::TextDisabled("none");
                }
                ImGui::EndTable();
            }
            for (const auto &w : autoResult->warnings) ImGui::TextColored(ImVec4(.95f,.75f,.2f,1),"%s",w.c_str());
            if (!autoResult->windows.empty() && autoResult->windows.front().found && ImGui::Button("Use proposed integration window (first spectrum)")) {ilo=autoResult->windows.front().lo_eV; ihi=autoResult->windows.front().hi_eV;}
        }
        ImGui::TreePop();
    }
    if (!selected.empty()) PreviewAfterEdit(options,calculate);
    for (const auto &h : p.historical) if (h.sample_id==sample) {
        if (ImGui::Button(("Integrate saved ProPho slice##"+std::to_string(h.sample_id)).c_str())) {
            state->analysisOptions={{"type","WalterSaved"},{"sample_id",h.sample_id}};
            (void)commands->Execute(CommandID{"caplab.analyze"});
        }
    }
    ImGui::TextWrapped("ProPho compatibility: saved W1-W3 integrals only. Full historical spectrum reconstruction unsupported.");
    for (const auto &a : p.analyses) if ((a.type=="Walter" || a.type=="WalterSaved") && AnalysisSample(a)==sample) {
        ImGui::PushID(std::to_string(a.id).c_str());
        if (ImGui::TreeNode((a.model+" / "+a.status).c_str())) {
            ImGui::TextWrapped("CL-04: apparent DOS under the selected emission and field model.");
            ImGui::TextWrapped("W1-W3 check saved-slice integrals only. Full historical spectra and parabolic-field reconstruction are unsupported.");
            for (const auto &s : a.spectra) ImGui::TextWrapped("Integrated apparent DOS: %s cm^-3; %s",PhysicalText(s.integral.density_cm3).c_str(),s.integral.semantics.c_str());
            for (const auto &g : a.graphs) if (ImGui::Button(("Show spectrum##"+std::to_string(g)).c_str())) {p.graph=g; state->view={}; state->Document().Changed();}
            if (ImGui::TreeNode("Parameters / invalid points / provenance")) {auto detail=RecordFieldJson(a); detail.erase("settings"); detail.erase("historical"); ImGui::TextWrapped("%s",detail.dump(2).c_str()); ImGui::TreePop();}
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    ImGui::PopID();
}
}
