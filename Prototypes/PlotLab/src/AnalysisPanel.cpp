#include "AnalysisPanel.hpp"
#include <sst/ui/Plot/UiStyle.hpp>
#include "Core/Platform/NativeFileDialog.hpp"
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <sst/ui/Plot/ImPlotRenderer.hpp>
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <set>
#include <numeric>

namespace SST::Prototypes::PlotLab {
namespace w=sst::ui::widgets;
namespace {
bool ParameterControl(const char* label,double& value,const std::string& units) {
    // Owner 12-10: one plain number field; the mantissa x 10^exp pair read as a log scale. Drag steps 1 % of the value.
    const auto tip="Physical value"+plot::UnitSuffix(units)+". Drag, or Ctrl+click and type a number such as 1e-3.";
    const auto caption=std::string(label)+plot::UnitSuffix(units);
    const float speed=value!=0 && std::isfinite(value)?static_cast<float>(std::abs(value)*.01):.01f;
    return w::Double(caption.c_str(),&value,speed,"%.6g",tip.c_str());
}
plot::Color IdentityColor(const std::string& id) {
    std::uint32_t hash=2166136261u;for(unsigned char c:id)hash=(hash^c)*16777619u;
    constexpr plot::Color colors[]={{.15f,.65f,.95f,1},{.95f,.5f,.15f,1},{.3f,.75f,.4f,1},{.7f,.4f,.85f,1},{.85f,.3f,.5f,1}};
    return colors[hash%std::size(colors)];
}
bool SourcePicker(const pl::Project& project,const char* label,pl::Id& selected,std::optional<pl::Id> worksheet={}) {
    bool changed=false;const auto found=project.objects().find(selected);const auto caption=found==project.objects().end()?"Choose source":found->second->name.c_str();
    const bool noSheet=worksheet && !*worksheet;ImGui::BeginDisabled(noSheet);
    if(w::BeginCombo(label,caption,0,noSheet?"Choose a worksheet first.":"Choose a source with its physical units. Source data remains unchanged.")) {
        if(worksheet && ImGui::Selectable("None",selected==0)){selected=0;changed=true;}
        for(const auto& [id,object]:project.objects()) {
            const auto* column=std::get_if<pl::Column>(&object->data);
            if(!worksheet?!std::holds_alternative<pl::Worksheet>(object->data):!column || object->parent!=*worksheet || column->values().index()!=0)continue;
            ImGui::PushID(static_cast<int>(id));
            if(ImGui::Selectable((object->name+(column?plot::UnitSuffix(column->units):"")).c_str(),selected==id)){selected=id;changed=true;}
            ImGui::PopID();
        }w::EndCombo();
    }ImGui::EndDisabled();return changed;
}
}
bool AnalysisParameterRows(std::vector<pl::AnalysisParameter>& parameters,bool local,const std::vector<double>* errors) {
    bool changed=false;
    const float em=ImGui::GetFontSize(),height=(parameters.size()+1)*ImGui::GetFrameHeightWithSpacing()+ImGui::GetStyle().ScrollbarSize;
    const float nameWidth=std::max(5*em,std::accumulate(parameters.begin(),parameters.end(),0.f,[](float width,const auto& p){return std::max(width,ImGui::CalcTextSize((p.name+plot::UnitSuffix(p.units)).c_str()).x);}));
    const float numeric=6*em,small=3.5f*em;
    const float required=nameWidth+numeric*4+small*2+14*ImGui::GetStyle().CellPadding.x;
    if(ImGui::BeginTable("Parameters",7,ImGuiTableFlags_BordersInnerH|ImGuiTableFlags_ScrollX|ImGuiTableFlags_SizingFixedFit,{0,height},std::max(required,ImGui::GetContentRegionAvail().x))) {
        ImGui::TableSetupColumn("Name",ImGuiTableColumnFlags_WidthFixed,nameWidth);
        ImGui::TableSetupColumn("Value",ImGuiTableColumnFlags_WidthStretch,1);
        ImGui::TableSetupColumn("Fixed",ImGuiTableColumnFlags_WidthFixed,small);
        ImGui::TableSetupColumn("Shared",ImGuiTableColumnFlags_WidthFixed,small);
        ImGui::TableSetupColumn("Lower",ImGuiTableColumnFlags_WidthFixed,numeric);
        ImGui::TableSetupColumn("Upper",ImGuiTableColumnFlags_WidthFixed,numeric);
        ImGui::TableSetupColumn("Error",ImGuiTableColumnFlags_WidthFixed,numeric);ImGui::TableHeadersRow();
        for(auto& p:parameters) {
            ImGui::PushID(p.name.c_str());ImGui::TableNextRow();ImGui::TableNextColumn();const auto name=p.name+plot::UnitSuffix(p.units);ImGui::TextUnformatted(name.c_str());if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",name.c_str());
            ImGui::BeginDisabled(local && p.shared);
            ImGui::TableNextColumn();ImGui::SetNextItemWidth(-1);if(ImGui::DragScalar("##start",ImGuiDataType_Double,&p.start,.01f,nullptr,nullptr,"%.6g")) {
                if(p.lower<=p.upper)p.start=std::clamp(p.start,p.lower,p.upper);
                changed=true;
            }
            ImGui::TableNextColumn();changed|=ImGui::Checkbox("##fixed",&p.fixed);if(ImGui::IsItemHovered())ImGui::SetTooltip("Keep this parameter fixed at its start.");
            ImGui::TableNextColumn();ImGui::BeginDisabled(local);changed|=ImGui::Checkbox("##shared",&p.shared);if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Shared scope and shared values are edited in the main parameter table. Local parameters may have different starts and bounds here.");ImGui::EndDisabled();
            ImGui::BeginDisabled(p.fixed);ImGui::TableNextColumn();ImGui::SetNextItemWidth(-1);changed|=ImGui::DragScalar("##lower",ImGuiDataType_Double,&p.lower,.01f,nullptr,nullptr,"%.6g");
            ImGui::TableNextColumn();ImGui::SetNextItemWidth(-1);changed|=ImGui::DragScalar("##upper",ImGuiDataType_Double,&p.upper,.01f,nullptr,nullptr,"%.6g");ImGui::EndDisabled();ImGui::EndDisabled();ImGui::TableNextColumn();if(errors && errors->size()==parameters.size()){const auto j=static_cast<std::size_t>(&p-parameters.data());ImGui::Text("%.4g",(*errors)[j]);}else ImGui::TextUnformatted("--");ImGui::PopID();
        }ImGui::EndTable();
    }return changed;
}
void AnalysisFitStatus(const AnalysisStatus& status) {
    if(status.stage==AnalysisStage::Failed)ImGui::TextWrapped("Fit failed: %s",status.message.empty()?"unavailable":status.message.c_str());
    else if(!status.preview)ImGui::TextUnformatted("No fit yet");
}
void AnalysisPanel::Run(bool preview) {
    try {
        if(recipe.id.empty())recipe.id="analysis-"+std::to_string(recipe.yColumn);
        recipe.settings.includeCurves=true;
        (void)controller.Submit(recipe,userModel,preview);message.clear();
    } catch(const std::exception& error) {message=error.what();}
}
void AnalysisPanel::Draw() {
    plot::CompactStyle compact("Curve and residual columns");
    DrawBatch();
    if(!open)return;
    ImGui::PushID(this);
    ImGui::SetNextWindowSize({1000,540},ImGuiCond_FirstUseEver);
    const auto display=ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowSizeConstraints({std::min(900.f,display.x),std::min(500.f,display.y)},display);
    if(!ImGui::Begin("Scientific analysis",&open)) {ImGui::End();ImGui::PopID();return;}
    controller.Poll();bool changed=false;auto& project=*controller.document.project;
    if(linkedOutput && !project.objects().contains(linkedOutput))linkedOutput=0;
    const float layoutWidth=ImGui::GetContentRegionAvail().x;
    if(!ImGui::BeginTable("Analysis layout",2,ImGuiTableFlags_Resizable|ImGuiTableFlags_SizingStretchProp)){ImGui::End();ImGui::PopID();return;}
    ImGui::TableSetupColumn("Settings",ImGuiTableColumnFlags_WidthStretch,static_cast<float>(recipe.settingsFraction));ImGui::TableSetupColumn("Preview",ImGuiTableColumnFlags_WidthStretch,static_cast<float>(1-recipe.settingsFraction));
    ImGui::TableNextRow();ImGui::TableNextColumn();const double fraction=std::clamp(double(ImGui::GetContentRegionAvail().x/layoutWidth),.1,.9);if(std::abs(fraction-recipe.settingsFraction)>.01){recipe.settingsFraction=fraction;++stateRevision;}ImGui::BeginChild("Analysis settings",{0,0});
    if(w::BeginCombo("Linked output",linkedOutput?project.object(linkedOutput).name.c_str():"New analysis",0,"Edit a saved Manual operation; its output IDs stay unchanged.")) {
        if(ImGui::Selectable("New analysis",!linkedOutput)){linkedOutput=0;++stateRevision;}
        for(const auto& [id,o]:project.objects())if(const auto* col=std::get_if<pl::Column>(&o->data);col && col->producer)
            for(const auto& out:col->producer->outputs)if(out.column==id && out.channel==pl::DerivedChannel::Values) {
                ImGui::PushID(static_cast<int>(id));if(ImGui::Selectable(o->name.c_str(),linkedOutput==id))OpenLinked(id);ImGui::PopID();
            }
        w::EndCombo();
    }
    auto picker=[&](const char* label,pl::Id& selected,bool sheet) {
        if(SourcePicker(project,label,selected,sheet?std::nullopt:std::optional<pl::Id>{recipe.worksheet})){changed=true;if(sheet || &selected!=&recipe.sigmaColumn)recipe.graphCurve=0;if(sheet)recipe.xColumn=recipe.yColumn=recipe.sigmaColumn=0;}
    };
    ImGui::BeginDisabled(linkedOutput!=0);picker("Worksheet",recipe.worksheet,true);ImGui::EndDisabled();
    picker("Physical X",recipe.xColumn,false);
    if(linkedOutput) {
        const auto saved=std::get<pl::Column>(project.object(linkedOutput).data).producer;
        ImGui::BeginDisabled(recipe.xColumn==saved->recipe.xColumn);
        if(ImGui::Button("Change X"))try {controller.document.UpdateDerived(linkedOutput,recipe);message.clear();}catch(const std::exception& e){message=e.what();}
        ImGui::EndDisabled();if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Explicitly replace the saved X dependency after worksheet, row count and units validation.");
    }
    ImGui::BeginDisabled(linkedOutput!=0);picker("Signal Y",recipe.yColumn,false);
    const char* names[]={"Linear fit","Exponential + baseline","Gaussian + baseline","User model","Interpolate","Smoothing","Smoothing","Constant baseline","Linear baseline","Derivative dY/dX","Cumulative integral","Peak locations / FWHM","Extrapolate (linear endpoints)","Multi-peak fit","Polynomial fit","Sine fit","Cosine fit","Logarithmic fit","Power fit","Lorentzian fit","FFT","Taylor expansion of fitted function","Sigmoid (Boltzmann)"};
    const auto selected=static_cast<int>(recipe.settings.operation);
    if(w::BeginCombo("Operation",names[selected],0,"Choose an operation; its Method list contains only applicable methods.")) {
        for(int i=0;i<int(std::size(names));++i)if(i!=int(pl::ScientificOperation::SavitzkyGolay5)) {
            if(ImGui::Selectable(names[i],i==selected || (i==int(pl::ScientificOperation::Mean3) && selected==int(pl::ScientificOperation::SavitzkyGolay5)))) {
                recipe.settings.operation=static_cast<pl::ScientificOperation>(i);recipe.settings.method=pl::AnalysisMethod::Default;recipe.settings.methodVersion=2;recipe.settings.logX=recipe.settings.logY=false;recipe.settings.fitAxisScale=recipe.settings.fitLogX=recipe.settings.fitLogY=false;recipe.settings.derivativeOrder=1;recipe.settings.parameters.clear();recipe.settings.anchors.clear();recipe.settings.targetX.clear();recipe.settings.weights=pl::WeightSemantics::Unweighted;recipe.settings.acknowledgeExtrapolation=false;recipe.globalInputs.clear();changed=true;
            }
        }w::EndCombo();
    }
    ImGui::EndDisabled();
    auto units=[&](pl::Id id) {auto it=project.objects().find(id);return it!=project.objects().end() && std::holds_alternative<pl::Column>(it->second->data)?std::get<pl::Column>(it->second->data).units:std::string{};};
    if(recipe.settings.operation==pl::ScientificOperation::Taylor){int model=static_cast<int>(recipe.settings.taylorModel);if(w::BeginCombo("Fitted function",names[std::clamp(model,0,static_cast<int>(std::size(names))-1)])){for(int i=0;i<static_cast<int>(std::size(names));++i){const auto candidate=static_cast<pl::ScientificOperation>(i);if(!pl::isAnalysisFit(candidate) || candidate==pl::ScientificOperation::Taylor || candidate==pl::ScientificOperation::MultiPeakFit || candidate==pl::ScientificOperation::BoltzmannFit)continue;if(ImGui::Selectable(names[i],i==model)){recipe.settings.taylorModel=candidate;recipe.settings.parameters.clear();changed=true;}}w::EndCombo();}changed|=w::Int("Order",&recipe.settings.order,1,0,32,"Taylor order about x0, from the fitted built-in function.");changed|=w::Double("x0",&recipe.settings.x0,.01f,"%.8g","Expansion centre in X units.");}
    if((recipe.settings.operation==pl::ScientificOperation::PolynomialFit || (recipe.settings.operation==pl::ScientificOperation::Taylor && recipe.settings.taylorModel==pl::ScientificOperation::PolynomialFit)) && w::Int("Degree",&recipe.settings.degree,1,0,64,"Polynomial degree; coefficients a0 + a1 X + ... in ascending order.")){recipe.settings.parameters.clear();changed=true;}
    if(recipe.settings.operation==pl::ScientificOperation::SineFit || recipe.settings.operation==pl::ScientificOperation::CosineFit)
        changed|=w::Checkbox("FFT initial guess",&recipe.settings.autoInitialGuess,"Estimate baseline, amplitude, angular frequency and phase from uniformly spaced data. Disable to use edited starts.");
    if(recipe.settings.operation==pl::ScientificOperation::FFT){changed|=w::Combo("Spectrum",&recipe.settings.spectrum,"Amplitude\0Phase [rad]\0Power (amplitude squared)\0");changed|=w::Combo("Window",&recipe.settings.window,"Rectangular\0Hann\0Hamming\0");}
    if(recipe.settings.operation==pl::ScientificOperation::MultiPeakFit) {
        if(recipe.settings.peaks.empty())recipe.settings.peaks={{"peak1",pl::PeakShape::Gaussian}};
        ImGui::BeginDisabled(recipe.settings.peaks.size()>=32);if(ImGui::SmallButton("Add peak")){
            std::set<std::string> ids;for(const auto& peak:recipe.settings.peaks)ids.insert(peak.id);std::size_t index=1;while(ids.contains("peak"+std::to_string(index)))++index;
            recipe.settings.peaks.push_back({"peak"+std::to_string(index),pl::PeakShape::Gaussian});recipe.settings.parameters.clear();changed=true;
        }ImGui::EndDisabled();
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Add a named component; a fit supports at most 32 peaks.");
        ImGui::SameLine();ImGui::BeginDisabled(recipe.settings.peaks.size()<=1);if(ImGui::SmallButton("Remove last peak")){recipe.settings.peaks.pop_back();recipe.settings.parameters.clear();changed=true;}ImGui::EndDisabled();
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Remove the last component; at least one component is required.");
        for(auto& peak:recipe.settings.peaks) {ImGui::PushID(peak.id.c_str());auto shape=static_cast<int>(peak.shape);if(w::Combo(peak.id.c_str(),&shape,"Gaussian\0Lorentzian\0Voigt\0Asymmetric (split Gaussian)\0",-1,"Height-normalized component; widths are sigma or Lorentzian HWHM in physical X units.")){peak.shape=static_cast<pl::PeakShape>(shape);recipe.settings.parameters.clear();changed=true;}ImGui::PopID();}
    }
    if(pl::isAnalysisFit(recipe.settings.operation) && !pl::usesUserAnalysisModel(recipe.settings)) {
        int space=recipe.settings.fitAxisScale || recipe.settings.fitLogX || recipe.settings.fitLogY?1:0;
        if(w::Combo("Fit space",&space,"Data\0Axis scale (explicit transforms)\0",-1,"Fit settings are independent of graph display axes.")) {
            recipe.settings.fitAxisScale=space!=0;recipe.settings.fitLogX=recipe.settings.fitLogY=false;recipe.settings.parameters.clear();changed=true;
        }
        ImGui::BeginDisabled(!space);
        bool spaceChanged=w::Checkbox("Fit log10(X)",&recipe.settings.fitLogX,"Fit in decades of X; independent of graph axis display.");
        spaceChanged|=w::Checkbox("Fit log10(Y)",&recipe.settings.fitLogY,"Fit in decades of Y; R2 and residuals use this space. Sigma is transformed by sigma/(Y ln 10).");
        ImGui::EndDisabled();
        if(spaceChanged){recipe.settings.fitAxisScale=true;recipe.settings.parameters.clear();changed=true;}
        changed|=w::Checkbox("Monotonic branch",&recipe.settings.monotonicBranch,"Require one direction of X; choose source rows without sorting.");
        int first=int(recipe.settings.rowFrom)+1,last=recipe.settings.rowTo?int(recipe.settings.rowTo)+1:0;
        changed|=w::Int("First branch row",&first,1,1,100000000);changed|=w::Int("Last branch row (0 = all)",&last,1,0,100000000);
        recipe.settings.rowFrom=std::size_t(first-1);recipe.settings.rowTo=last?std::size_t(last-1):0;
    }
    const bool fit=pl::isAnalysisFit(recipe.settings.operation);
    if(fit) {
        if(recipe.settings.operation==pl::ScientificOperation::ExponentialFit || recipe.settings.operation==pl::ScientificOperation::BoltzmannFit)
            changed|=w::Checkbox("Initial guess from range",&recipe.settings.autoInitialGuess,"Estimate free parameters from included points in the selected range. Fixed parameters keep their entered values.");
        for(bool x:{true,false}) {auto& target=x?recipe.settings.findXAtY:recipe.settings.findYAtX;bool enabled=target.has_value();
            if(w::Checkbox(x?"Find X":"Find Y",&enabled,x?"First crossing of the fit in the selected range. Undefined for flat fits or no crossing.":"Evaluate the fit within the selected range; inputs and outputs use physical units.")){target=enabled?std::optional(0.):std::nullopt;changed=true;}
            if(target)changed|=ParameterControl(x?"At Y":"At X",*target,units(x?recipe.yColumn:recipe.xColumn));
        }
        auto weights=static_cast<int>(recipe.settings.weights);
        changed|=w::Combo("Weights",&weights,"Unweighted\0Absolute Y sigma\0Relative Y sigma\0",-1,"Sigma is a positive standard deviation in Y units. Relative covariance is scaled by objective / degrees of freedom.");
        recipe.settings.weights=static_cast<pl::WeightSemantics>(weights);
        if(weights)picker("Sigma Y",recipe.sigmaColumn,false);
        if(recipe.settings.parameters.empty())try{recipe.settings.parameters=pl::defaultAnalysisParameters(recipe.settings,units(recipe.xColumn),units(recipe.yColumn));}catch(const std::exception& e){message=e.what();}
        if(pl::usesUserAnalysisModel(recipe.settings)) {
            ImGui::Text("User model: %s (v%u)",recipe.settings.userModelId.c_str(),recipe.settings.modelVersion);
            ImGui::BeginDisabled(!controller.document.PythonTrusted());
            if(ImGui::Button("Load Python model..."))try{if(auto path=OpenFileDialog({"Named Python model","py"})){auto next=recipe;auto model=PythonBinding::LoadUserAnalysisModel(controller.document,path->Native(),next);if(recipe.settings.operation==pl::ScientificOperation::Taylor){next.settings.operation=pl::ScientificOperation::Taylor;next.settings.taylorModel=pl::ScientificOperation::UserFit;}recipe=std::move(next);userModel=std::move(model);changed=true;message.clear();}}catch(const std::exception& e){message=e.what();}
            ImGui::EndDisabled();
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Trust this project in the worksheet Python tools first. The file defines a NamedModel called model and explicit parameters. It runs only when you load it.");
        }
        const auto& preview=controller.Status().preview;const std::vector<double>* errors=preview && !preview->items.empty() && preview->items.front().result->settings.operation==recipe.settings.operation?&preview->items.front().result->standardErrors:nullptr;changed|=AnalysisParameterRows(recipe.settings.parameters,false,errors);
        if(ImGui::Button("Global datasets..."))OpenGlobal();
        ImGui::TextWrapped("Global: shared parameters across datasets. Batch: independent parameters for each dataset.");
        ImGui::Text("%zu additional global datasets",recipe.globalInputs.size());
        if(!recipe.globalInputs.empty() && ImGui::SmallButton("Use single dataset")){recipe.globalInputs.clear();changed=true;}
    }
    for(int side=0;side<2;++side) {
        auto& bound=side?recipe.settings.xTo:recipe.settings.xFrom;bool enabled=bound.has_value();
        const char* label=side?"Limit X to":"Limit X from";
        if(w::Checkbox(label,&enabled,"Inclusive physical X range; all samples are used when disabled.")) {bound=std::nullopt;if(enabled){double initial=0;const auto found=project.objects().find(recipe.xColumn);if(found!=project.objects().end())if(const auto* c=std::get_if<pl::Column>(&found->second->data))if(const auto* x=std::get_if<std::vector<double>>(&c->values())){bool first=true;for(double v:*x)if(std::isfinite(v)){if(first || (side?v>initial:v<initial))initial=v;first=false;}}bound=initial;}changed=true;}
        if(enabled) {ImGui::PushID(side);changed|=ParameterControl("X",*bound,units(recipe.xColumn));ImGui::PopID();}
    }
    const auto op=recipe.settings.operation;
    const bool smoothing=op==pl::ScientificOperation::Mean3 || op==pl::ScientificOperation::SavitzkyGolay5;
    if(smoothing || op==pl::ScientificOperation::Differentiate || op==pl::ScientificOperation::Integrate || op==pl::ScientificOperation::Interpolate) {
        auto& s=recipe.settings;int method=0;bool methodChanged=false;
        if(s.methodVersion==1){ImGui::TextWrapped("Legacy method v1: saved calculations retain their original gap and output policy.");if(ImGui::Button("Use current method")){s.methodVersion=2;changed=true;}}
        if(smoothing) {
            method=s.method==pl::AnalysisMethod::Default?(op==pl::ScientificOperation::SavitzkyGolay5?1:0):s.method==pl::AnalysisMethod::MovingMean?2:s.method==pl::AnalysisMethod::MovingMedian?3:4;
            if(w::Combo("Method",&method,"Mean3\0SG5 (uniform X)\0Moving mean\0Moving median\0Local polynomial (QR)\0")) {
                s.method=method<2?pl::AnalysisMethod::Default:method==2?pl::AnalysisMethod::MovingMean:method==3?pl::AnalysisMethod::MovingMedian:pl::AnalysisMethod::LocalPolynomial;
                s.operation=method==1?pl::ScientificOperation::SavitzkyGolay5:pl::ScientificOperation::Mean3;methodChanged=true;
            }
        } else if(op==pl::ScientificOperation::Differentiate) {
            method=s.method==pl::AnalysisMethod::LocalPolynomial?1:0;
            if(w::Combo("Method",&method,"3-point (default)\0Local polynomial (QR)\0")){s.method=method?pl::AnalysisMethod::LocalPolynomial:pl::AnalysisMethod::ThreePoint;if(!method)s.derivativeOrder=1;methodChanged=true;}
        } else if(op==pl::ScientificOperation::Interpolate) {
            method=s.method==pl::AnalysisMethod::Pchip?1:0;
            if(w::Combo("Method",&method,"Linear (default)\0PCHIP\0")){s.method=method?pl::AnalysisMethod::Pchip:pl::AnalysisMethod::Linear;methodChanged=true;}
        } else {if(w::BeginCombo("Method","Trapezoid")){if(ImGui::Selectable("Trapezoid",true)){s.method=pl::AnalysisMethod::Trapezoid;methodChanged=true;}w::EndCombo();}}
        if(methodChanged){s.methodVersion=2;changed=true;}
        ImGui::BeginDisabled(s.methodVersion==1);
        if((smoothing && s.method!=pl::AnalysisMethod::Default) || s.method==pl::AnalysisMethod::LocalPolynomial) {
            if(w::Int("Window [points]",&s.smoothingWindow,2,3,10001,"Odd number; local windows never cross masked or empty rows.")){if(s.smoothingWindow%2==0)++s.smoothingWindow;changed=true;}
        }
        if(s.method==pl::AnalysisMethod::LocalPolynomial)changed|=w::Int("Polynomial degree",&s.degree,1,0,3,"Centred/scaled least squares solved by Householder QR.");
        if(smoothing){changed|=w::Checkbox("Use ln(X)",&s.logX,"Positive X only; output retains the original physical X.");changed|=w::Checkbox("Use ln(Y)",&s.logY,"Positive Y only; result is transformed back to Y units.");ImGui::BeginDisabled(linkedOutput!=0);changed|=w::Checkbox("Difference column",&s.difference,"Original minus smoothed in Y units; create a new analysis to change the saved output columns.");ImGui::EndDisabled();}
        if(op==pl::ScientificOperation::Differentiate && s.method==pl::AnalysisMethod::LocalPolynomial)changed|=w::Int("Derivative order",&s.derivativeOrder,1,1,2);
        if(op==pl::ScientificOperation::Integrate) {
            int baseline=static_cast<int>(s.integralBaseline);if(w::Combo("Baseline",&baseline,"None\0Line between range ends\0")){s.integralBaseline=static_cast<pl::IntegralBaseline>(baseline);changed=true;}
            changed|=w::Checkbox("Absolute area",&s.absoluteArea,"Integrate |Y - baseline|, splitting intervals at zero crossings.");
            ImGui::BeginDisabled(linkedOutput!=0);picker("Y uncertainty",recipe.sigmaColumn,false);ImGui::EndDisabled();
            if(linkedOutput && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Create a new analysis to change its uncertainty input and output columns.");
            ImGui::TextWrapped("Independent point errors; a worksheet Y-error column is used automatically when no explicit column is selected.");
        }
        ImGui::EndDisabled();
    }
    const bool peakBaseline=op==pl::ScientificOperation::Peaks || op==pl::ScientificOperation::MultiPeakFit;
    if(peakBaseline) {bool linear=recipe.settings.anchors.size()==2;if(w::Checkbox("Linear peak baseline",&linear,"Off uses a constant anchor; on uses two physical X/Y anchors.")){recipe.settings.anchors.resize(linear?2:1);changed=true;}if(recipe.settings.anchors.empty())recipe.settings.anchors.resize(1);}
    if(op==pl::ScientificOperation::ConstantBaseline || op==pl::ScientificOperation::LinearBaseline || peakBaseline) {
        if(!peakBaseline)recipe.settings.anchors.resize(op==pl::ScientificOperation::ConstantBaseline?1:2);
        for(std::size_t i=0;i<recipe.settings.anchors.size();++i) {
            ImGui::PushID(static_cast<int>(i));changed|=ParameterControl("Anchor X",recipe.settings.anchors[i].first,units(recipe.xColumn));changed|=ParameterControl("Anchor Y",recipe.settings.anchors[i].second,units(recipe.yColumn));ImGui::PopID();
        }
    }
    if(op==pl::ScientificOperation::Interpolate || op==pl::ScientificOperation::Extrapolate) {
        bool gridChanged=recipe.settings.targetX.empty();
        if(op==pl::ScientificOperation::Extrapolate) {
            ImGui::TextWrapped("Warning: outside the measured domain, linear endpoint slopes predict unmeasured values. Choose an explicit output range.");
            if(!recipe.settings.outputFrom)recipe.settings.outputFrom=0;if(!recipe.settings.outputTo)recipe.settings.outputTo=1;
            gridChanged|=ParameterControl("Output from X",*recipe.settings.outputFrom,units(recipe.xColumn));gridChanged|=ParameterControl("Output to X",*recipe.settings.outputTo,units(recipe.xColumn));
            changed|=w::Checkbox("Acknowledge extrapolation warning",&recipe.settings.acknowledgeExtrapolation,"Explicit opt-in; interpolation alone never extends data outside its domain.");
        }
        int count=recipe.settings.targetX.empty()?101:static_cast<int>(recipe.settings.targetX.size());
        gridChanged|=w::Int("Target points",&count,1,2,100000,"Evenly spaced target grid spanning the selected output range.");
        if(gridChanged) {
            const auto it=project.objects().find(recipe.xColumn);
            if(it!=project.objects().end())if(const auto* c=std::get_if<pl::Column>(&it->second->data))if(const auto* x=std::get_if<std::vector<double>>(&c->values()))if(x->size()>1) {
                const double low=op==pl::ScientificOperation::Extrapolate?*recipe.settings.outputFrom:recipe.settings.xFrom.value_or(x->front()),high=op==pl::ScientificOperation::Extrapolate?*recipe.settings.outputTo:recipe.settings.xTo.value_or(x->back());
                recipe.settings.targetX.resize(std::max(2,count));for(std::size_t i=0;i<recipe.settings.targetX.size();++i)recipe.settings.targetX[i]=low+(high-low)*i/(recipe.settings.targetX.size()-1);changed=true;
            }
        }
    }
    if(!linkedOutput && ImGui::CollapsingHeader("Numeric results destination")){
        if(!recipe.combinedFitReport)changed|=w::Checkbox("Curve and residual columns",&recipe.publishCurves,"Accept creates named X, Analysis and Residual columns. Off publishes scalar reports only.");
        const auto folder=project.objects().find(recipe.destinationFolder);const char* caption=folder==project.objects().end()?"Project root":folder->second->name.c_str();
        if(w::BeginCombo("Destination folder",caption)){if(ImGui::Selectable("Project root",!recipe.destinationFolder)){recipe.destinationFolder=0;changed=true;}for(const auto& [id,o]:project.objects())if(std::holds_alternative<pl::Folder>(o->data)){ImGui::PushID(static_cast<int>(id));if(ImGui::Selectable(o->name.c_str(),recipe.destinationFolder==id)){recipe.destinationFolder=id;changed=true;}ImGui::PopID();}w::EndCombo();}
        if(smoothing && recipe.settings.methodVersion==2)ImGui::TextWrapped("Accept adds a smoothed column beside the source in the same worksheet, plus the optional difference column.");
        else if(recipe.combinedFitReport)ImGui::TextWrapped("Accept creates one result worksheet: one row per chosen curve, parameters with standard errors and units.");
        else ImGui::TextWrapped("Fit report updates in place after an exact Recalculate, including auto preview. Accept creates a new result workbook.");
    }
    if(fit && ImGui::CollapsingHeader("Result drawing")){
        auto& d=recipe.settings.drawing;
        ImGui::TextUnformatted("Curve colour");ImGui::SameLine();changed|=ImGui::ColorEdit4("##curve-color",d.color.data(),ImGuiColorEditFlags_NoInputs);
        int style=static_cast<int>(d.style);changed|=w::Combo("Line style",&style,"Solid\0Dashed\0Dotted\0Dash-dot\0");d.style=static_cast<plot::LineStyle>(style);
        changed|=w::Float("Width [pt]",&d.width,.1f,.1f,12,"%.1f");changed|=w::Int("Curve points",&d.points,1,2,100000);
        changed|=w::Double("Extend left [X unit]",&d.extendLeft);changed|=w::Double("Extend right [X unit]",&d.extendRight);
        changed|=w::Checkbox("Confidence band",&d.confidence,"Student-t interval for the fitted mean from parameter covariance.");
        changed|=w::Checkbox("Prediction band",&d.prediction,"Adds empirical residual variance for a new observation (constant noise).");
        changed|=w::Double("Band level [%]",&d.level,.1f,"%.2f");changed|=w::Checkbox("Parameter box",&d.parameterBox);
        changed|=w::Double("Box X fraction",&d.boxX);changed|=w::Double("Box Y fraction",&d.boxY);
    }
    changed|=w::Checkbox("Exclude filtered rows",&recipe.excludeFiltered,"Exclude filtered rows as well as masked/nonfinite samples.");
    if(!linkedOutput && w::Checkbox("Auto preview",&recipe.autoPreview,"Recalculate while editing; exact result replaces the coarse preview after release.")) {++stateRevision;if(recipe.autoPreview)changed=true;else exactPending=false;}
    if(!linkedOutput && w::Checkbox("Show residuals",&recipe.showResiduals,"Show Y minus model in Y units; the fit report also contains sigma-normalized residuals."))++stateRevision;
    if(changed)++stateRevision;
    if(changed && linkedOutput)try {
        auto next=recipe;const auto saved=std::get<pl::Column>(project.object(linkedOutput).data).producer;
        next.xColumn=saved->recipe.xColumn;
        if(next.settings!=saved->recipe.settings || next.excludeFiltered!=saved->recipe.excludeFiltered)controller.document.UpdateDerived(linkedOutput,next,settingsGesture);
    } catch(const std::exception& e){message=e.what();}
    if(!ImGui::IsAnyItemActive())++settingsGesture;
    if(linkedOutput)ImGui::TextUnformatted("Recalculation: Manual; last result stays visible until Recalculate.");
    if(changed && !linkedOutput && recipe.autoPreview) {exactPending=ImGui::IsAnyItemActive();Run(exactPending);}
    if(exactPending && !ImGui::IsAnyItemActive()) {exactPending=false;Run(false);}
    ImGui::EndChild();ImGui::TableNextColumn();
    const bool valid=recipe.worksheet && recipe.xColumn && recipe.yColumn;
    ImGui::BeginDisabled(!valid);if(ImGui::Button("Recalculate")){if(linkedOutput)try{controller.document.Recalculate();message.clear();}catch(const std::exception& e){message=e.what();}else Run(false);}ImGui::EndDisabled();
    if(!valid && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Choose a worksheet, physical X and signal Y first.");
    ImGui::SameLine();const auto& status=controller.Status();const bool canAccept=!linkedOutput && status.stage==AnalysisStage::PreviewReady && status.exact;
    ImGui::BeginDisabled(!canAccept);if(ImGui::Button("Accept")) {try{controller.Accept();message.clear();}catch(const std::exception& e){message=e.what();}}ImGui::EndDisabled();
    if(!canAccept && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip(linkedOutput?"Use Recalculate to update the saved output columns.":"Wait for an exact successful result. Preview is never saved.");
    ImGui::SameLine();ImGui::BeginDisabled(linkedOutput?project.recomputeInfo(linkedOutput).state!=pl::RecomputeState::Running:status.stage!=AnalysisStage::Running);if(ImGui::Button("Cancel")){if(linkedOutput)controller.document.CancelRecalculation();else controller.Cancel();}ImGui::EndDisabled();
    if(status.stage!=AnalysisStage::Running && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("No analysis job is running.");
    ImGui::SameLine();if(ImGui::Button("Batch..."))OpenBatch();
    if(ImGui::IsItemHovered())ImGui::SetTooltip("Apply these versioned settings to explicitly mapped worksheets, with a per-input report and one Accept undo.");
    if(linkedOutput) {
        const auto& info=project.recomputeInfo(linkedOutput);const char* states[]={"Clean","Stale","Running","Failed","Blocked"};
        ImGui::Text("Manual result: %s%s",states[static_cast<unsigned>(info.state)],info.stale?" (last values retained)":"");
        if(!info.diagnostic.empty())ImGui::TextWrapped("%s",info.diagnostic.c_str());
    }
    ImGui::TextUnformatted(linkedOutput?message.c_str():message.empty()?controller.Status().message.c_str():message.c_str());
    if(status.stage==AnalysisStage::Running)ImGui::ProgressBar(status.progress,{0,ImGui::GetTextLineHeight()},"Analysis");
    if(linkedOutput)ImGui::TextUnformatted("Recalculate updates these columns. Ctrl+Z restores results.");else if(recipe.combinedFitReport)ImGui::TextWrapped("Accept destination: one result worksheet, one row per curve with parameters, standard errors and units.");else if(smoothing && recipe.settings.methodVersion==2)ImGui::TextWrapped("Accept destination: new column beside the source in the same worksheet; X, row IDs and masks retained.");else ImGui::TextWrapped("Accept destination: new analysis workbook / %s + Fit report (parameters +/- errors, chi-squared, R-squared, DoF).",recipe.publishCurves?"curve and residual columns":"scalar reports only");
    if(DrawPreview()) {
        ++stateRevision;
        if(!linkedOutput && recipe.autoPreview){exactPending=ImGui::IsAnyItemActive();Run(exactPending);}
    }
    ImGui::BeginChild("Analysis reports",{0,0});
    if(pl::isAnalysisFit(recipe.settings.operation))AnalysisFitStatus(status);
    if(!linkedOutput && status.preview && !status.preview->items.empty()) {
        const auto& result=*status.preview->items.front().result;
        // Owner 12-10: "Skipped" here (all unused rows) contradicted "skipped (masks/gaps)" in the fit label; name each count.
        ImGui::Text("Used %zu, outside the X/row range %zu, skipped %zu (masks/gaps)",result.usedPoints,result.excludedPoints-std::min(result.excludedPoints,result.skippedPoints),result.skippedPoints);
        ImGui::Text("Method: %s v%u",result.methodId.c_str(),result.methodVersion);
        if(pl::isAnalysisFit(result.settings.operation))ImGui::TextWrapped("%s",pl::linearFitLabel(result).c_str());
        if(result.settings.operation==pl::ScientificOperation::Integrate && !result.values.empty()){auto it=std::find_if(result.values.rbegin(),result.values.rend(),[](double v){return std::isfinite(v);});if(it!=result.values.rend()){const auto i=result.values.size()-1-(it-result.values.rbegin());const auto unit=plot::UnitSuffix(result.outputUnits);ImGui::Text("Area: %.9g%s",*it,unit.c_str());if(i<result.uncertainties.size())ImGui::Text("Standard uncertainty: %.6g%s",result.uncertainties[i],unit.c_str());}}
        if(pl::isAnalysisFit(result.settings.operation)){w::SameLineIfFits(350);ImGui::Text("%sobjective: %.6g   DoF: %d",result.globalFit?"Global ":"",result.objective,result.degreesOfFreedom);}
        if(!result.message.empty())ImGui::TextWrapped("%s",result.message.c_str());
        if(!result.peakX.empty() && ImGui::BeginTable("Peak report",3,ImGuiTableFlags_BordersInnerH)) {
            ImGui::TableSetupColumn(("Position"+plot::UnitSuffix(result.xUnits)).c_str());ImGui::TableSetupColumn(("Height"+plot::UnitSuffix(result.yUnits)).c_str());ImGui::TableSetupColumn(("FWHM"+plot::UnitSuffix(result.xUnits)).c_str());ImGui::TableHeadersRow();
            for(std::size_t i=0;i<result.peakX.size();++i){ImGui::TableNextRow();ImGui::TableNextColumn();ImGui::Text("%.8g",result.peakX[i]);ImGui::TableNextColumn();ImGui::Text("%.8g",result.peakHeight[i]);ImGui::TableNextColumn();if(std::isfinite(result.peakFwhm[i]))ImGui::Text("%.8g",result.peakFwhm[i]);else ImGui::TextUnformatted("Unavailable");}ImGui::EndTable();
        }
        if(!result.taylorCoefficients.empty()){ImGui::TextUnformatted("Taylor coefficients c[k] * (X-x0)^k");for(std::size_t k=0;k<result.taylorCoefficients.size();++k)ImGui::Text("c%zu = %.9g",k,result.taylorCoefficients[k]);}
        if(!result.parameters.empty() && ImGui::BeginTable("Fit parameters",3,ImGuiTableFlags_BordersInnerH)) {
            ImGui::TableSetupColumn("Parameter / unit");ImGui::TableSetupColumn("Value");ImGui::TableSetupColumn("Standard error");ImGui::TableHeadersRow();
            for(std::size_t i=0;i<result.parameters.size();++i) {ImGui::TableNextRow();ImGui::TableNextColumn();const auto& p=result.parameterDefinitions[i];ImGui::TextUnformatted((p.name+plot::UnitSuffix(p.units)).c_str());ImGui::TableNextColumn();ImGui::Text("%.8g",result.parameters[i]);ImGui::TableNextColumn();if(std::isfinite(result.standardErrors[i]))ImGui::Text("%.5g",result.standardErrors[i]);else ImGui::TextUnformatted("Unavailable");}
            ImGui::EndTable();
        }
    }
    ImGui::EndChild();ImGui::EndTable();ImGui::End();ImGui::PopID();
}
void AnalysisPanel::DrawBatch() {
    if(!batchOpen)return;auto& project=*controller.document.project;controller.Poll();
    std::erase_if(batchInputs,[&](const auto& item){return !project.objects().contains(item.first);});
    ImGui::SetNextWindowSize({650,650},ImGuiCond_FirstUseEver);
    if(ImGui::Begin("Batch scientific analysis",&batchOpen)) {
        ImGui::Text("Recipe: %s (v%u) / %s",recipe.id.c_str(),recipe.version,pl::scientificOperationIds[static_cast<unsigned>(recipe.settings.operation)]);
        if(pl::isAnalysisFit(recipe.settings.operation) && w::Checkbox("Global fit (one objective)",&globalMode,"Shared parameters occur once; local parameters are fitted independently for each dataset in the same solve."))batchChecked=false;
        if(!pl::isAnalysisFit(recipe.settings.operation))globalMode=false;
        if(globalMode){DrawGlobal();ImGui::End();return;}
        ImGui::TextWrapped("Batch: same model, independent parameters per selected dataset. Global: one objective with the Shared parameters in common.");
        if(recipe.worksheet && ImGui::CollapsingHeader("Y columns in current worksheet",ImGuiTreeNodeFlags_DefaultOpen))
            for(auto id:project.children(recipe.worksheet)){const auto& o=project.object(id);const auto* c=std::get_if<pl::Column>(&o.data);if(!c || c->values().index()!=0 || id==recipe.xColumn)continue;ImGui::PushID(static_cast<int>(id));bool selected=batchColumns.contains(id);if(w::Checkbox(o.name.c_str(),&selected,"Fit this Y column independently using the current X, range and model.")){if(selected)batchColumns.insert(id);else batchColumns.erase(id);batchChecked=false;}ImGui::PopID();}
        for(const auto& [id,o]:project.objects())if(std::holds_alternative<pl::Worksheet>(o->data)) {
            ImGui::PushID(static_cast<int>(id));bool selected=batchInputs.contains(id);
            if(w::Checkbox(o->name.c_str(),&selected,"Include this stable worksheet. Map physical X, signal Y and optional sigma explicitly.")) {if(selected)batchInputs[id]=id==recipe.worksheet?std::array<pl::Id,3>{recipe.xColumn,recipe.yColumn,recipe.sigmaColumn}:std::array<pl::Id,3>{};else batchInputs.erase(id);batchChecked=false;}
            if(selected)for(int axis=0;axis<(recipe.settings.weights==pl::WeightSemantics::Unweighted?2:3);++axis) {
                const char* label=axis==0?"Physical X":axis==1?"Signal Y":"Sigma Y";auto& chosen=batchInputs[id][axis];auto found=project.objects().find(chosen);
                if(w::BeginCombo(label,found==project.objects().end()?"Choose numeric column":found->second->name.c_str(),0,"Stable numeric column ID; units and range use the main recipe's settings.")) {
                    for(auto column:project.children(id)) {const auto& object=project.object(column);const auto& c=std::get<pl::Column>(object.data);if(c.values().index()!=0)continue;ImGui::PushID(static_cast<int>(column));if(ImGui::Selectable((object.name+plot::UnitSuffix(c.units)).c_str(),chosen==column)){chosen=column;batchChecked=false;}ImGui::PopID();}w::EndCombo();
                }
            }ImGui::PopID();
        }
        const bool fit=pl::isAnalysisFit(recipe.settings.operation);
        if(fit && w::Checkbox("Keep fitted curves",&batchCurves,"Off: retain scalar fit reports only, without full curves/residual arrays."))batchChecked=false;
        auto requests=[&]{std::vector<std::pair<std::string,pl::AnalysisRecipe>> items;for(const auto& [sheet,columns]:batchInputs){auto item=recipe;item.globalInputs.clear();item.id=recipe.id+"-sheet-"+std::to_string(sheet);item.worksheet=sheet;item.xColumn=columns[0];item.yColumn=columns[1];item.sigmaColumn=columns[2];item.settings.includeCurves=fit?batchCurves:true;items.emplace_back(item.id,std::move(item));}for(auto id:batchColumns){if(!project.objects().contains(id) || project.object(id).parent!=recipe.worksheet)continue;auto item=recipe;item.globalInputs.clear();item.yColumn=id;item.id=recipe.id+"-column-"+std::to_string(id);item.settings.includeCurves=fit?batchCurves:true;items.emplace_back(item.id,std::move(item));}return items;};
        if(ImGui::Button("Check source mapping"))try{if(requests().empty())throw std::invalid_argument("Select at least one worksheet or Y column");for(const auto& [id,r]:requests())(void)CaptureAnalysisSource(project,r);checkedProjectRevision=project.revision();checkedSettingsRevision=stateRevision;batchChecked=true;message="Source mapping valid; scientific status is reported separately for every item.";}catch(const std::exception& e){message=e.what();batchChecked=false;}
        const auto& status=controller.Status();const bool ready=batchChecked && checkedProjectRevision==project.revision() && checkedSettingsRevision==stateRevision && status.stage!=AnalysisStage::Running;
        ImGui::SameLine();ImGui::BeginDisabled(!ready);if(ImGui::Button("Run batch"))try{
            controller.SubmitBatch(requests(),userModel);message.clear();
        }catch(const std::exception& e){message=e.what();}ImGui::EndDisabled();
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Check every source mapping after changing the recipe or worksheet, and wait for the running analysis.");
        ImGui::SameLine();ImGui::BeginDisabled(status.stage!=AnalysisStage::PreviewReady || !status.exact);if(ImGui::Button("Accept successful items"))try{controller.Accept();}catch(const std::exception& e){message=e.what();}ImGui::EndDisabled();
        ImGui::SameLine();if(ImGui::Button("Cancel batch"))controller.Cancel();
        if(status.preview)for(const auto& item:status.preview->items)ImGui::TextWrapped("%s: %s; used %zu, rejected %zu; objective %.6g. %s",item.id.c_str(),item.result->ok()?"Ready":"Failed",item.result->usedPoints,item.result->excludedPoints,item.result->objective,item.result->message.c_str());
        ImGui::TextWrapped("%s",message.c_str());
    }ImGui::End();
}
void AnalysisPanel::DrawGlobal() {
    auto& project=*controller.document.project;bool changed=false;
    auto source=[&](pl::Id& sheet,pl::Id& x,pl::Id& y,pl::Id& sigma) {
        if(SourcePicker(project,"Worksheet",sheet)){x=y=sigma=0;changed=true;}
        changed|=SourcePicker(project,"Physical X",x,sheet);changed|=SourcePicker(project,"Signal Y",y,sheet);
        if(recipe.settings.weights!=pl::WeightSemantics::Unweighted)changed|=SourcePicker(project,"Sigma Y",sigma,sheet);
    };
    ImGui::TextUnformatted("Primary dataset");ImGui::PushID("primary");source(recipe.worksheet,recipe.xColumn,recipe.yColumn,recipe.sigmaColumn);ImGui::PopID();
    for(std::size_t i=0;i<recipe.globalInputs.size();++i) {
        auto& input=recipe.globalInputs[i];ImGui::PushID(input.id.c_str());ImGui::SeparatorText(("Additional dataset "+std::to_string(i+1)).c_str());
        source(input.worksheet,input.xColumn,input.yColumn,input.sigmaColumn);
        if(!input.parameters.empty()) {
            if(input.parameters.size()!=recipe.settings.parameters.size()){input.parameters=recipe.settings.parameters;changed=true;}
            for(std::size_t j=0;j<input.parameters.size();++j){auto& p=input.parameters[j];const auto& main=recipe.settings.parameters[j];if(p.name!=main.name || p.units!=main.units || p.shared!=main.shared || (main.shared && p!=main)){p=main;changed=true;}}
        }
        if(ImGui::CollapsingHeader("Local parameter starts / bounds")) {
            if(input.parameters.empty()){input.parameters=recipe.settings.parameters;changed=true;}
            changed|=AnalysisParameterRows(input.parameters,true);
        }
        if(ImGui::SmallButton("Remove dataset")){recipe.globalInputs.erase(recipe.globalInputs.begin()+i);changed=true;ImGui::PopID();break;}
        ImGui::PopID();
    }
    if(ImGui::Button("Add dataset")) {
        std::set<std::string> ids{recipe.id};for(const auto& input:recipe.globalInputs)ids.insert(input.id);
        std::size_t index=1;while(ids.contains("dataset-"+std::to_string(index)))++index;
        recipe.globalInputs.push_back({"dataset-"+std::to_string(index),recipe.worksheet,recipe.xColumn,0,recipe.sigmaColumn,{}});changed=true;
    }
    changed|=w::Checkbox("Keep fitted curves",&batchCurves,"Off keeps scalar reports only. On also retains curves, components and residuals for preview and export.");
    if(changed){++stateRevision;batchChecked=false;}
    if(ImGui::Button("Check source mapping"))try {
        if(recipe.globalInputs.empty())throw std::invalid_argument("Add at least one additional dataset");
        auto r=recipe;r.globalInputs.clear();auto mainSource=CaptureAnalysisSource(project,r);auto main=mainSource.View();std::set<std::string> ids{recipe.id};
        for(const auto& input:recipe.globalInputs){if(input.id.empty() || !ids.insert(input.id).second)throw std::invalid_argument("Dataset IDs must be unique");r.worksheet=input.worksheet;r.xColumn=input.xColumn;r.yColumn=input.yColumn;r.sigmaColumn=input.sigmaColumn;auto captured=CaptureAnalysisSource(project,r);auto view=captured.View();if(view.xUnits!=main.xUnits || view.yUnits!=main.yUnits)throw std::invalid_argument("Every dataset must have the same physical X/Y units");}
        checkedProjectRevision=project.revision();checkedSettingsRevision=stateRevision;batchChecked=true;message="Global source mapping valid; shared and local parameter values use one objective.";
    }catch(const std::exception& e){batchChecked=false;message=e.what();}
    const auto& status=controller.Status();const bool ready=batchChecked && checkedProjectRevision==project.revision() && checkedSettingsRevision==stateRevision && status.stage!=AnalysisStage::Running;
    ImGui::SameLine();ImGui::BeginDisabled(!ready);if(ImGui::Button("Run global fit"))try{auto r=recipe;r.settings.includeCurves=batchCurves;controller.Submit(std::move(r),userModel);message.clear();}catch(const std::exception& e){message=e.what();}ImGui::EndDisabled();
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Check source mapping after changing settings and wait for any running fit.");
    const bool globalReady=status.preview && !status.preview->items.empty() && status.preview->items.back().result->globalFit;
    ImGui::BeginDisabled(status.stage!=AnalysisStage::PreviewReady || !status.exact || !globalReady);if(ImGui::Button("Accept global fit"))try{controller.Accept();}catch(const std::exception& e){message=e.what();}ImGui::EndDisabled();
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("An exact successful global fit is required; Accept publishes all datasets in one undo step.");
    ImGui::SameLine();ImGui::BeginDisabled(status.stage!=AnalysisStage::Running);if(ImGui::Button("Cancel fit"))controller.Cancel();ImGui::EndDisabled();
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Cancellation is available while a fit is running.");
    if(status.preview)for(const auto& item:status.preview->items)ImGui::TextWrapped("%s: %s; objective %.6g. %s",item.id.c_str(),item.result->ok()?"Ready":"Failed",item.result->objective,item.result->message.c_str());
    ImGui::TextWrapped("%s",message.c_str());
}
bool AnalysisPanel::DrawPreview() {
    if(linkedOutput) {
        const auto& p=*controller.document.project;const auto& col=std::get<pl::Column>(p.object(linkedOutput).data);const auto node=col.producer;
        pl::Id x=node->recipe.xColumn;for(const auto& out:node->outputs)if(out.channel==pl::DerivedChannel::X)x=out.column;
        const auto& xc=std::get<pl::Column>(p.object(x).data);const auto& xv=std::get<std::vector<double>>(xc.values());const auto& yv=std::get<std::vector<double>>(col.values());
        plot::PlotSpec spec;spec.x.label=p.object(x).name;spec.x.unit=xc.units;spec.y.label=p.object(linkedOutput).name;spec.y.unit=col.units;
        plot::SeriesEntryView view;view.id=p.object(linkedOutput).name;view.data={xv.data(),yv.data(),std::min(xv.size(),yv.size())};
        auto mask=pl::gridMask(p,p.object(linkedOutput).parent,std::span(&linkedOutput,1));if(!mask.empty())view.data.mask=mask.data();
        previewView.dataChanged|=previewView.dataRevision!=p.revision();previewView.dataRevision=p.revision();
        plot::PreviewMetrics metrics;metrics.interactive=true;
        plot::RenderPlot("Linked result",spec,&view,1,previewView,metrics,{-1,std::max(120.f,ImGui::GetContentRegionAvail().y*.7f)});
        return false;
    }
    bool parametersChanged=false;
    const auto& status=controller.Status();std::vector<sst::ui::plot::SeriesEntryView> series;
    const bool changed=drawnPreview.lock()!=status.preview;
    previewView.dataChanged|=changed;residualView.dataChanged|=changed;drawnPreview=status.preview;
    auto append=[&](const std::shared_ptr<const AnalysisJobResult>& results,const char* suffix,bool previous) {
        if(!results)return;
        for(const auto& item:results->items) {
            const auto& r=*item.result;if(!r.ok() || r.x.size()!=r.values.size() || r.x.empty())continue;
            if(previous && status.preview && !status.preview->items.empty() && r.outputUnits!=status.preview->items.front().result->outputUnits)continue;
            plot::SeriesEntryView view;view.id=(results->items.size()==1?std::string("Fit"):item.id)+"##"+item.id+suffix;view.data={r.x.data(),r.values.data(),r.x.size()};
            if(r.excluded.size()==r.x.size())view.data.mask=r.excluded.data();
            view.style.color=IdentityColor(item.id);
            if(!previous && status.accepted)for(int c=0;c<3;++c)view.style.color[c]*=.75f;
            view.style.color=r.settings.drawing.color;view.style.lineWidthPt=r.settings.drawing.width;view.style.lineStyle=r.settings.drawing.style;
            if(!r.curveX.empty())view.data={r.curveX.data(),r.curveY.data(),r.curveX.size()};
            series.push_back(std::move(view));
            if(!previous)for(std::size_t j=0;j<r.components.size();++j) {
                plot::SeriesEntryView component;component.id=item.id+" "+r.settings.peaks[j].id;component.data={r.x.data(),r.components[j].data(),r.x.size()};component.style.color=IdentityColor(item.id+"."+r.settings.peaks[j].id);component.style.lineStyle=plot::LineStyle::Dashed;series.push_back(std::move(component));
            }
            if(!previous && r.baseline.size()==r.x.size()){plot::SeriesEntryView base;base.id=item.id+" baseline";base.data={r.x.data(),r.baseline.data(),r.x.size()};base.style.color={.65f,.65f,.65f,1};base.style.lineStyle=plot::LineStyle::Dotted;series.push_back(std::move(base));}
            const auto& observedX=r.observedX.empty()?r.x:r.observedX;
            if(!previous && r.observed.size()==observedX.size() && r.yUnits==r.outputUnits){plot::SeriesEntryView raw;raw.id="Data##"+item.id;raw.kind=plot::SeriesKind::Scatter;raw.style.color=IdentityColor(item.id);raw.data={observedX.data(),r.observed.data(),observedX.size()};if(r.excluded.size()==observedX.size())raw.data.mask=r.excluded.data();series.push_back(std::move(raw));}
            if(!previous && !r.peakX.empty()){plot::SeriesEntryView peaks;peaks.id=item.id+" peaks";peaks.kind=plot::SeriesKind::Scatter;peaks.data={r.peakX.data(),r.peakY.data(),r.peakX.size()};peaks.style.marker=plot::Marker::Diamond;series.push_back(std::move(peaks));}
        }
    };
    const auto& objects=controller.document.project->objects();
    const auto xi=objects.find(recipe.xColumn),yi=objects.find(recipe.yColumn);
    if(pl::isAnalysisFit(recipe.settings.operation) && !recipe.settings.fitLogX && !recipe.settings.fitLogY && xi!=objects.end() && yi!=objects.end()) {
        const auto* xc=std::get_if<pl::Column>(&xi->second->data);const auto* yc=std::get_if<pl::Column>(&yi->second->data);
        if(xc && yc){const auto* x=std::get_if<std::vector<double>>(&xc->values());const auto* y=std::get_if<std::vector<double>>(&yc->values());if(x && y && x->size()==y->size()){plot::SeriesEntryView raw;raw.id="Excluded##source";raw.kind=plot::SeriesKind::Scatter;raw.style.color={.5f,.5f,.5f,.25f};raw.data={x->data(),y->data(),x->size()};series.push_back(std::move(raw));}}
    }
    append(status.accepted," accepted",true);append(status.preview," preview",false);
    plot::PlotSpec spec;spec.x.label=recipe.settings.fitLogX?"Fit X (log10)":"Physical X";spec.y.label="Analysis";spec.legend.outside=true;
    if(status.preview && !status.preview->items.empty()) {
        const auto& item=status.preview->items.front();const auto& r=*item.result;
        spec.x.unit=r.xUnits;spec.y.unit=r.outputUnits;
        if(r.settings.drawing.parameterBox && !r.parameters.empty())spec.annotations.push_back(pl::analysisParameterAnnotation(r));
    }
    plot::PreviewMetrics metrics;metrics.interactive=true;
    auto axes=[&](const auto& entries,plot::PlotViewState& view,PreviewRange& range) {
        if(range.xUnits!=spec.x.unit || range.yUnits!=spec.y.unit) {
            range={};range.xUnits=spec.x.unit;range.yUnits=spec.y.unit;view.viewport.reset();view.fitted=false;
        }
        if(range.applied && view.viewport && *range.applied!=*view.viewport)range.manual=true;
        spec.bounds.reset();spec.autoFit=plot::AutoFit::Always;
        if(view.dataChanged || !range.target)range.target=plot::ResolveBounds(spec,entries.data(),entries.size(),view);
        spec.autoFit=plot::AutoFit::Once;
        if(range.manual || !range.target)return;
        auto bounds=*range.target;
        if(view.viewport) {
            const auto previous=*view.viewport;
            if(ImGui::IsMouseDown(ImGuiMouseButton_Left) || exactPending || status.stage==AnalysisStage::Running) {
                bounds.minX=std::min(bounds.minX,previous.minX);bounds.maxX=std::max(bounds.maxX,previous.maxX);
                bounds.minY=std::min(bounds.minY,previous.minY);bounds.maxY=std::max(bounds.maxY,previous.maxY);
            }
            const double fraction=1-std::exp(-12*ImGui::GetIO().DeltaTime);
            auto ease=[&](double from,double to){return std::abs(to-from)<1e-7*std::max(1.,std::abs(to))?to:from+(to-from)*fraction;};
            bounds={ease(previous.minX,bounds.minX),ease(previous.maxX,bounds.maxX),ease(previous.minY,bounds.minY),ease(previous.maxY,bounds.maxY)};
        }
        if(!view.viewport || bounds!=*view.viewport){spec.bounds=bounds;spec.autoFit=plot::AutoFit::Always;}
        range.applied=bounds;
    };
    axes(series,previewView,previewRange);
    // Owner 12-10: tick labels were clipped (minus signs, X labels). This preview keeps ImPlot axes (customAxes off), whose
    // default 10 px padding has no room for painted tick labels; reserve about one label width/height around the frame.
    // ponytail: fixed em-based room; other customAxes-off hosts still use RenderPlot's default padding.
    const float em=ImGui::GetFontSize();ImPlot::PushStyleVar(ImPlotStyleVar_PlotPadding,ImVec2(4.5f*em,1.8f*em));
    struct PaddingGuard{~PaddingGuard(){ImPlot::PopStyleVar();}} paddingGuard;
    const float available=std::max(180.f,ImGui::GetContentRegionAvail().y-150.f);
    const float previewHeight=recipe.showResiduals?available*.65f:available;
    if(!series.empty()) {plot::RenderPlot("analysis-preview",spec,series.data(),series.size(),previewView,metrics,{-1,previewHeight},nullptr,[&] {
        if(status.preview && !status.preview->items.empty()) {const auto& r=*status.preview->items.front().result;const auto& d=r.settings.drawing;
            std::vector<plot::PlotBandView> bands;
            const plot::Color fill{d.color[0],d.color[1],d.color[2],.18f};
            if(!r.confidenceLower.empty())bands.push_back({"Confidence",r.curveX,r.confidenceLower,r.confidenceUpper,fill});
            if(!r.predictionLower.empty())bands.push_back({"Prediction",r.curveX,r.predictionLower,r.predictionUpper,fill});
            plot::RenderPlotBands(bands);
        }
        for(int side=0;side<2;++side) {
            auto& bound=side?recipe.settings.xTo:recipe.settings.xFrom;
            if(bound){double value=*bound;if(recipe.settings.fitLogX){if(value<=0)continue;value=std::log10(value);}
                plot::PlotHandle handle{900+side,&value,nullptr,{1,.65f,.15f,1},metrics.ToPoints(2)};
                if(plot::DragPlotHandle(handle,metrics)){*bound=recipe.settings.fitLogX?std::pow(10.,value):value;parametersChanged=true;}}
        }
        if(recipe.settings.operation!=pl::ScientificOperation::MultiPeakFit)return;
        for(std::size_t i=0;i<recipe.settings.peaks.size();++i) {
            const auto& peak=recipe.settings.peaks[i];auto& parameters=recipe.settings.parameters;
            const auto find=[&](const std::string& name){return std::find_if(parameters.begin(),parameters.end(),[&](const auto& p){return p.name==peak.id+name;});};
            const auto center=find("_center"),height=find("_height");if(center==parameters.end() || height==parameters.end())continue;
            const auto baseline=[&](double x){const auto& a=recipe.settings.anchors;if(a.empty())return 0.;if(a.size()<2 || a[1].first==a[0].first)return a[0].second;return a[0].second+(x-a[0].first)*(a[1].second-a[0].second)/(a[1].first-a[0].first);};
            double x=center->start,y=height->start+baseline(x);
            const auto color=IdentityColor(peak.id);
            plot::PlotHandle handle{static_cast<int>(1000+i),&x,&y,color,metrics.ToPoints(6)};
            if(plot::DragPlotHandle(handle,metrics)) {
                center->start=std::clamp(x,center->lower,center->upper);height->start=std::clamp(y-baseline(center->start),height->lower,height->upper);parametersChanged=true;
            }
            if(handle.hovered)ImGui::SetTooltip("%s: drag start center%s and height%s. Fixed parameters stay at the dragged value; free parameters are fitted on Recalculate.",peak.id.c_str(),plot::UnitSuffix(center->units).c_str(),plot::UnitSuffix(height->units).c_str());
        }
    });}
    if(recipe.showResiduals && status.preview && !status.preview->items.empty()) {
        spec.annotations.clear();
        std::vector<plot::SeriesEntryView> residuals;
        for(const auto& item:status.preview->items){const auto& r=*item.result;if(r.residuals.size()==r.x.size() && !r.x.empty()){plot::SeriesEntryView view;view.id="Residual##"+item.id;view.data={r.x.data(),r.residuals.data(),r.x.size()};view.style.color=IdentityColor(item.id);residuals.push_back(std::move(view));}}
        if(!residuals.empty()){spec.y.label="Residual";spec.y.unit=status.preview->items.front().result->yUnits;axes(residuals,residualView,residualRange);plot::RenderPlot("analysis-residuals",spec,residuals.data(),residuals.size(),residualView,metrics,{-1,std::max(90.f,available-previewHeight)});}
    }
    return parametersChanged;
}
}
