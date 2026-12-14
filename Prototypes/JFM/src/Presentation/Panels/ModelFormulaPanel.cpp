#include "Presentation/Panels/ModelFormulaPanel.hpp"
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <sst/physics/coupled_diode.hpp>
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace SST::Prototypes::JFM {
using namespace sst::math::model;
namespace {
void tip(const char* text){if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("%s",text);}
const char* quality(Quality q){return q==Quality::Accepted?"accepted":q==Quality::Rejected?"rejected":"undetermined";}
bool bound(const char* id,double& value,bool lower) {
    ImGui::PushID(id);bool bounded=std::isfinite(value);bool changed=ImGui::Checkbox("##bounded",&bounded);
    tip(lower?"Enable lower bound (same unit as start)":"Enable upper bound (same unit as start)");
    if(changed)value=bounded?0:(lower?-INFINITY:INFINITY);
    ImGui::SameLine();
    if(bounded)changed|=sst::ui::widgets::LogControl("##value",&value,-323,308,"Bound in the parameter unit; Ctrl+click for exact typing");
    else ImGui::TextDisabled("Unbounded");
    ImGui::PopID();return changed;
}
}
ModelFormulaPanel::ModelFormulaPanel(Ref<JFMWorkspaceStore> s,Ref<JFMModelDocuments> m,Ref<UndoStack> u)
    :EditorWindow("ModelFormulaPanel","Model Formula",false),store(std::move(s)),models(std::move(m)),undo(std::move(u)),nodes(models,store){}
ModelFormulaPanel::~ModelFormulaPanel(){FinishGesture();}
void ModelFormulaPanel::FinishGesture(){if(grouped){auto& s=models->Session(project);s.gesture=false;
    if(s.compiling||(s.preview&&s.preview->coarse))models->RefinePreview(project);grouped=false;gesture=0;}}
void ModelFormulaPanel::Apply(JFMModelDraft draft) {
    if(!grouped&&(ImGui::IsAnyItemActive()||editorFocused)) {
        gesture=models->NextGesture();grouped=true;
        auto& session=models->Session(project);session.gesture=true;session.reference=session.preview;
    }
    auto result=models->Edit({project,std::move(draft),gesture});
    message=result?"":result.Error().technicalDetails;
    // Keep multiple changed controls in this frame on the same typed draft.
    models->Session(project).draft=store->GetModelDraft(project);
}
void ModelFormulaPanel::Parameters(const JFMModelDraft& draft) {
    auto parameters=draft.parameters;bool changed=false;
    const float height=std::min(250.f,(parameters.size()+1)*ImGui::GetFrameHeightWithSpacing()+6.f);
    if(ImGui::BeginTable("##parameters",7,ImGuiTableFlags_Borders|ImGuiTableFlags_ScrollX|ImGuiTableFlags_ScrollY|ImGuiTableFlags_Resizable,ImVec2(0,height))) {
        ImGui::TableSetupColumn("Parameter",ImGuiTableColumnFlags_WidthFixed,100);
        ImGui::TableSetupColumn("Unit",ImGuiTableColumnFlags_WidthFixed,85);
        for(const auto* name:{"Start","Lower","Upper"})ImGui::TableSetupColumn(name,ImGuiTableColumnFlags_WidthFixed,185);
        ImGui::TableSetupColumn("Free",ImGuiTableColumnFlags_WidthFixed,40);
        ImGui::TableSetupColumn("",ImGuiTableColumnFlags_WidthFixed,25);ImGui::TableHeadersRow();
        std::optional<std::size_t> remove;
        for(std::size_t i=0;i<parameters.size();++i) {
            auto& p=parameters[i];ImGui::PushID(int(std::uint32_t(p.id)));ImGui::TableNextRow();ImGui::TableNextColumn();
            char name[1025]{};std::strncpy(name,p.name.c_str(),sizeof(name)-1);ImGui::SetNextItemWidth(-1);
            if(ImGui::InputText("##name",name,sizeof(name),ImGuiInputTextFlags_NoUndoRedo)){p.name=name;changed=true;}
            tip("Formula symbol; stable ParameterId is preserved when renamed");ImGui::TableNextColumn();
            if(ImGui::BeginCombo("##unit",JFMUnitLabel(p.signature.unit).c_str())) {
                for(auto unit:{dimensionless,amp,volt,ohm,kelvin,jfmScale})if(ImGui::Selectable(JFMUnitLabel(unit).c_str(),unit==p.signature.unit)){p.signature.unit=unit;changed=true;}
                ImGui::EndCombo();
            }
            tip("SI unit; dimensions are validated on the worker");ImGui::TableNextColumn();
            changed|=sst::ui::widgets::LogControl("##start",&p.value,-323,308,"Start in the Unit column; mantissa x 10^exponent. Ctrl+click for exact typing");
            ImGui::TableNextColumn();changed|=bound("lower",p.lower,true);
            ImGui::TableNextColumn();changed|=bound("upper",p.upper,false);
            ImGui::TableNextColumn();changed|=ImGui::Checkbox("##free",&p.free);tip("Free: optimize; fixed: hold the start value");
            ImGui::TableNextColumn();if(ImGui::SmallButton("X"))remove=i;tip("Remove this parameter; update its formula references");ImGui::PopID();
        }
        if(remove){parameters.erase(parameters.begin()+*remove);changed=true;}ImGui::EndTable();
    }
    if(ImGui::Button("Add parameter")&&parameters.size()<Limits::parameters) {
        std::uint32_t next=0;for(const auto& p:parameters)next=std::max(next,std::uint32_t(p.id)+1);
        Parameter p;p.id=ParameterId(next);p.name="p"+std::to_string(next);p.value=1;parameters.push_back(p);changed=true;
    }
    tip("Add a dimensionless parameter, then set its unit, start and bounds");
    if(changed){auto next=draft;next.parameters=std::move(parameters);Apply(std::move(next));}
}
void ModelFormulaPanel::RenderContent() {
    const auto active=store->GetActiveProjectHandle();if(active!=project){FinishGesture();project=active;}
    auto& session=models->Session(project);
    if(!session.draft) {
        if(ImGui::Button("Create model"))Apply(DefaultJFMModelDraft());
        tip("Create a JFM diode draft; builtin fitting keeps its existing path");return;
    }
    const auto& d=*session.draft;
    const bool readOnly=d.loadStatus!=ErrorCode::Ok;
    if(readOnly)ImGui::TextWrapped("Read-only model: %s",d.diagnostic.c_str());
    if(d.text!=shown){editor.LoadText(d.text);shown=d.text;}
    editor.SetReadOnly(readOnly);
    ImGui::Text("Draft r%llu | Compiled r%llu%s",d.revision,session.valid?session.valid->model.revision:0,session.compiling?" | Compiling...":"");
    if(session.completion)ImGui::Text("Compile: %.3f ms",session.completion->compileMs);
    if(!session.viewedRun.empty()) {
        ImGui::Text("Stored run: %s",session.viewedRun.c_str());ImGui::SameLine();
        if(ImGui::Button("Back to live"))models->BackToLive(project);
    }
    ImGui::TextUnformatted("Formula I [A]");
    const auto frame=editor.Render("##formula",ImVec2(-1,115));editorFocused=frame.focused;
    tip("Inputs V [V], T [K]. + - * / ^, exp/expm1/log/log1p/sqrt/pow. Units: 1e-3[A]. Optional: let name = expression;");
    if(frame.changed){shown=editor.Text();auto next=*session.draft;next.text=shown;next.authoredIR.reset();Apply(std::move(next));}
    {   // Compile diagnostic of the text on screen as a line marker (byte offsets -> line); stale results are not shown.
        std::vector<sst::ui::Diagnostic> markers;
        if(!session.compiling&&session.completion&&session.completion->diagnostic&&!session.draft->authoredIR&&session.draft->text==editor.Text()) {
            const auto& diag=*session.completion->diagnostic;
            markers.push_back({sst::ui::PositionOfByte(editor.Text(),diag.source.begin).line0,sst::ui::Severity::Error,diag.message});
        }
        auto key=std::to_string(editor.Revision())+(markers.empty()?"":markers.front().message);
        if(key!=markerKey){editor.SetDiagnostics(editor.Revision(),markers);markerKey=std::move(key);}
    }
    if(ImGui::CollapsingHeader("Diode blocks and syntax")) {
        ImGui::TextWrapped("jfm_2p, jfm_rs, jfm_rsh, jfm_4p, jfm_photo, jfm_rs_photo, jfm_rsh_photo, jfm_5p, jfm_6p, jfm_7p: (V,T,I0,A[,Rs][,Rsh][,alpha,Rsh2][,Iph]).");
        ImGui::TextWrapped("coupled(V,T,I01,n1,I02,n2,Rs,Rsh,Iph): two diodes in one implicit equation. Scalar output must have unit A.");
        ImGui::BeginDisabled(readOnly);
        if(ImGui::Button("Use coupled preset")) {
            auto next=*session.draft;next.authoredIR=sst::physics::coupledDiodeDefinition();next.parameters=next.authoredIR->parameters;
            next.text="coupled(V, T, I01, n1, I02, n2, Rs, Rsh, Iph)";Apply(std::move(next));
        }
        ImGui::EndDisabled();
    }
    // Fixed-height diagnostics keep the editor and curve visible during typing.
    ImGui::BeginChild("##diagnostic",ImVec2(0,42),ImGuiChildFlags_Borders);
    if(session.nodeDiagnostic||(!session.compiling&&session.completion&&session.completion->diagnostic)) {
        const auto& diag=session.nodeDiagnostic?*session.nodeDiagnostic:*session.completion->diagnostic;
        if(session.draft->authoredIR||session.nodeDiagnostic)
            ImGui::TextWrapped("Node %u [%u..%u] %s",std::uint32_t(diag.node),diag.source.begin,diag.source.end,diag.message.c_str());
        else ImGui::TextWrapped("[%u..%u] %s",diag.source.begin,diag.source.end,diag.message.c_str());
    }else ImGui::TextDisabled(session.compiling?"Checking draft; previous curve remains visible":"Model ready");
    ImGui::EndChild();
    if(ImGui::CollapsingHeader("Model nodes"))nodes.Render(project,session,readOnly);else nodes.Deactivate();
    ImGui::BeginDisabled(readOnly);Parameters(*session.draft);
    double sigma=session.draft->sigmaA;int samples=session.draft->samples;bool settingsChanged=false;
    settingsChanged|=sst::ui::widgets::LogValue("Measured sigma [A]",&sigma,-15,3,"Absolute measured Gaussian sigma; 0 means unknown, scientific quality remains undetermined");
    settingsChanged|=sst::ui::widgets::Int("MC samples",&samples,10,1,30000,"Number of samples, 1 to 30000");
    if(settingsChanged){auto settings=*session.draft;settings.sigmaA=sigma;settings.samples=samples;Apply(std::move(settings));}
    ImGui::EndDisabled();
    const bool ready=session.valid&&session.draft&&session.valid->model.revision==session.draft->revision&&!session.compiling&&
        (!session.completion||!session.completion->diagnostic)&&session.viewedRun.empty()&&!session.runBusy;
    ImGui::BeginDisabled(!ready);
    if(ImGui::Button("Fit model")){auto result=models->Run(project,false);message=result?"":result.Error().technicalDetails;}
    tip(ready?"Fit the compiled revision against the selected current curve":"Wait for a valid current draft and return to live");ImGui::SameLine();
    if(ImGui::Button("MC model")){auto result=models->Run(project,true);message=result?"":result.Error().technicalDetails;}
    tip(ready?"Fit and Monte Carlo through the native runtime job":"Wait for a valid current draft and return to live");ImGui::EndDisabled();ImGui::SameLine();
    ImGui::BeginDisabled(!session.runBusy);
    if(ImGui::Button("Cancel model run"))models->Cancel(project);tip(session.runBusy?"Cancel fit/MC cooperatively; completed runs remain available":"No model run is active");ImGui::EndDisabled();
    ImGui::TextWrapped("%s",message.empty()?session.status.c_str():message.c_str());
    if(session.result) {
        const auto& r=session.result->fit;
        ImGui::Text("Backend: %s",r.backend.c_str());
        if(!r.fallbackReason.empty())ImGui::TextWrapped("Backend reason: %s",r.fallbackReason.c_str());
        ImGui::Text("Run r%llu: chi2 %.6g, iterations %d, quality %s",r.revision,r.chiSquared,r.iterations,quality(r.acceptance.quality));
        ImGui::Text("MC: %zu samples",session.result->monteCarlo.samples.size());
    }
    if(ImGui::CollapsingHeader("Stored model runs")) {
        const auto version=store->GetProjectRevision(project);
        if(!runArchive||archiveProject!=project||archiveVersion!=version) {
            runArchive=store->GetProjectSnapshot(project);archiveProject=project;archiveVersion=version;
        }
        const auto& snapshot=*runArchive;
        for(const auto& run:snapshot.runtimeRuns) {
            ImGui::PushID(run.id.c_str());const auto label=run.id+" / r"+std::to_string(run.revision)+(run.revision==session.draft->revision?" (current)":" (older model)");
            if(ImGui::Selectable(label.c_str(),session.viewedRun==run.id))models->ViewRun(project,run.id);
            if(session.viewedRun==run.id) {
                ImGui::Text("chi2 %.6g | %s | MC %zu",run.chiSquared,quality(run.acceptance.quality),run.population?run.population->samples.size():0);
                auto model=std::find_if(snapshot.runtimeModels.begin(),snapshot.runtimeModels.end(),[&](const auto& m){return m.id==run.modelId&&m.revision==run.revision;});
                if(model!=snapshot.runtimeModels.end()) {
                    auto parameters=model->definition.parameters;std::sort(parameters.begin(),parameters.end(),[](const auto& a,const auto& b){return a.id<b.id;});
                    for(std::size_t i=0;i<parameters.size()&&i<run.parameters.size();++i)
                        ImGui::Text("%s = %.7g %s",parameters[i].name.c_str(),run.parameters[i],JFMUnitLabel(parameters[i].signature.unit).c_str());
                }
            }
            ImGui::PopID();
        }
    }
    if(grouped&&!ImGui::IsAnyItemActive()&&!editorFocused)FinishGesture();
    // Inside the editor the widget hands Ctrl+Z / Ctrl+Shift+Z / Ctrl+Y over (and locks the keys); elsewhere in the panel Ctrl+Z.
    auto history=frame.history;
    if(history==sst::ui::HistoryAction::None&&ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)&&ImGui::GetIO().KeyCtrl&&
        ImGui::IsKeyPressed(ImGuiKey_Z,false))history=ImGui::GetIO().KeyShift?sst::ui::HistoryAction::Redo:sst::ui::HistoryAction::Undo;
    if(history!=sst::ui::HistoryAction::None) {
        FinishGesture();if(history==sst::ui::HistoryAction::Redo)(void)undo->Redo();else (void)undo->Undo();
    }
}
}
