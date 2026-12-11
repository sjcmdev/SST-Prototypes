#include "sst/plotlab/host/PlotEditing.hpp"
#include "sst/plotlab/host/GraphExportUi.hpp"
#include "Presentation/CapLabPrototypePanel.hpp"
#include "Domain/CapLabAnalysis.hpp"
#include <sst/ui/Plot/ImPlotRenderer.hpp>
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <cstdlib>
#include "Presentation/CapLabISPlot.hpp"
#include "Presentation/SelectionLabel.hpp"
#include "Presentation/CircuitDisplay.hpp"
namespace SST::Prototypes::CapLab {
void CapLabPrototypePanel::RenderIS() {
    if (const auto gallery = std::getenv("SST_CAPLAB_GALLERY_SECTION"))
        ImGui::SetNextItemOpen(std::string_view(gallery) == "IS", ImGuiCond_Once);
    if (isHeaderOpenForTesting) { ImGui::SetNextItemOpen(true, ImGuiCond_Always); isHeaderOpenForTesting = false; }
    if (!ImGui::CollapsingHeader("IS / CircuitCore schematic")) return;
    ImGui::PushID("IS");
    auto &p=state->Document().project;
    if (circuitDocument!=std::to_string(state->workspace.active)) {
        circuitDocument=std::to_string(state->workspace.active);
        circuitAutoReady=circuitRecalc=false;
    }
    if (std::getenv("SST_CAPLAB_GALLERY_SECTION") && !selectedCircuit && !p.circuits.empty())
        selectedCircuit=p.circuits.front().id;
    // Analysis values are saved in the project (panelDefaults.is); names and drafts are view state (panelView).
    auto &isDefaults=p.panelDefaults.is;
    auto &topology=isDefaults.topology;
    auto &confirmedTemperature=isDefaults.confirmedTemperature, &confirmedBias=isDefaults.confirmedBias;
    auto &name=panelView.circuitName;
    auto &lastFitRows=panelView.lastFitRows;   // measurement rows inside the last fitted frequency window (reduced chi-squared)
    auto edit=[&](CircuitEdit value) {
        CommandContext context; context.Set("circuit_edit",std::move(value));
        (void)commands->Execute(CommandID{"caplab.circuit"},std::move(context));
    };
    if (isAuto.pendingCircuit) {   // circuit chosen in the shortlist last frame
        const auto old=p.circuits.size();
        auto request=std::move(*isAuto.pendingCircuit); isAuto.pendingCircuit.reset();
        try { edit(std::move(request)); } catch (const std::exception &e) { isAuto.shortlistError=e.what(); }
        if (p.circuits.size()>old) { selectedCircuit=p.circuits.back().id; SelectObject("circuit",selectedCircuit); circuitRecalc=true; circuitAutoReady=false; circuitEditor.reset(); }
    }
    try {
        ImGui::SeparatorText("Create circuit");
        sst::ui::widgets::Text("Circuit name", name, sizeof(name));
        sst::ui::widgets::Text("Topology", &topology);
        auto &sample=state->Document().selectedSample;
        auto &sampleName=panelView.sampleName;
        if (sample && std::none_of(p.samples.begin(),p.samples.end(),[&](const auto &s) {return s.id==sample;})) sample=0;
        if (sst::ui::widgets::BeginCombo("Circuit sample", sample ? SelectionLabel(p,sample).c_str() : "New sample")) {
            if (ImGui::Selectable("New sample",!sample)) sample=0;
            for (const auto &s : p.samples) if (ImGui::Selectable((s.name+"##"+std::to_string(s.id)).c_str(),sample==s.id)) SelectObject("sample",s.id);
            sst::ui::widgets::EndCombo();
        }
        if (!sample) sst::ui::widgets::Text("New sample name",sampleName,sizeof(sampleName));
        if (ImGui::Button("Create circuit")) {
            const auto old=p.circuits.size();
            CircuitEdit request;request.name=name;request.schematic=CircuitSchematicFromDocument(ccui::importString(topology));
            if(sample)request.sample_id=sample;else request.sample_name=sampleName;
            edit(std::move(request));
            if (p.circuits.size()>old) { selectedCircuit=p.circuits.back().id; SelectObject("circuit",selectedCircuit); circuitMeasurement=0; circuitRecalc=false; circuitAutoReady=false; circuitEditor.reset(); }
        }
        ImGui::Spacing(); ImGui::SeparatorText("Schematic and parameters");
        auto selected=std::find_if(p.circuits.begin(),p.circuits.end(),[&](const auto &c) {return c.id==selectedCircuit;});
        if (sst::ui::widgets::BeginCombo("Schematic", selected==p.circuits.end() ? "Select circuit" : selected->name.c_str())) {
            for (const auto &c : p.circuits) {
                ImGui::PushID(std::to_string(c.id).c_str());
                if (ImGui::Selectable(c.name.c_str(),c.id==selectedCircuit)) { selectedCircuit=c.id; SelectObject("circuit",selectedCircuit); circuitMeasurement=0; circuitRecalc=false; circuitAutoReady=false; circuitEditor.reset(); }
                ImGui::PopID();
            }
            sst::ui::widgets::EndCombo();
        }
        selected=std::find_if(p.circuits.begin(),p.circuits.end(),[&](const auto &c) {return c.id==selectedCircuit;});
        if (selected!=p.circuits.end()) {
            auto d=CircuitDocument(selected->schematic);
            circuitEditor.uncertainties.clear();
            for (const auto& a : p.analyses) if (a.type=="Circuit" && a.status=="valid" &&
                a.contains("parameters") && p.analysisCircuits.contains(a.id) && *p.analysisCircuits.at(a.id).circuit==*selected)
                for (const auto& v : a.parameters) if (v.contains("sigma") && v.sigma.has_value())
                    circuitEditor.uncertainties[v.element+"."+v.field]=*v.sigma;
            bool changed=circuitEditor.properties(d);
            ImGui::BeginChild("Circuit editor",ImVec2(0,std::max(340.f,ImGui::GetContentRegionAvail().y*.8f)),ImGuiChildFlags_Borders);
            try {changed |= circuitEditor.draw(d);}
            catch (...) {ImGui::EndChild(); throw;}
            ImGui::EndChild();
            if (changed) {
                CircuitEdit request;request.action=CircuitEditAction::Replace;request.circuit_id=selectedCircuit;request.schematic=CircuitSchematicFromDocument(d);edit(std::move(request));
                circuitRecalc=true; fitCircuit=0;
            }
            // Commands replace the project; never retain JSON iterators across one.
            selected=std::find_if(p.circuits.begin(),p.circuits.end(),[&](const auto &c) {return c.id==selectedCircuit;});
            ImGui::Spacing(); ImGui::SeparatorText("Model-only simulation");
            auto &startHz=isDefaults.startHz, &stopHz=isDefaults.stopHz, &modelTemperature=isDefaults.modelTemperature, &modelBias=isDefaults.modelBias;
            auto &density=isDefaults.density, &gridMode=isDefaults.gridMode;
            auto &explicitHz=isDefaults.explicitHz;
            sst::ui::widgets::Combo("Frequency grid",&gridMode,"Log sweep\0Explicit list\0");
            if (gridMode==0) {
                sst::ui::widgets::LogValue("Sweep start [Hz]",&startHz);
                sst::ui::widgets::LogValue("Sweep stop [Hz]",&stopHz);
                sst::ui::widgets::Int("Points per decade",&density,1,1,1200);
            } else sst::ui::widgets::Text("Frequency list [Hz] (JSON)",&explicitHz);
            sst::ui::widgets::Double("Model temperature [K]",&modelTemperature,.1f);
            sst::ui::widgets::Double("Model bias [V]",&modelBias,.01f);
            ImGui::TextWrapped("1..1201 points. Same-sample measurements overlay on their own grids and retain their T / bias.");
            ImGui::BeginDisabled(state->activeJob!=0);
            const bool simulateModel=ImGui::Button("Preview model IS");
            if (simulateModel) {modelAutoReady=true; circuitRecalc=false; circuitAutoReady=false;}
            ImGui::EndDisabled();
            if (modelAutoReady) {
                Json settings{{"type","Circuit"},{"circuit_id",selectedCircuit},{"temperature_K",modelTemperature},{"bias_V",modelBias}};
                if (gridMode==0) settings["frequency_sweep"]={{"start_Hz",startHz},{"stop_Hz",stopHz},{"points_per_decade",density}};
                else settings["frequency_Hz"]=Json::parse(explicitHz);
                PreviewAfterEdit(settings,simulateModel);
            }
            ImGui::Spacing(); ImGui::SeparatorText("Measurement and simulation");
            if (sst::ui::widgets::BeginCombo("IS measurement", circuitMeasurement ? std::to_string(circuitMeasurement).c_str() : "Select sweep")) {
                auto item=[&](pl::Id id) {
                    const auto m=AnalysisMeasurement(p,id,false);
                    if (m.metadata.kind!="FrequencySweep" || m.metadata.sample_id!=selected->sample_id) return;
                    const auto label=std::to_string(id)+" / "+PhysicalText(m.metadata.temperature_K)+" K";
                    if (ImGui::Selectable(label.c_str(),id==circuitMeasurement)) {SelectObject("measurement",id); circuitMeasurement=id; circuitRecalc=true; circuitAutoReady=false;}
                };
                for (const auto &m : p.sweeps) item(m.id);
                for (const auto &m : p.measurements) item(m.id);
                sst::ui::widgets::EndCombo();
            }
            if (circuitMeasurement) {
                const auto m=AnalysisMeasurement(p,circuitMeasurement,false);
                Json settings{{"preview",true},{"type","Circuit"},{"measurement_id",circuitMeasurement},{"circuit_id",selectedCircuit}};
                if (!m.metadata.contains("temperature_K") || !m.metadata.temperature_K) {
                    if (sst::ui::widgets::Double("Confirm measurement temperature [K]", &confirmedTemperature, .01f, "%.6g")) circuitRecalc=true;
                    settings["temperature_K"]=confirmedTemperature;
                } else ImGui::Text("Measured temperature: %s K",PhysicalText(m.metadata.temperature_K).c_str());
                if (!m.metadata.contains("bias_V") || !m.metadata.bias_V) {
                    if (sst::ui::widgets::Double("Confirm measurement bias [V]", &confirmedBias, .01f, "%.6g")) circuitRecalc=true;
                    settings["bias_V"]=confirmedBias;
                } else ImGui::Text("Measured bias: %s V",PhysicalText(m.metadata.bias_V).c_str());
                ImGui::TextUnformatted("Exact measured frequencies; edits automatically resimulate the selected sweep in a cancellable Core job.");
                ImGui::BeginDisabled(state->activeJob!=0);
                const bool measuredConditions=m.metadata.contains("temperature_K") && m.metadata.temperature_K.has_value() &&
                    m.metadata.contains("bias_V") && m.metadata.bias_V.has_value();
                if (!measuredConditions && !circuitAutoReady) ImGui::TextWrapped("Confirm unknown T / bias with Simulate IS before automatic recalculation.");
                if (circuitRecalc && (measuredConditions || circuitAutoReady) && !state->activeJob && !ImGui::IsAnyItemActive() && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                    circuitRecalc=false; state->analysisOptions=settings;
                    (void)commands->Execute(CommandID{"caplab.analyze"});
                }
                if (ImGui::Button("Simulate IS")) {modelAutoReady=false; circuitAutoReady=true; circuitRecalc=false; state->analysisOptions=settings; (void)commands->Execute(CommandID{"caplab.analyze"});}
                ImGui::EndDisabled();
                RenderISAuto(m);
                ImGui::Spacing(); ImGui::SeparatorText("Fit parameters and bounds");
                if (fitCircuit!=selectedCircuit || ImGui::Button("Reset fit parameters from schematic")) {
                    fitCircuit=selectedCircuit; isParameters=Json::array();
                    for (const auto &e : selected->schematic.elements) {
                        const int kind=e.kind;
                        std::vector<std::string> fields={"value"};
                        if (kind==3 || kind==5 || kind==6) fields.push_back("secondary");
                        if (kind==5 || kind==6) for (const auto &field : {"Cj0","Vbi","m","FC","tau"}) fields.push_back(field);
                        for (const auto &field : fields) {
                            const double value=CircuitParameter(e,field);
                            const std::string unit=field=="value" ? e.value_unit : field=="secondary" ? "1" : CircuitParameterUnits().at(field);
                            isParameters.push_back({{"element",e.name},{"field",field},{"unit",unit},
                                {"free",field=="value"},{"min",value>0 ? value*.1 : 0.},{"max",value>0 ? value*10 : 1.}});
                        }
                    }
                }
                for (auto &parameter : isParameters) {
                    std::string unit=parameter.at("unit");
                    if (parameter.at("field")=="value") for (const auto& e : d.elements)
                        if (e.name==parameter.at("element").get<std::string>()) unit=ElementUnit(e);
                    const std::string label=parameter.at("element").get<std::string>()+"."+parameter.at("field").get<std::string>()+" ["+unit+"]";
                    ImGui::PushID(label.c_str());
                    bool free=parameter.at("free"); double lo=parameter.at("min"), hi=parameter.at("max");
                    sst::ui::widgets::Checkbox(label.c_str(), &free); parameter["free"]=free;
                    sst::ui::widgets::LogValue(("Lower bound ["+unit+"]###Lower bound").c_str(), &lo); parameter["min"]=lo;
                    sst::ui::widgets::LogValue(("Upper bound ["+unit+"]###Upper bound").c_str(), &hi); parameter["max"]=hi;
                    ImGui::Text("Bounds: %s .. %s",Engineering(lo,unit).c_str(),Engineering(hi,unit).c_str());
                    ImGui::PopID();
                }
                auto &floor=isDefaults.floor, &fmin=isDefaults.fmin, &fmax=isDefaults.fmax;
                sst::ui::widgets::Double("Weighting floor [Ohm]", &floor, .01f, "%.6g");
                sst::ui::widgets::LogValue("Fit minimum frequency [Hz]", &fmin);
                sst::ui::widgets::LogValue("Fit maximum frequency [Hz]", &fmax);
                auto &fitMethod=isDefaults.fitMethod; auto &multistart=isDefaults.multistart; auto &useKkSigma=isDefaults.useKkSigma;
                sst::ui::widgets::Combo("Optimizer", &fitMethod, "Nelder-Mead (SST-Math)\0Levenberg-Marquardt, DRT starts\0");
                ImGui::BeginDisabled(fitMethod!=1);
                sst::ui::widgets::SliderInt("Starts (user's + DRT, provisional 4)", &multistart, 1, 8);
                ImGui::EndDisabled();
                const bool kkUsable=isAuto.kk.status==LinKKStatus::Ok && isAuto.full.z.size()==isAuto.full.frequency_Hz.size() && !isAuto.full.z.empty();
                ImGui::BeginDisabled(!kkUsable);
                sst::ui::widgets::Checkbox("Weights from the Lin-KK noise estimate", &useKkSigma);
                ImGui::EndDisabled();
                if (useKkSigma && kkUsable) ImGui::Text("sigma = %.3g %% of |Z| (Lin-KK estimate): relative weights, covariance scaled by the residual variance", 100*isAuto.kk.sigmaRelative);
                else ImGui::TextUnformatted("Weight = 1/max(|Z|, floor)^2; score is not statistical chi-squared.");
                ImGui::BeginDisabled(state->activeJob!=0);
                if (ImGui::Button("Fit IS draft")) {
                    circuitAutoReady=true; circuitRecalc=false; fitView={};
                    settings["fit"]=true; settings["parameters"]=isParameters; settings["Z_floor_Ohm"]=floor;
                    settings["frequency_min_Hz"]=fmin; settings["frequency_max_Hz"]=fmax;
                    lastFitRows=0; for (double f : isAuto.full.frequency_Hz) if (f>=fmin && f<=fmax) ++lastFitRows;
                    settings["fit_method"]=fitMethod==1 ? "lm" : "nelder_mead"; settings["multistart"]=fitMethod==1 ? multistart : 0;
                    if (useKkSigma && kkUsable) { settings["sigma_Ohm"]=isAuto.kk.SigmaOhm(isAuto.full.z); settings["sigma_absolute"]=false; }   // KK residual level is an estimate, not known noise (isshort1)
                    state->analysisOptions=std::move(settings); (void)commands->Execute(CommandID{"caplab.analyze"});
                }
                ImGui::EndDisabled();
            }
            if (ImGui::Button("Delete circuit")) {CircuitEdit request;request.action=CircuitEditAction::Delete;request.circuit_id=selectedCircuit;edit(std::move(request)); selectedCircuit=0; circuitMeasurement=0; circuitRecalc=false; circuitAutoReady=false; circuitEditor.reset();}
        }
        if (state->analysisDraft && !state->analysisDraft->analyses.empty()) {
            auto &draft=*state->analysisDraft;
            const auto &a=draft.analyses.back();
            if (a.contains("score")) {
                ImGui::Text("Draft score %.9g -> %.9g / %s",a.initial_score,a.score,a.stop_status.c_str());
                ImGui::Text("Optimizer: %s, %d iteration(s), weighting: %s",a.optimizer.c_str(),a.iterations,a.weighting.c_str());
                if (a.weighting=="sigma_Ohm") {
                    const std::size_t rows=lastFitRows;
                    int free=0; for (const auto &v : a.parameters) if (v.free) ++free;
                    const double dof=2.*double(rows)-free;
                    if (dof>0) ImGui::Text("chi-squared = %.4g, reduced chi-squared = %.3f (%g degrees of freedom)",a.score,a.score/dof,dof);
                }
                ImGui::TextWrapped("Uncertainty: %s",(a.contains("covariance_status")?a.covariance_status:std::string("unavailable in saved fit")).c_str());
                const auto fittedCircuit=CircuitDocument(draft.analysisCircuits.at(a.id).circuit->schematic);
                for (const auto &v : a.parameters) {
                    std::string unit=v.unit;
                    if (v.field=="value") for (const auto& e : fittedCircuit.elements)
                        if (e.name==v.element) unit=ElementUnit(e);
                    ImGui::Text("%s.%s: %s -> %s%s",v.element.c_str(),v.field.c_str(),
                        Engineering(v.start,unit).c_str(),(Engineering(v.fitted,unit)+(v.contains("sigma") && v.sigma.has_value() ? " \u00b1 "+Engineering(*v.sigma,unit) : "")).c_str(),v.free ? "" : " (fixed)");
                }
                ImGui::PushID("Draft plots");
                RenderISTabs(draft,a,fitView);
                ImGui::PopID();
                ImGui::BeginDisabled(state->analysisRevision!=state->Document().revision);
                if (ImGui::Button("Accept fit (Undo)")) (void)commands->Execute(CommandID{"caplab.accept_analysis"});
                ImGui::EndDisabled();
                ImGui::SameLine(); if (ImGui::Button("Discard fit draft")) (void)commands->Execute(CommandID{"caplab.cancel"});
            }
        }
        for (const auto &a : p.analyses) if (a.type=="Circuit" && AnalysisSample(a)==state->Document().selectedSample) {
            ImGui::PushID(std::to_string(a.id).c_str());
            ImGui::Text("IS %llu: %s / T=%s K / bias=%s V",a.id,a.status.c_str(),PhysicalText(a.temperature_K).c_str(),PhysicalText(a.bias_V).c_str());
            if (a.contains("score")) ImGui::Text("Score %.9g / %s",a.score,a.stop_status.c_str());
            if (ImGui::TreeNode("Open IS view")) {
            for (const auto &g : a.graphs) {
                const auto id=g;
                ImGui::PushID(std::to_string(id).c_str());
                if (ImGui::Button(p.engine->object(id).name.c_str())) {p.graph=id; state->view={};}
                ImGui::PopID();
            }
            ImGui::TreePop();
            }
            for (const auto &d : a.diagnostics) ImGui::TextWrapped("%s",AnalysisDiagnosticMessage(d).c_str());
            ImGui::PopID();
        }
    } catch (const std::exception &e) {state->status=e.what();}
    ImGui::PopID();
}
}

namespace SST::Prototypes::CapLab {
void CapLabPrototypePanel::RenderISTabs(Project& project, const AnalysisRecord& analysis, sst::ui::plot::PlotViewState& viewState) {
    const auto& graphs=analysis.graphs;
    if (graphs.size()<5) return;
    const auto analysisId=analysis.id;
    ImGui::PushID(std::to_string(state->workspace.active).c_str());
    ImGui::PushID(std::to_string(analysisId).c_str());
    const auto current=project.engine->object(project.graph).name;
    const bool selectTab=isPlotAnalysis!=analysisId || isPlotGraph!=project.graph;
    isPlotAnalysis=analysisId;
    const auto sample=SelectionLabel(project,analysis.sample_id);
    const bool modelOnly=(analysis.contains("grid_source")?analysis.grid_source:std::string("measurement"))=="model";
    const auto measurement=modelOnly ? pl::Id{0} : analysis.inputs.at(0).id;
    bool refitPlot=false;
    auto render=[&](std::size_t index, float height) {
        const auto graph=graphs.at(index);
        const auto layer=project.engine->children(graph).at(0);
        auto spec=std::get<pl::Layer>(project.engine->object(layer).data).spec;
        std::vector<sst::ui::plot::SeriesEntryView> series;
        for (auto id : project.engine->children(layer)) {
            auto entry=project.engine->series(id);
            entry.id=project.engine->object(id).name+"###"+entry.id;
            series.push_back(std::move(entry));
        }
        // The two residual components share frequency and units, so overlay them.
        if (index==5 && !series.empty()) {
            const auto other=project.engine->children(graphs.at(6)).at(0);
            series.front().id="Re residual###"+sst::ui::plot::SeriesKey(series.front().id);
            for (auto id : project.engine->children(other)) {
                auto entry=project.engine->series(id); entry.id="Im residual###"+entry.id;entry.style.legend=false;
                entry.style.color={.85f,.25f,.12f,1}; series.push_back(std::move(entry));
            }
        }
        std::vector<double> x,y;
        if (residualOverlay && index<3 && !modelOnly) {
            const auto& re=AnalysisValues(analysis.residual_ReZ_Ohm);
            const auto& im=AnalysisValues(analysis.residual_ImZ_Ohm);
            for (std::size_t i=0;i<re.size();++i) {
                const bool valid=std::isfinite(re[i]) && std::isfinite(im[i]);
                const double r=valid ? re[i] : std::numeric_limits<double>::quiet_NaN();
                const double j=valid ? im[i] : r;
                x.push_back(index==0 ? r : AnalysisValues(analysis.frequency_Hz).at(i));
                y.push_back(index==0 ? -j : index==1 ? std::hypot(r,j) : std::atan2(j,r)*180/std::acos(-1.));
            }
            auto entry=series.front(); entry.id=index==0 ? "residual (model - measured)" : index==1 ? "|delta Z| (model - measured)" : "arg(delta Z) (model - measured)";
            entry.style.legend=false; entry.data={x.data(),y.data(),x.size()}; entry.style.color={.3f,.75f,.4f,1};
            series.push_back(std::move(entry));
        }
        ImGui::PushID(std::to_string(graph).c_str());
        if (refitPlot) ImPlot::SetNextAxesToFit();
        auto &currentView=index==2 ? bodePhaseView : viewState;
        if (!currentView.viewport) currentView=std::get<pl::Layer>(project.engine->object(layer).data).view;
        auto& editor=plotEditors[graph];
        editor.layer=layer;
        if(editor.details) editor.context=pl::describePlotDetails(*project.engine,layer);
        else editor.context.graph=0;
        const auto& page=std::get<pl::Graph>(project.engine->object(graph).data);
        editor.context.page={page.widthMm,page.heightMm,page.background};
        editor.source=[owner=state](pl::Id sheet) {return pl::describePlotSource(*owner->Document().project.engine,sheet);};
        editor.undo=[history=state->undo] {(void)history->Undo();};
        editor.redo=[history=state->undo] {(void)history->Redo();};
        ConfigurePlotLayout(*project.engine,layer,editor);
        editor.layoutEditable=&project==&state->Document().project;
        BindGraphExport(editor,CapLabGraphExportSource(*state,graph));
        const auto preview=sst::ui::plot::InteractivePreview({ImGui::GetContentRegionAvail().x,height});
        ImGui::PushFont(nullptr, 0);
        RenderISPlot("##IS",spec,series.data(),series.size(),currentView,preview.size,&editor,preview.metrics);
        ImGui::PopFont();
        if (&project==&state->Document().project) {
            state->graphViews[graph]=currentView;
            state->StoreGraphView(graph,currentView);
            for (const auto& edit:editor.pending) {
                const auto result=ExecuteCapLabPlotEdit(*state,layer,edit);
                if (!result) editor.error=state->status=result.Error().technicalDetails;
            }
            currentView=state->GraphView(graph);
        }
        editor.pending.clear();
        ImGui::PopID();
    };
    if (ImGui::BeginTabBar("IS views")) {
        struct Tab {const char* label; std::size_t index;};
        for (const auto tab : {Tab{"Nyquist",0},Tab{"Bode",1},Tab{"Residuals",5},Tab{"C-f",3},Tab{"G/omega-f",4}}) {
            if (modelOnly && tab.index==5) continue;
            const bool selected=tab.index==0 ? current=="Nyquist" : tab.index==1 ? current.starts_with("Bode") :
                tab.index==5 ? current.ends_with("residual") : current==tab.label;
            if (ImGui::BeginTabItem(tab.label,nullptr,selectTab && selected ? ImGuiTabItemFlags_SetSelected : 0)) {
                const auto graph=graphs.at(tab.index);
                if (isPlotGraph!=graph) {
                    if (&project==&state->Document().project) {
                        state->ShowGraph(graph); viewState=state->GraphView(graph);
                        bodePhaseView=state->GraphView(graphs.at(2));
                    } else {viewState={}; bodePhaseView={};}
                    fitView={};
                }
                project.graph=graph; isPlotGraph=graph;
                auto measurementLabel=modelOnly ? std::string("Model only") : SelectionLabel(project,measurement);
                if (const auto temperature=measurementLabel.rfind(", T = "); temperature!=std::string::npos) measurementLabel.resize(temperature);
                const std::string title=(measurementLabel==sample ? measurementLabel : sample+" / "+measurementLabel)+
                    ", T = "+PhysicalText(analysis.temperature_K)+" K \u2014 "+tab.label;
                if (&project==&state->Document().project) {
                    auto window=GetState();
                    if (window.shortName!=title) {window.shortName=title; window.longName=title; ApplyState(window);}
                } else ImGui::TextWrapped("%s — fit draft",title.c_str());
                if (tab.index<3 && !modelOnly) refitPlot=sst::ui::widgets::Checkbox("Residual overlay (model - measured)",&residualOverlay);
                if (ImGui::Button("Fit plot")) refitPlot=true;
                const float available=std::max(1.f,ImGui::GetContentRegionAvail().y-ImGui::GetStyle().FramePadding.y*2);
                if (tab.index==1) {
                    ImGui::TextUnformatted("Magnitude |Z|"); render(1,available*.5f-16);
                    ImGui::TextUnformatted("Phase (deg)"); render(2,available*.5f-16);
                } else render(tab.index,available);
                ImGui::EndTabItem();
            }
        }
        ImGui::EndTabBar();
    }
    ImGui::PopID();
    ImGui::PopID();
}
}
