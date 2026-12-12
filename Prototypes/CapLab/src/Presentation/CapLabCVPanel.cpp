#include "Core/dspch.hpp"
#include "Presentation/CapLabPrototypePanel.hpp"
#include "Presentation/SelectionLabel.hpp"
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <sst/physics/materials.hpp>
#include <cstdlib>
#include <cstdio>
namespace SST::Prototypes::CapLab {
namespace {
// Vint is the fitted intercept; Vbi only through the lab's named model, never a silent convention.
std::string VbiText(const AnalysisRecord& a) {
    if(a.V_b_V)return WithStandardError(a.V_b_V,a.V_b_standard_error_V)+" V ("+(a.settings.vbi_model=="kT/q"?"Vint + kT/q":"Vint, depletion approximation")+")";
    return a.settings.vbi_model.empty()?"choose model (lab setting)":"unavailable (needs measurement T)";
}
// One-click lab setting: which named model turns Vint into Vbi for every new CV result (saved in each result).
bool VbiModelCombo(std::string& model) {
    static constexpr std::pair<const char*,const char*> options[]={{"","Not chosen (Vbi: choose model)"},
        {"kT/q","Vbi = Vint + kT/q (Heath-Zabierowski, CVMeasurement.pdf p. 98-99)"},{"none","Vbi = Vint (no correction, depletion approximation)"}};
    const char* preview=options[0].second;for(const auto& [key,label]:options)if(model==key)preview=label;
    bool changed=false;
    if(sst::ui::widgets::BeginCombo("Vbi model (lab setting)",preview)) {
        for(const auto& [key,label]:options)if(ImGui::Selectable(label,model==key) && model!=key){model=key;changed=true;}
        sst::ui::widgets::EndCombo();
    }
    return changed;
}
}
void CapLabPrototypePanel::RenderAnalysis() {
    if (!ImGui::CollapsingHeader("CV / raw DLCP analysis",ImGuiTreeNodeFlags_DefaultOpen)) return;
    auto &p = state->Document().project;
    auto &selected=state->Document().selectedMeasurement;
    static pl::Id xdSelected = 0, maskMeasurement = 0;
    static std::set<pl::Id> masked;
    static std::uint64_t selectionProject = 0;
    if (selectionProject != state->workspace.active) { selectionProject=state->workspace.active; xdSelected=maskMeasurement=0; masked.clear(); }
    auto select = [&](const char *label, pl::Id &id, const char *empty = "none — select") {
        if (sst::ui::widgets::BeginCombo(label, SelectionLabel(p,id,empty).c_str())) {
            for (const auto &m : p.measurements) {
                const auto mid=m.id;
                const std::string title=SelectionLabel(p,mid)+"##"+std::to_string(mid);
                if (ImGui::Selectable(title.c_str(),id==mid)) {if (&id==&selected) SelectObject("measurement",mid); else id=mid;}
            }
            sst::ui::widgets::EndCombo();
        }
    };
    select("Measurement",selected);
    if (!selected) return;
    try {
        const auto m = AnalysisMeasurement(p,selected);
        static int type=0, degree=1, materialChoice=-1, band=0, source=0, policy=0;
        static double ampLo=0, ampHi=1, manual=1, bias=0, eps=0, ref=0;
        static char description[256]="", materialSource[256]="";
        if (maskMeasurement != selected) { masked.clear(); maskMeasurement=selected; }
        sst::ui::widgets::Combo("Analysis", &type, "CV\0Raw DLCP\0");
        if(!type){RenderCV(m);return;}
        Json options{{"measurement_id",selected},{"type","DLCPPolynomial"}};
        sst::ui::widgets::Combo("Polynomial degree", &degree, "1\0 2\0"); options["degree"]=degree+1;
        sst::ui::widgets::Double("Minimum peak amplitude (V)", &ampLo, .01f, "%.6g"); sst::ui::widgets::Double("Maximum peak amplitude (V)", &ampHi, .01f, "%.6g");
        options["range_amplitude_V"]={ampLo,ampHi};
        const sst::physics::MaterialLibrary library;
        std::vector<std::string> names{"ProPho-compat","project"};
        for (const auto &v : library.list()) if (v.eps_r) names.push_back(v.name);
        if (sst::ui::widgets::BeginCombo("Material", materialChoice < 0 ? "Select material" : names.at(materialChoice).c_str())) {
            for (std::size_t i=0;i<names.size();++i) if (ImGui::Selectable(names[i].c_str(),materialChoice==static_cast<int>(i))) materialChoice=static_cast<int>(i);
            sst::ui::widgets::EndCombo();
        }
        if (materialChoice>=0) {
            options["material"]=names.at(materialChoice);
            sst::ui::widgets::Combo("Reference band", &band, "Conduction\0Valence\0"); options["reference_band"]=band ? "valence" : "conduction";
            if (materialChoice==0) ImGui::TextUnformatted("Owner preset: eps_r=10; N_ref=1.24e19 cm^-3 (constant)");
            if (materialChoice==1) {
                sst::ui::widgets::Double("Relative permittivity [1]###Relative permittivity", &eps, .01f, "%.6g"); sst::ui::widgets::LogValue("N_ref (cm^-3, 0 = unavailable)", &ref);
                sst::ui::widgets::Text("Material source", materialSource, sizeof(materialSource));
                options["project_material"]={{"eps_r",eps},{"N_ref_m3",ref>0 ? Json(ref*1e6) : Json(nullptr)},
                    {"source",materialSource},{"reference_band",band ? "valence" : "conduction"}};
            }
        }
        sst::ui::widgets::Combo("x_d source", &source, "CV at AS bias\0DLCP at V=0\0Manual\0");
        sst::ui::widgets::Combo("Missing point policy", &policy, "Block\0Linear interpolation (no extrapolation)\0Nearest point (warning)\0");
        options["xd_source"]=source==0 ? "CV" : source==1 ? "DLCP" : "manual";
        options["xd_policy"]=policy==0 ? "block" : policy==1 ? "linear" : "nearest";
        if (source==2) {
            sst::ui::widgets::Double("Manual x_d (um)", &manual, .01f, "%.6g"); sst::ui::widgets::Text("x_d description", description, sizeof(description));
            options["xd_manual_m"]=manual*1e-6; options["xd_description"]=description;
        } else {
            select("x_d measurement (0 = current)",xdSelected,"current measurement");
            if (ImGui::Button("Use current measurement for x_d")) xdSelected=0;
            if (xdSelected) options["xd_measurement_id"]=xdSelected;
            if (source==0) { sst::ui::widgets::Double("AS bias (V)", &bias, .01f, "%.6g"); options["as_bias_V"]=bias; }
        }
        if (ImGui::TreeNode("Point mask (unchecked = excluded)")) {
            for (const auto &row : *m.rowIds) {
                const auto id=row; bool included=!masked.contains(id);
                if (sst::ui::widgets::Checkbox(std::to_string(id).c_str(), &included)) { if (included) masked.erase(id); else masked.insert(id); }
            }
            ImGui::TreePop();
        }
        options["excluded_row_ids"]=masked;
        const bool calculate=ImGui::Button("Preview CV / DLCP");
        if (materialChoice>=0) PreviewAfterEdit(options,calculate);
        for (const auto &a : p.analyses) {
            if ((a.type!="CV" && a.type!="DLCPPolynomial") || a.inputs.at(0).id!=selected) continue;
            ImGui::PushID(static_cast<int>(a.id));
            if (ImGui::TreeNode((a.model+" / "+a.status).c_str())) {
                for (const auto &d : a.diagnostics) ImGui::TextWrapped("%s",AnalysisDiagnosticMessage(d).c_str());
                if (a.contains("V_int_V") || a.contains("V_b_V")) {
                    if (a.type=="CV") ImGui::TextWrapped("Vint: %s V; Vbi: %s",WithStandardError(a.V_int_V,a.V_int_standard_error_V).c_str(),VbiText(a).c_str());
                    else ImGui::TextWrapped("V_b: %s V",WithStandardError(a.V_b_V,a.V_b_standard_error_V).c_str());
                    ImGui::TextWrapped("N: %s m^-3; E_F: %s eV",WithStandardError(a.N_m3,a.N_standard_error_m3).c_str(),PhysicalText(a.E_F_eV).c_str());
                }
                if (a.contains("x_d_fit")) ImGui::TextWrapped("CV fit x_d at %s V: %s m",PhysicalText(a.x_d_fit.bias_V).c_str(),WithStandardError(a.x_d_fit.value_m,a.x_d_fit.standard_error_m).c_str());
                if (a.contains("groups")) for (const auto& group : a.groups) {
                    ImGui::TextWrapped("DLCP at %s V: x_e: %s m; N_DL: %s m^-3",PhysicalText(group.bias_V).c_str(),
                        WithStandardError(group.x_e_m,group.x_e_standard_error_m).c_str(),WithStandardError(group.N_DL_m3,group.N_DL_standard_error_m3).c_str());
                }
                ImGui::TextWrapped("Selected x_d: %s m",WithStandardError(a.x_d.value_m,a.x_d.standard_error_m).c_str());
                ImGui::TextWrapped("SE: residual covariance only; area, material and calibration held fixed. Null SE is unavailable.");
                if (ImGui::TreeNode("Coefficients / covariance / residuals / provenance")) {
                    auto detail=RecordFieldJson(a); detail.erase("inputs"); ImGui::TextWrapped("%s",detail.dump(2).c_str()); ImGui::TreePop();
                }
                for (const auto &g : a.graphs) {
                    const auto id=g;
                    if (ImGui::Button((p.engine->object(id).name+"##"+std::to_string(id)).c_str())) { p.graph=id; state->view={}; state->Document().Changed(); }
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
    } catch (const std::exception &e) { ImGui::TextWrapped("%s",e.what()); }
}
void CapLabPrototypePanel::RenderCV(const AnalysisMeasurementData& m) {
    namespace w=sst::ui::widgets;
    auto& doc=state->Document();
    if(cvUIProject!=state->workspace.active || cvUI.measurement_id!=m.metadata.id) {
        cvUI={};cvUIProject=state->workspace.active;cvUI.measurement_id=m.metadata.id;cvUI.range_V={-.3,.35};
        cvUI.xd_source="CV";cvUI.xd_policy="block";cvUI.as_bias_V=0;cvUI.cv_range=CVRangeSettings{};
        cvUI.present={"measurement_id","range_V","material","reference_band","xd_source","xd_policy","as_bias_V","excluded_row_ids","cv_range"};
        cvBranch=-1;cvOverrideReason[0]=0;cvPreviewPending=false;
    }
    bool edited=false;
    const auto branches=CVBranches(m);
    if(branches.size()==1 && cvBranch<0)cvBranch=0;
    if(w::BeginCombo("Acquisition branch",cvBranch<0?"Needs input: choose direction":("Branch "+std::to_string(cvBranch+1)).c_str())) {
        for(std::size_t i=0;i<branches.size();++i) {
            const auto& b=branches[i];const auto label="Branch "+std::to_string(i+1)+": "+PhysicalText(b.first_V)+" -> "+PhysicalText(b.last_V)+" V";
            if(ImGui::Selectable(label.c_str(),cvBranch==static_cast<int>(i))){cvBranch=static_cast<int>(i);edited=true;}
        }
        w::EndCombo();
    }
    auto& limits=*cvUI.cv_range;
    if(cvBranch>=0 && cvBranch<static_cast<int>(branches.size())){limits.first_row_id=branches[cvBranch].first_row_id;limits.last_row_id=branches[cvBranch].last_row_id;}
    ImGui::TextWrapped("Area: %s m^2. Units: V, total C in F (or A2/C2 in m4/F2). Model: negative slope, N=-2/(q epsilon slope); Vint = intercept of (A/C)^2 = 0.",PhysicalText(m.metadata.area_m2).c_str());
    if(VbiModelCombo(state->vbiModel))edited=true;
    edited|=w::Double("Fit minimum voltage (V)",&cvUI.range_V[0],.01f,"%.6g");
    edited|=w::Double("Fit maximum voltage (V)",&cvUI.range_V[1],.01f,"%.6g");
    const sst::physics::MaterialLibrary library;
    std::vector<std::string> materials{"ProPho-compat","project"};for(const auto& v:library.list())if(v.eps_r)materials.push_back(v.name);
    if(w::BeginCombo("Material",cvUI.material.empty()?"Needs input: select material":cvUI.material.c_str())) {
        for(const auto& name:materials)if(ImGui::Selectable(name.c_str(),name==cvUI.material)){cvUI.material=name;edited=true;}
        w::EndCombo();
    }
    int band=cvUI.reference_band=="valence";if(w::Combo("Reference band",&band,"Conduction\0Valence\0")){cvUI.reference_band=band?"valence":"conduction";edited=true;}
    if(cvUI.reference_band.empty())cvUI.reference_band="conduction";
    if(cvUI.material=="project") {
        auto& mat=cvUI.project_material;mat.present={"eps_r","source","N_ref_m3","reference_band"};mat.reference_band=cvUI.reference_band;
        edited|=w::Double("Relative permittivity [1]",&mat.eps_r,.01f,"%.6g");
        char source[256];std::snprintf(source,sizeof(source),"%s",mat.source.c_str());if(w::Text("Material source",source,sizeof(source))){mat.source=source;edited=true;}
        double ref=mat.N_ref_m3.value_or(0)*1e-6;
        if(w::LogValue("N_ref (cm^-3, 0 = unavailable)",&ref)){mat.N_ref_m3=ref>0?std::optional(ref*1e6):std::nullopt;edited=true;}
        cvUI.include("project_material");
    } else if(cvUI.material=="ProPho-compat")ImGui::TextUnformatted("Explicit owner preset: eps_r=10, N_ref=1.24e19 cm^-3 (constant).");
    int source=cvUI.xd_source=="manual"?2:cvUI.xd_source=="DLCP"?1:0;if(w::Combo("x_d source",&source,"CV at AS bias\0DLCP at V=0\0Manual\0")){cvUI.xd_source=source==2?"manual":source==1?"DLCP":"CV";edited=true;}
    if(source==2) {
        double um=cvUI.xd_manual_m.value_or(1e-6)*1e6;if(w::Double("Manual x_d (um)",&um,.01f,"%.6g")){cvUI.xd_manual_m=um*1e-6;edited=true;}
        cvUI.xd_manual_m=um*1e-6;cvUI.include("xd_manual_m");
        char description[256];std::snprintf(description,sizeof(description),"%s",cvUI.xd_description.c_str());if(w::Text("x_d description",description,sizeof(description))){cvUI.xd_description=description;edited=true;}cvUI.include("xd_description");
    } else {
        if(w::BeginCombo("x_d measurement",cvUI.xd_measurement_id?SelectionLabel(doc.project,cvUI.xd_measurement_id).c_str():"current measurement")) {
            if(ImGui::Selectable("current measurement",cvUI.xd_measurement_id==0)){cvUI.xd_measurement_id=0;edited=true;}
            for(const auto& item:doc.project.measurements)if(ImGui::Selectable(SelectionLabel(doc.project,item.id).c_str(),cvUI.xd_measurement_id==item.id)){cvUI.xd_measurement_id=item.id;edited=true;}
            w::EndCombo();
        }
        if(cvUI.xd_measurement_id)cvUI.include("xd_measurement_id");else cvUI.present.erase("xd_measurement_id");
        double bias=cvUI.as_bias_V.value_or(0);if(w::Double("AS bias (V)",&bias,.01f,"%.6g")){cvUI.as_bias_V=bias;edited=true;}
        int policy=cvUI.xd_policy=="linear"?1:cvUI.xd_policy=="nearest"?2:0;
        if(w::Combo("Missing point policy",&policy,"Block\0Linear (no extrapolation)\0Nearest (warning)\0")){cvUI.xd_policy=policy==1?"linear":policy==2?"nearest":"block";edited=true;}
    }
    if(ImGui::TreeNode("Point mask (unchecked = excluded)")) {
        for(auto id:*m.rowIds) {
            const auto found=std::find(cvUI.excluded_row_ids.begin(),cvUI.excluded_row_ids.end(),id);bool included=found==cvUI.excluded_row_ids.end();
            if(w::Checkbox(std::to_string(id).c_str(),&included)){edited=true;if(included)cvUI.excluded_row_ids.erase(found);else cvUI.excluded_row_ids.push_back(id);}
        }
        ImGui::TreePop();
    }
    ImGui::TextWrapped("Experimental suggestion: lab-labelled calibration is unavailable. Raw data and masks remain unchanged. Ctrl+click a numeric control for exact input.");
    if(ImGui::TreeNode("Auto thresholds (experimental, explicit)")) {
        edited|=w::Int("Minimum points",&limits.min_points);edited|=w::Int("Minimum dof",&limits.min_dof);
        edited|=w::Int("Maximum windows (3..2048)",&limits.max_windows);edited|=w::Int("Maximum candidates (2..10)",&limits.max_candidates);
        edited|=w::Double("Minimum voltage span (V)",&limits.min_span_V,.01f,"%.6g");
        edited|=w::Double("Maximum RMS / fitted signal [1]",&limits.max_relative_rms,.001f,"%.6g");
        edited|=w::Double("Maximum residual / signal [1]",&limits.max_relative_residual,.001f,"%.6g");
        edited|=w::Double("Maximum half-slope curvature [1]",&limits.max_curvature,.01f,"%.6g");
        edited|=w::Double("Maximum slope relative SE [1]",&limits.max_slope_relative_se,.01f,"%.6g");
        edited|=w::Double("Maximum boundary delta N/N [1]",&limits.max_density_sensitivity,.01f,"%.6g");
        edited|=w::Double("Maximum boundary delta Vint/span [1]",&limits.max_vbi_sensitivity,.01f,"%.6g");
        edited|=w::Double("Maximum Vint spread over windows (V)",&limits.max_vint_spread_V,.01f,"%.6g");
        double rs=limits.series_resistance_Ohm.value_or(0);
        if(w::Double("Series resistance Rs (Ohm, 0 = unknown)",&rs,.1f,"%.6g")){limits.series_resistance_Ohm=rs>0?std::optional(rs):std::nullopt;edited=true;}
        ImGui::TextWrapped("Voltage separation > 1e-12 * max(1, |V|); candidate overlap (intersection/union) <= 0.85.");
        ImGui::TextWrapped("Scan: bounded grid of both endpoints; widest admissible windows first, then RMS. Curvature compares half-window slopes. Sensitivity: add/remove one point at either boundary. No R2 maximisation or automatic outlier removal.");
        ImGui::TreePop();
    }
    if(edited){
        state->cvGeneration.Next();
        cvPreviewPending=state->analysisDraft.has_value() || std::any_of(doc.project.analyses.begin(),doc.project.analyses.end(),[&](const auto& a){return a.type=="CV" && a.inputs.at(0).id==m.metadata.id;});
        state->analysisDraft.reset();state->cvProposal.reset();if(state->activeJob)(void)state->jobs->RequestCancel(state->activeJob);
    }
    ImGui::BeginDisabled(state->activeJob!=0 || cvBranch<0);
    if(ImGui::Button("Propose CV ranges")){const auto r=state->RequestCV(cvUI,true);if(!r)state->status=r.Error().technicalDetails;}
    ImGui::EndDisabled();
    if(state->cvProposal) {
        const auto& proposal=*state->cvProposal;
        ImGui::Text("%s; scanned %d windows",proposal.status==CVProposalStatus::Ready?(proposal.conditional?"Experimental candidates (Vint conditional)":"Experimental candidates"):"Needs input",proposal.scanned_windows);
        if(proposal.candidates.size()>1)ImGui::TextWrapped("Selection uncertainty (spread over the admissible windows): N %.3g %%, Vint %.4g V. Per-window errors below are conditional on the window.",100*proposal.N_spread_relative,proposal.V_int_spread_V);
        for(const auto& reason:proposal.reasons)ImGui::TextWrapped("%s",reason.c_str());
        for(std::size_t i=0;i<proposal.candidates.size();++i) {
            const auto& c=proposal.candidates[i];ImGui::PushID(static_cast<int>(i));
            ImGui::TextWrapped("%zu: %.6g .. %.6g V; %d points, dof %d; N %s m^-3, Vint %s V (extrapolated %.3g V)",i+1,c.settings.range_V[0],c.settings.range_V[1],c.quality.points,c.quality.dof,
                WithStandardError(c.N_m3,c.N_standard_error_m3).c_str(),WithStandardError(c.V_int_V,c.V_int_standard_error_V).c_str(),c.extrapolation_V);
            ImGui::TextWrapped("RMS/signal %.4g, max residual/signal %.4g, curvature %.4g; boundary delta N/N %.4g, delta Vint/span %.4g (%d neighbors)",c.quality.relative_rms,c.quality.relative_residual,c.quality.curvature,c.quality.density_sensitivity,c.quality.vbi_sensitivity,c.quality.neighbors);
            ImGui::BeginDisabled(state->activeJob!=0 || state->cvProposalRevision!=doc.revision);
            if(ImGui::Button(("Preview candidate "+std::to_string(i+1)).c_str())) {
                cvUI=c.settings;cvUI.range_V=c.settings.range_V;
                const auto r=state->PreviewCV(i);if(!r)state->status=r.Error().technicalDetails;
            }
            ImGui::EndDisabled();ImGui::PopID();
        }
        if(ImGui::Button("Discard CV suggestions"))(void)commands->Execute(CommandID{"caplab.cancel"});
    }
    bool override=limits.manual_override;if(w::Checkbox("Manual override of quality thresholds",&override)){limits.manual_override=override;state->cvGeneration.Next();state->analysisDraft.reset();}
    if(w::Text("Manual override reason",cvOverrideReason,sizeof(cvOverrideReason))){state->cvGeneration.Next();state->analysisDraft.reset();}
    ImGui::BeginDisabled(state->activeJob!=0 || (limits.manual_override && !cvOverrideReason[0]));
    if(ImGui::Button("Preview manual CV")) {limits.decision="manual";limits.reason=cvOverrideReason;const auto r=state->RequestCV(cvUI,false);if(!r)state->status=r.Error().technicalDetails;}
    ImGui::EndDisabled();
    if(cvPreviewPending && !state->activeJob && !ImGui::IsAnyItemActive() && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        cvPreviewPending=false;const auto r=state->RequestCV(cvUI,false);if(!r)state->status=r.Error().technicalDetails;
    }
    auto& project=state->analysisDraft?*state->analysisDraft:doc.project;
    for(auto a=project.analyses.rbegin();a!=project.analyses.rend();++a)if(a->type=="CV" && a->inputs.at(0).id==m.metadata.id) {
        ImGui::TextWrapped("%s: N %s m^-3; Vint %s V; Vbi: %s. %s",state->analysisDraft?"Preview":"Accepted",WithStandardError(a->N_m3,a->N_standard_error_m3).c_str(),
            WithStandardError(a->V_int_V,a->V_int_standard_error_V).c_str(),VbiText(*a).c_str(),a->status.c_str());
        for(const auto& d:a->diagnostics)if(const auto text=AnalysisDiagnosticMessage(d);text.starts_with("Vint") || text.starts_with("Vbi"))ImGui::TextWrapped("%s",text.c_str());
        if(a->cv_quality){for(const auto& reason:a->cv_quality->reasons)ImGui::TextWrapped("%s",reason.c_str());}
        ImGui::TextWrapped("SE: residual covariance only; area, permittivity and calibration held fixed. Boundary sensitivity is not a confidence interval.");
        ImGui::TextUnformatted("Preview curves, fit and residuals are available in the plot window:");
        for(auto id:a->graphs)if(ImGui::Button((project.engine->object(id).name+"##cv"+std::to_string(id)).c_str())){project.graph=id;state->view={};}
        break;
    }
}

}

