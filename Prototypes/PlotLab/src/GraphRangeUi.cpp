#include "PlotLabWorkspace.hpp"
#include "PlotWorkflow.hpp"
#include "Core/Platform/NativeFileDialog.hpp"
#include <sst/ui/Plot/ImPlotRenderer.hpp>
#include <sst/ui/Plot/UiStyle.hpp>
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <algorithm>
#include <cmath>

namespace SST::Prototypes::PlotLab {
namespace w=sst::ui::widgets;
void WorkspacePanel::AddRange(pl::Id layer,bool quickFit) {
    auto& doc=*state->document;auto& p=*doc.project;pl::GraphRange r;r.id=p.reserveId();
    const auto& existing=std::get<pl::Layer>(p.object(layer).data).ranges;
    if(!existing.empty()) {
        r=existing.front();if(quickFit && !r.linearFit){r.linearFit=pl::RangeLinearFit{};doc.Workflow().SetRange(layer,r);}
        doc.Workflow().rangeLayer=layer;doc.Workflow().rangeId=r.id;
        if(r.linearFit && !r.curves.empty())doc.Workflow().RunRange(layer,r.id);return;
    }
    r.name=quickFit?"Quick Fit":"X range";if(quickFit)r.linearFit=pl::RangeLinearFit{};
    const auto& selected=state->plotEditors[layer].selected;
    for(auto id:p.children(layer))if(selected.empty() || std::find(selected.begin(),selected.end(),std::to_string(id))!=selected.end()) {
        const auto& curve=std::get<pl::Plot>(p.object(id).data);
        if(curve.x && !plot::IsGrid(curve.kind) && !plot::Is3D(curve.kind))r.curves.push_back(id);
    }
    if(r.curves.empty())throw std::invalid_argument("Select a curve with an explicit X column");
    if(selected.empty())r.curves.resize(1);
    auto series=p.series(r.curves.front());double lo=std::numeric_limits<double>::infinity(),hi=-lo;
    for(std::size_t i=0;i<series.data.count;++i)if(std::isfinite(series.data.x[i])){lo=std::min(lo,series.data.x[i]);hi=std::max(hi,series.data.x[i]);}
    if(auto v=state->views.find(layer);v!=state->views.end() && v->second.viewport){lo=v->second.viewport->minX;hi=v->second.viewport->maxX;}
    if(!(lo<hi))throw std::invalid_argument("The curve needs a nonzero finite X range");
    r.lower=lo+(hi-lo)*.2;r.upper=hi-(hi-lo)*.2;
    doc.Workflow().SetRange(layer,r);if(quickFit)doc.Workflow().RunRange(layer,r.id);
}
void WorkspacePanel::RangeTools(pl::Id layer) {
    auto& doc=*state->document;auto& p=*doc.project;auto& workflow=doc.Workflow();workflow.PollRange();
    const auto ranges=std::get<pl::Layer>(p.object(layer).data).ranges;
    if(!ranges.empty() && !rangeGestures[ranges.front().id].restored) {
        rangeGestures[ranges.front().id].restored=true;
        if(!workflow.rangeId){workflow.rangeLayer=layer;workflow.rangeId=ranges.front().id;if(ranges.front().linearFit && !ranges.front().curves.empty())Attempt([&]{workflow.RunRange(layer,ranges.front().id);});}
    }
    if(workflow.rangeLayer!=layer)return;
    auto found=std::find_if(ranges.begin(),ranges.end(),[&](const auto& r){return r.id==workflow.rangeId;});
    if(found==ranges.end())return;
    plot::CompactStyle compact("Initial guess from range");
    auto range=*found;ImGui::PushID(static_cast<int>(range.id));
    ImGui::SetNextWindowSize({650,700},ImGuiCond_FirstUseEver);bool open=true;
    const auto display=ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowSizeConstraints({std::min(410.f,display.x),std::min(400.f,display.y)},display);
    if(ImGui::Begin((range.name+"###graph-range-"+std::to_string(range.id)).c_str(),&open)) {
        bool changed=false,controlEnded=false,editing=false;auto& gesture=rangeGestures[range.id];
        const auto track=[&](bool edited){if(ImGui::IsItemActivated())gesture.controlToken=rangeGestureToken++;changed|=edited;editing|=ImGui::IsItemActive();controlEnded|=ImGui::IsItemDeactivatedAfterEdit();};
        ImGui::TextWrapped("Unweighted source data; plot offsets are ignored. Drag the orange grip or boundaries.");
        ImGui::BeginDisabled(workflow.rangeSaving);
        changed|=w::Checkbox("Visible",&range.visible,"Show the range and its preview on the source graph.");
        const auto& spec=std::get<pl::Layer>(p.object(layer).data).spec;
        track(w::Double(("From X ["+spec.x.unit+"]").c_str(),&range.lower,.01f,"%.6g","Lower range boundary in source X units; Ctrl+click for exact typing."));
        track(w::Double(("To X ["+spec.x.unit+"]").c_str(),&range.upper,.01f,"%.6g","Upper range boundary in source X units; Ctrl+click for exact typing."));
        int first=static_cast<int>(range.rowFrom)+1,last=range.rowTo?static_cast<int>(range.rowTo)+1:0;
        track(w::Int("First row",&first,1,1,100000000,"One-based first row of the chosen branch; points are never sorted."));
        track(w::Int("Last row (0 = all)",&last,1,0,100000000,"One-based inclusive last row; zero means through the end."));
        range.rowFrom=static_cast<std::size_t>(first-1);range.rowTo=last?static_cast<std::size_t>(last-1):0;
        if(w::BeginCombo("Curves",(std::to_string(range.curves.size())+" selected").c_str())) {
            for(auto id:p.children(layer)){ImGui::PushID(static_cast<int>(id));bool selected=std::find(range.curves.begin(),range.curves.end(),id)!=range.curves.end();
                if(w::Checkbox(p.object(id).name.c_str(),&selected)){if(selected)range.curves.push_back(id);else std::erase(range.curves,id);changed=true;}ImGui::PopID();}
            w::EndCombo();
        }
        if(ImGui::SmallButton("All curves")){range.curves.clear();for(auto id:p.children(layer)){const auto& c=std::get<pl::Plot>(p.object(id).data);if(c.x && !plot::IsGrid(c.kind) && !plot::Is3D(c.kind))range.curves.push_back(id);}changed=true;}
        bool fit=range.linearFit.has_value();if(w::Checkbox("Quick Fit",&fit)){range.linearFit=fit?std::optional(pl::RangeLinearFit{}):std::nullopt;changed=true;}
        if(range.linearFit) {
            auto& settings=*range.linearFit;
            const pl::ScientificOperation operations[]={pl::ScientificOperation::LinearFit,pl::ScientificOperation::PolynomialFit,pl::ScientificOperation::ExponentialFit,pl::ScientificOperation::BoltzmannFit,pl::ScientificOperation::UserFit};
            const char* names[]={"Linear","Polynomial (2-5)","Exponential + baseline","Sigmoid (Boltzmann)","User formula (NLFit)"};
            auto selected=std::find(std::begin(operations),std::end(operations),settings.operation)-std::begin(operations);int function=selected<int(std::size(operations))?int(selected):0;
            if(w::Combo("Function",&function,names,int(std::size(names)),-1,"Uses the same Engine fit as Scientific analysis.")){settings.operation=operations[function];settings.parameters.clear();changed=true;}
            if(settings.operation==pl::ScientificOperation::PolynomialFit && w::Int("Order",&settings.degree,1,2,5,"Polynomial order 2 through 5, in the chosen fit space.")){settings.parameters.clear();changed=true;}
            int space=range.linearFit->axisScale?1:0;
            if(w::Combo("Fit space",&space,"Data\0Axis scale (capture axes)\0",-1,"Capture linear/log10 axes explicitly; changing graph axes never changes this fit.")) {
                Attempt([&]{auto capture=pl::captureRangeFit(spec,space!=0);settings.axisScale=capture.axisScale;settings.logX=capture.logX;settings.logY=capture.logY;settings.parameters.clear();changed=true;});
            }
            ImGui::Text("Captured X: %s; Y: %s",range.linearFit->logX?"log10":"linear",range.linearFit->logY?"log10":"linear");
            if(settings.axisScale)ImGui::TextWrapped("Apparent Fit: parameters and R2 use the captured axis space.");
            if(settings.operation==pl::ScientificOperation::UserFit) {
                ImGui::Text("Named user model: %s",settings.userModelId.c_str());
                ImGui::BeginDisabled(!doc.PythonTrusted());
                if(ImGui::Button("Load user formula..."))Attempt([&]{if(auto path=OpenFileDialog({"Named Python model","py"})){pl::AnalysisRecipe recipe;auto model=PythonBinding::LoadUserAnalysisModel(doc,path->Native(),recipe);settings.userModelId=recipe.settings.userModelId;settings.modelVersion=recipe.settings.modelVersion;settings.parameters=recipe.settings.parameters;workflow.panel.userModel=std::move(model);changed=true;}});
                ImGui::EndDisabled();if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Trust the project in worksheet Python tools, then load the existing NLFit NamedModel file with parameter units and starts.");
            }
            if(!range.curves.empty()) {
                const auto& curve=std::get<pl::Plot>(p.object(range.curves.front()).data);
                pl::AnalysisSettings s;s.operation=settings.operation;s.degree=settings.degree;s.fitLogX=settings.logX;s.fitLogY=settings.logY;
                auto parameters=settings.parameters;
                if(parameters.empty())Attempt([&]{parameters=pl::defaultAnalysisParameters(s,std::get<pl::Column>(p.object(curve.x).data).units,std::get<pl::Column>(p.object(curve.y).data).units);});
                if(settings.operation==pl::ScientificOperation::ExponentialFit || settings.operation==pl::ScientificOperation::BoltzmannFit)changed|=w::Checkbox("Initial guess from range",&settings.autoInitialGuess,"Estimate free parameters from included range points; fixed parameters keep their entered values.");
                if(ImGui::CollapsingHeader("Parameters / fixed") && AnalysisParameterRows(parameters)){settings.parameters=std::move(parameters);changed=true;}
                for(bool x:{true,false}) {auto& target=x?settings.findXAtY:settings.findYAtX;bool enabled=target.has_value();
                    if(w::Checkbox(x?"Find X":"Find Y",&enabled,x?"First crossing in the fitted range, in physical X units. No crossing or flat fit is undefined.":"Evaluate Y inside the fitted range. Inputs and outputs use physical units, also for Apparent Fit.")){target=enabled?std::optional(0.):std::nullopt;changed=true;}
                    if(target){const auto& unit=std::get<pl::Column>(p.object(x?curve.y:curve.x).data).units;changed|=w::LogValue(((x?"At Y [":"At X [")+unit+"]").c_str(),&*target,-100,100,"Physical value; drag mantissa/exponent, Ctrl+click for exact entry.");}
                }
            }
            ImGui::TextWrapped(settings.combinedReport?"Save result: one worksheet, one row per chosen curve, parameters +/- errors with units.":"Legacy output: separate result workbooks per curve.");
        }
        if(changed || controlEnded)Attempt([&]{workflow.SetRange(layer,range,editing || controlEnded?gesture.controlToken:0,!editing);gesture.pending=true;});
        if(!workflow.rangeSaving && range.linearFit && !range.curves.empty() && (workflow.rangeAnalysis.Status().stage==AnalysisStage::Stale || gesture.pending && (!editing || ImGui::GetTime()-gesture.submitted>.06))) {
            gesture.pending=false;gesture.submitted=ImGui::GetTime();Attempt([&]{workflow.RunRange(layer,range.id);});
        }
        ImGui::BeginDisabled(!range.linearFit || range.curves.empty());
        if(ImGui::Button("Save result"))Attempt([&]{workflow.RunRange(layer,range.id,true);});
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Choose curves and Quick Fit; recompute exactly and save an independent Analysis report.");
        ImGui::SameLine();if(ImGui::Button("Open in Analysis"))Attempt([&]{workflow.OpenRangeAnalysis(layer,range.id,range.curves.front());});
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Open the first chosen curve with the same range, branch and captured fit space.");
        ImGui::EndDisabled();
        ImGui::SameLine();if(ImGui::Button("Delete range"))Attempt([&]{doc.Execute(pl::removeGraphRange(p,layer,range.id));});
        ImGui::EndDisabled();
        if(workflow.rangeLayer==layer && workflow.rangeId==range.id){ImGui::TextWrapped("%s",workflow.rangeAnalysis.Status().message.c_str());
            if(workflow.rangePreview)for(const auto& item:workflow.rangePreview->items)ImGui::TextWrapped("%s",pl::linearFitLabel(*item.result).c_str());
            if(range.linearFit)AnalysisFitStatus(workflow.rangeAnalysis.Status());}
    }ImGui::End();ImGui::PopID();
    if(!open){workflow.rangeLayer=0;workflow.rangeId=0;}
}
void WorkspacePanel::RangeOverlay(pl::Id layer,const plot::PreviewMetrics& metrics) {
    auto& doc=*state->document;auto& workflow=doc.Workflow();auto& p=*doc.project;
    const auto ranges=std::get<pl::Layer>(p.object(layer).data).ranges;
    for(auto range:ranges)if(range.visible) {
        auto& gesture=rangeGestures[range.id];
        if(!workflow.rangeSaving) {
            double lower=range.lower,upper=range.upper;
            const auto& spec=std::get<pl::Layer>(p.object(layer).data).spec;
            if(spec.x.scale==plot::AxisScale::Log10){const auto limits=ImPlot::GetPlotLimits();lower=std::max(lower,limits.X.Min);upper=std::max(upper,limits.X.Min);}
            const auto moved=plot::DragRangeBandX(std::to_string(range.id).c_str(),lower,upper,gesture.selector,{},metrics);
            if(moved.started)gesture.token=0;
            if(moved.changed)Attempt([&]{if(!gesture.token)gesture.token=rangeGestureToken++;range.lower=lower;range.upper=upper;workflow.SetRange(layer,range,gesture.token,false);gesture.pending=true;});
            if(moved.ended && gesture.token){Attempt([&]{workflow.SetRange(layer,range,gesture.token,true);});gesture.token=0;}
            if(gesture.pending && (moved.ended || ImGui::GetTime()-gesture.submitted>.06) && range.linearFit && !range.curves.empty()) {
                gesture.pending=false;gesture.submitted=ImGui::GetTime();Attempt([&]{workflow.RunRange(layer,range.id);});
            }
        }
        if(workflow.rangeLayer!=layer || workflow.rangeId!=range.id || !range.linearFit || !workflow.rangePreview)continue;
        const auto stage=workflow.rangeAnalysis.Status().stage;
        std::string label=stage==AnalysisStage::Failed || stage==AnalysisStage::Stale?"Previous preview: "+workflow.rangeAnalysis.Status().message+"\n":"";
        for(const auto& item:workflow.rangePreview->items) {
            const auto& r=*item.result;if(!label.empty())label+="\n";
            if(p.objects().contains(r.yColumn))label+=p.object(r.yColumn).name+": ";
            label+=pl::linearFitLabel(r);if(!r.ok())continue;
            auto& cache=gesture.curves[r.yColumn];
            if(cache.source.lock()!=item.result) {
                cache.x.clear();cache.y.clear();
                if(r.settings.fitLogX){cache.x=r.curveX;for(auto& v:cache.x)v=std::pow(10.,v);}
                if(r.settings.fitLogY){cache.y=r.curveY;for(auto& v:cache.y)v=std::pow(10.,v);}
                cache.source=item.result;
            }
            const auto& x=r.settings.fitLogX?cache.x:r.curveX;
            const auto& y=r.settings.fitLogY?cache.y:r.curveY;
            ImPlotSpec style;style.LineColor={.85f,.25f,.15f,1};style.LineWeight=2;style.Flags=ImPlotItemFlags_NoLegend | ImPlotItemFlags_NoFit;
            ImPlot::PlotLine(("##range-fit-"+item.id).c_str(),x.data(),y.data(),static_cast<int>(x.size()),style);
        }
        auto pixel=ImPlot::PlotToPixels(range.lower,0);if(!std::isfinite(pixel.x))pixel.x=ImPlot::GetPlotPos().x;pixel.x=std::max(pixel.x,ImPlot::GetPlotPos().x);pixel.y=ImPlot::GetPlotPos().y+28;
        ImPlot::PushPlotClipRect();auto* draw=ImPlot::GetPlotDrawList();const auto size=ImGui::CalcTextSize(label.c_str());
        draw->AddRectFilled({pixel.x+4,pixel.y},{pixel.x+size.x+12,pixel.y+size.y+8},IM_COL32(255,250,230,235),3);
        draw->AddText({pixel.x+8,pixel.y+4},IM_COL32(35,35,35,255),label.c_str());ImPlot::PopPlotClipRect();
    }
}
}
