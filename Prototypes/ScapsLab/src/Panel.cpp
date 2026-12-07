#include "Panel.hpp"
#include <imgui.h>
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <implot.h>
#include <implot_internal.h>
#include <sst/ui/Plot/Axis.hpp>
#include <sst/ui/Theme/ScientificPlotPreset.hpp>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>
#include <imgui_internal.h>
#include <implot_internal.h>
#include <sst/ui/Plot/ImPlotRenderer.hpp>
#include <sst/ui/Plot/Axis.hpp>
#include "sst/plotlab/host/PlotEditing.hpp"
#include "Core/Platform/NativeFileDialog.hpp"
namespace SST::ScapsLab {
namespace plot=sst::ui::plot;
namespace pl=sst::plotlab;
namespace {
std::array<std::vector<double>,2> VerticalLinePoints(const double* positions,int count,double low,double high) {
    std::array<std::vector<double>,2> data;
    for(int i=0;i<count;++i)if(std::isfinite(positions[i])) {
        data[0].insert(data[0].end(),{positions[i],positions[i],NAN});
        data[1].insert(data[1].end(),{low,high,NAN});
    }
    return data;
}
}
static const char *names[]={"Project","Layers","Contacts","Solver","Run","Results","C-V","Mott-Schottky","C-f","G-omega-f","I-V","Defects","Interfaces","Rs-Rsh","Structure","Devices"};
Panel::Panel(Workflow *w,int v,bool gallery):EditorWindow(std::string("scapslab.")+names[v],names[v],true),w(w),view(v),gallery(gallery) {
    auto s=GetState(); s.x=gallery?25.f:10.f+float(v%3)*415.f; s.y=gallery?50.f:45.f+float(v/3)*335.f;
    if(gallery) s.mode=WindowMode::Maximized;
    s.width=gallery?1100.f:405.f; s.height=gallery?650.f:325.f; ApplyState(s);
    acRequest={{"operation",v<8?"cv":"cf"},{"start_V",-0.5},{"stop_V",0.5},{"step_V",0.05},{"frequency_Hz",1e4},
        {"voltage_V",0.0},{"start_Hz",10.0},{"stop_Hz",1e7},{"points",61},{"temperature_K",w->Current().document.value("temperature_K",300.0)}};
    absoluteLog=w->project.ui.value("iv_absolute_log",true);
    std::snprintf(file,sizeof(file),"%s",w->path.c_str());
}
void Panel::BeginAxes(const char* key,const char* x,const char* y,plot::AxisScale xs,plot::AxisScale ys) {
    auto& state=axes[key];const auto layerId=w->PlotLayer(w->project.active_device+"/"+key);
    const bool firstUse=state.layer!=layerId || state.source.lock()!=w->plotSettings;
    if(firstUse) {state=AxesState{};state.source=w->plotSettings;state.layer=layerId;}
    state.editor.layer=state.layer;state.entries.clear();state.referenceLines.clear();state.referenceBounds.reset();state.secondarySeries.clear();
    if(state.editor.details) state.editor.context=pl::describePlotDetails(*w->plotSettings,state.layer);
    else state.editor.context.graph=0;
    const auto& page=std::get<pl::Graph>(w->plotSettings->object(w->plotSettings->object(state.layer).parent).data);
    state.editor.context.page={page.widthMm,page.heightMm,page.background};
    state.editor.undo=[owner=w] {(void)owner->ApplyHistory(false);};
    state.editor.redo=[owner=w] {(void)owner->ApplyHistory(true);};
    state.dataChanged=state.dataRevision!=w->Current().plotDataRevision;state.dataRevision=w->Current().plotDataRevision;
    auto migrated=w->plotSettings->object(state.layer);
    auto& settings=std::get<pl::Layer>(migrated.data);
    const auto legacy=w->Current().plotViews.find(std::to_string(view)+"."+key);
    if(firstUse && !settings.spec.customAxes && legacy!=w->Current().plotViews.end() && legacy->second.saved) {
        const auto& saved=legacy->second;
        settings.spec.customAxes=true;settings.spec.x.label=x;settings.spec.y.label=y;
        const auto restore=[](auto& axis,int flags,int scale,double lo,double hi) {
            axis.reverse=(flags&ImPlotAxisFlags_Invert)!=0;axis.grid=(flags&ImPlotAxisFlags_NoGridLines)==0;
            axis.scale=scale==ImPlotScale_Log10?plot::AxisScale::Log10:plot::AxisScale::Linear;
            axis.range=std::array<double,2>{lo,hi};axis.restoreRange=axis.range;axis.rescale=plot::RescaleMode::Restore;
        };
        restore(settings.spec.x,saved.xFlags,saved.xScale,saved.ranges.minX,saved.ranges.maxX);
        restore(settings.spec.y,saved.yFlags,saved.yScale,saved.ranges.minY,saved.ranges.maxY);
        settings.view.viewport=saved.ranges;
        w->plotSettings->change("Migrate native plot axes",{std::move(migrated)}).apply(*w->plotSettings);
    }
    const auto& layer=std::get<pl::Layer>(w->plotSettings->object(state.layer).data);
    state.spec=layer.spec;state.view=layer.view;
    if(!layer.spec.customAxes) {state.spec.x.label=x;state.spec.y.label=y;state.spec.x.scale=xs;state.spec.y.scale=ys;}
    state.spec.customAxes=true;state.dataBounds.reset();state.rightBounds.reset();activeAxes=&state;
    auto* current=ImPlot::GetCurrentPlot();
    if(current->Axes[ImAxis_Y2].Enabled) {
        if(!state.spec.right || (!state.spec.right->labelsVisible && state.spec.right->label.empty())) {state.spec.right=plot::DefaultAxisSpec(false);state.spec.right->grid=state.spec.right->minorGrid=false;state.spec.right->label=std::string(key)=="Nt(E) and occupancy"?"Occupation fraction":"G/omega [F]";state.spec.right->independentY=true;}
        auto& right=*state.spec.right;auto& native=current->Axes[ImAxis_Y2];
        if(!right.range) right.range=std::array<double,2>{native.Range.Min,native.Range.Max};
        if(!right.independentY && state.view.viewport && right.rescale!=plot::RescaleMode::Fixed && !right.linked) right.range=std::array<double,2>{state.view.viewport->minY,state.view.viewport->maxY};
        native.Flags|=ImPlotAxisFlags_NoDecorations;
        if(right.reverse) native.Flags|=ImPlotAxisFlags_Invert;else native.Flags&=~ImPlotAxisFlags_Invert;
        ImPlot::SetupAxisScale(ImAxis_Y2,[](double value,void* data)->double {try{return plot::AxisForward(*static_cast<plot::AxisSpec*>(data),value);}catch(const std::invalid_argument&){return NAN;}},
            [](double value,void* data)->double {try{return plot::AxisInverse(*static_cast<plot::AxisSpec*>(data),value);}catch(const std::invalid_argument&){return NAN;}},&right);
        ImPlot::SetupAxisLimits(ImAxis_Y2,(*right.range)[0],(*right.range)[1],ImPlotCond_Always);
    }
    if(!state.view.viewport) {
        const auto range=[](const plot::AxisSpec& a) {return a.range.value_or(a.scale==plot::AxisScale::Linear?std::array<double,2>{0,1}:a.scale==plot::AxisScale::Probability || a.scale==plot::AxisScale::Logit?std::array<double,2>{.01,.99}:std::array<double,2>{1,10});};
        const auto a=range(state.spec.x),b=range(state.spec.y);state.view.viewport=plot::Bounds{a[0],a[1],b[0],b[1]};
    }
    auto& metrics=state.metrics;metrics=plot::InteractivePreview(ImGui::GetContentRegionAvail()).metrics;
    metrics.pixelsPerPoint=96.f/72;metrics.fontSizePt=float(page.fontSizePt);
    metrics.font=std::make_shared<const plot::FontAsset>(plot::FontAsset{page.fontFamily,page.fontFile,page.fontWeight,page.fontFaceIndex});
    if(state.view.viewport) {
        const auto& b=*state.view.viewport;
        if(!layer.spec.customAxes || state.spec.x.rescale==plot::RescaleMode::Auto || state.spec.x.rescale==plot::RescaleMode::Normal) ImPlot::SetupAxisLimits(ImAxis_X1,b.minX,b.maxX,ImPlotCond_Always);
        if(!layer.spec.customAxes || state.spec.y.rescale==plot::RescaleMode::Auto || state.spec.y.rescale==plot::RescaleMode::Normal) ImPlot::SetupAxisLimits(ImAxis_Y1,b.minY,b.maxY,ImPlotCond_Always);
    }
    BeginNativeGraphScene(w->Current().plotViews[std::to_string(view)+"."+key],&state.spec,&state.view,&state.editor,metrics);
    current->Flags|=ImPlotFlags_NoLegend;
    ImPlot::PushStyleVar(ImPlotStyleVar_FitPadding,ImVec2(static_cast<float>(state.spec.x.rescaleMargin.value_or(state.spec.padding)*2),static_cast<float>(state.spec.y.rescaleMargin.value_or(state.spec.padding)*2)));

}
void Panel::PlotLine(const char* label,const double* x,const double* y,int count,const ImPlotSpec& style) {
    if(!activeAxes) {plot::RenderSeries({label,{x,y,static_cast<std::size_t>(std::max(0,count))},plot::SeriesKind::Line,plot::FromImPlotStyle(style)});return;}
    plot::SeriesEntryView entry{label,{x,y,static_cast<std::size_t>(std::max(0,count))}};
    const auto& metrics=activeAxes->metrics;
    const bool secondary=ImPlot::GetCurrentPlot()->CurrentY==ImAxis_Y2 && activeAxes->spec.right;
    std::optional<plot::PlotSpec> secondaryAxes;
    if(secondary) {secondaryAxes=activeAxes->spec;secondaryAxes->y=*activeAxes->spec.right;secondaryAxes->y.rugVisible=false;}
    entry.style=plot::FromImPlotStyle(style,metrics);
    auto& project=*w->plotSettings;pl::Id series=0;
    for(auto id:project.children(activeAxes->layer)) if(std::get<pl::Plot>(project.object(id).data).group==label) {series=id;break;}
    if(!series) {
        const auto graph=project.object(activeAxes->layer).parent;
        pl::Id book=0;
        for(auto id:project.children(project.root())) if(project.object(id).name=="ScapsLab results") {book=id;break;}
        std::vector<pl::Object> objects;
        if(!book) {book=project.reserveId();objects.push_back({book,project.root(),"ScapsLab results",0,pl::Workbook{}});}
        const auto sheet=project.reserveId(),cx=project.reserveId(),cy=project.reserveId();series=project.reserveId();
        // Source objects store appearance only; solver arrays remain owned by the domain workflow.
        pl::Column xColumn,yColumn;xColumn.role=pl::Role::X;yColumn.role=pl::Role::Y;
        pl::Plot source;source.worksheet=sheet;source.x=cx;source.y=cy;source.style=entry.style;source.group=label;
        objects.push_back({sheet,book,project.object(graph).name+" / "+label,0,pl::Worksheet{}});
        objects.push_back({cx,sheet,"X",0,std::move(xColumn)});objects.push_back({cy,sheet,"Y",0,std::move(yColumn)});
        objects.push_back({series,activeAxes->layer,label,0,std::move(source)});
        project.change("Register domain plot appearance",std::move(objects)).apply(project);
    }
    const auto& appearance=std::get<pl::Plot>(project.object(series).data);
    entry.id=project.object(series).name+"###"+std::to_string(series);entry.style=appearance.style;entry.kind=appearance.kind;entry.visible=appearance.visible;
    activeAxes->entries.push_back(entry);activeAxes->secondarySeries[series]=secondary;
    plot::RenderSeries(entry,metrics,secondary?&*secondaryAxes:&activeAxes->spec);
    const auto* item=ImPlot::GetItem(entry.id.c_str());
    if(!entry.visible || !item || !item->Show) return;
    const auto valid=[](const auto& axis,double v) {try {return std::isfinite(plot::AxisForward(axis,v)) && !plot::InAxisBreak(axis,v);}catch(const std::invalid_argument&) {return false;}};
    for(int i=0;i<count;++i) if(valid(activeAxes->spec.x,x[i]) && valid(secondary?*activeAxes->spec.right:activeAxes->spec.y,y[i])) {
        auto& b=secondary?activeAxes->rightBounds:activeAxes->dataBounds;
        if(!b) b=plot::Bounds{x[i],x[i],y[i],y[i]};else {b->minX=std::min(b->minX,x[i]);b->maxX=std::max(b->maxX,x[i]);b->minY=std::min(b->minY,y[i]);b->maxY=std::max(b->maxY,y[i]);}
    }
}
void Panel::PlotVerticalLines(const char* label,const double* positions,int count) {
    auto& state=*activeAxes;const auto limits=ImPlot::GetPlotLimits();const auto bounds=state.dataBounds;
    auto& yAxis=ImPlot::GetCurrentPlot()->Axes[ImPlot::GetCurrentPlot()->CurrentY];const auto fit=yAxis.FitExtents;
    auto& data=state.referenceLines.emplace_back(VerticalLinePoints(positions,count,limits.Y.Min,limits.Y.Max));
    PlotLine(label,data[0].data(),data[1].data(),int(data[0].size()));
    // References fit X, but their viewport-spanning endpoints must not expand Y.
    yAxis.FitExtents=fit;
    if(state.dataBounds) {
        const auto& b=*state.dataBounds;
        if(!state.referenceBounds)state.referenceBounds=std::array<double,2>{b.minX,b.maxX};
        else {(*state.referenceBounds)[0]=std::min((*state.referenceBounds)[0],b.minX);(*state.referenceBounds)[1]=std::max((*state.referenceBounds)[1],b.maxX);}
    }
    state.dataBounds=bounds;
}
void Panel::EndAxes(const char* key) {
    auto& state=*activeAxes;
    const auto& metrics=state.metrics;
    ImPlot::SetAxes(ImAxis_X1,ImAxis_Y1);plot::PaintPlotEditorAxes(state.spec,state.view,false,metrics);
    const bool hasYData=state.dataBounds.has_value();
    if(state.referenceBounds) {
        const auto& x=*state.referenceBounds;const auto y=ImPlot::GetPlotLimits().Y;
        if(!state.dataBounds)state.dataBounds=plot::Bounds{x[0],x[1],y.Min,y.Max};
        else {state.dataBounds->minX=std::min(state.dataBounds->minX,x[0]);state.dataBounds->maxX=std::max(state.dataBounds->maxX,x[1]);}
    }
    EndGraph();ImPlot::PopStyleVar();
    if(state.editor.details) {
        state.editor.context=pl::describePlotDetails(*w->plotSettings,state.layer);
        for(auto& layer:state.editor.context.layers) for(auto& item:layer.plots)
            for(const auto& entry:state.entries) if(plot::SeriesKey(entry.id)==std::to_string(item.id)) item.source="ScapsLab / "+item.appearance.name+" [native data, "+std::to_string(entry.data.count)+" points]";
    }
    state.editor.source=[owner=w,source=&state](pl::Id sheet) {
        auto out=pl::describePlotSource(*owner->plotSettings,sheet);
        for(auto id:owner->plotSettings->children(source->layer)) {
            const auto& item=std::get<pl::Plot>(owner->plotSettings->object(id).data);if(item.worksheet!=sheet) continue;
            for(const auto& entry:source->entries) if(plot::SeriesKey(entry.id)==std::to_string(id)) {
                const auto secondary=source->secondarySeries.find(id);
                const auto& yAxis=secondary!=source->secondarySeries.end() && secondary->second && source->spec.right?*source->spec.right:source->spec.y;
                out.columns={{plot::AxisLabel(source->spec.x),"",entry.data.x,nullptr,entry.data.count},
                    {plot::AxisLabel(yAxis),"",entry.data.y,nullptr,entry.data.count}};
            }
        }
        return out;
    };
    plot::RenderPlotEditor(key,state.spec,state.entries.data(),state.entries.size(),state.view,state.editor,metrics);
    CaptureNativeGraphLegend(w->Current().plotViews[std::to_string(view)+"."+key],state.spec,state.view);
    auto pending=std::move(state.editor.pending);state.editor.pending.clear();
    auto object=w->plotSettings->object(state.layer);auto& saved=std::get<pl::Layer>(object.data);saved.view=state.view;
    const auto fitBounds=[&](plot::PlotSpec spec,const std::optional<plot::Bounds>& raw)->std::optional<plot::Bounds> {
        if(!raw) return {};
        const double x[]={raw->minX,raw->maxX},y[]={raw->minY,raw->maxY};const plot::SeriesEntryView data{"fit",{x,y,2}};
        spec.bounds.reset();spec.autoFit=plot::AutoFit::Always;return plot::ResolveBounds(spec,&data,1,{});
    };
    if(const auto fit=fitBounds(state.spec,state.dataBounds)) {
        auto& b=*saved.view.viewport;
        if(!saved.spec.customAxes || state.spec.x.rescale==plot::RescaleMode::Auto || (state.dataChanged && state.spec.x.rescale==plot::RescaleMode::Normal)) {b.minX=fit->minX;b.maxX=fit->maxX;}
        if(hasYData && (!saved.spec.customAxes || state.spec.y.rescale==plot::RescaleMode::Auto || (state.dataChanged && state.spec.y.rescale==plot::RescaleMode::Normal))) {b.minY=fit->minY;b.maxY=fit->maxY;}
    }
    if(state.spec.right && state.rightBounds) {
        auto spec=state.spec;spec.y=*state.spec.right;
        if(const auto fit=fitBounds(spec,state.rightBounds);fit && (!saved.spec.customAxes || spec.y.rescale==plot::RescaleMode::Auto || (state.dataChanged && spec.y.rescale==plot::RescaleMode::Normal))) state.spec.right->range=std::array<double,2>{fit->minY,fit->maxY};
        if(saved.spec.customAxes) saved.spec.right=state.spec.right;
    }
    if(!saved.spec.customAxes) {auto initial=state.spec;initial.customAxes=false;saved.spec=std::move(initial);}
    w->plotSettings->change("Plot viewport",{std::move(object)}).apply(*w->plotSettings);
    for(auto edit:pending) {
        if(edit.kind==plot::PlotEditKind::Rescale && state.dataBounds) {
            const auto& b=*state.dataBounds;const double x[]={b.minX,b.maxX},y[]={b.minY,b.maxY};
            const plot::SeriesEntryView data{"fit",{x,y,2}};auto fit=state.spec;fit.bounds.reset();fit.autoFit=plot::AutoFit::Always;
            edit.bounds=plot::ResolveBounds(fit,&data,1,{});
            if(!hasYData && edit.bounds){edit.bounds->minY=state.view.viewport->minY;edit.bounds->maxY=state.view.viewport->maxY;}
        }
        if(edit.kind==plot::PlotEditKind::Axis && edit.axis && edit.axisBefore && (edit.axis->rescaleMargin!=edit.axisBefore->rescaleMargin || !(edit.axis->ticks==edit.axisBefore->ticks)) && edit.axis->rescale!=plot::RescaleMode::Fixed) {
            auto fit=state.spec;if(edit.side==plot::AxisSide::Bottom) fit.x=*edit.axis;else fit.y=*edit.axis;
            const auto& raw=edit.side==plot::AxisSide::Right?state.rightBounds:state.dataBounds;
            if(const auto bounds=hasYData || edit.side==plot::AxisSide::Bottom || edit.side==plot::AxisSide::Top?fitBounds(fit,raw):std::nullopt)
                edit.axis->range=edit.side==plot::AxisSide::Bottom?std::array<double,2>{bounds->minX,bounds->maxX}:std::array<double,2>{bounds->minY,bounds->maxY};
        }
        const auto result=w->EditPlot(state.layer,edit);
        state.view=std::get<pl::Layer>(w->plotSettings->object(state.layer).data).view;
        if(!result) state.editor.error=result.Error().technicalDetails;
    }
    activeAxes=nullptr;
}
void Panel::Send(const Json &r) { const auto response=w->Dispatch(r); if(!response.at("ok").get<bool>()) {w->status=response.at("error").at("message");w->response=response;} }
namespace {
void BeginRow(const char *label) {ImGui::PushID(label);sst::ui::widgets::BeginLabelledRow(label);}
void EndRow() {sst::ui::widgets::EndLabelledRow();ImGui::PopID();}
std::uint64_t gesture=0;
void TrackGesture() {if(ImGui::IsItemActivated()) ++gesture;}
bool Toggle(const char *label,bool &value) {BeginRow(label);const bool changed=ImGui::Checkbox("##value",&value);TrackGesture();EndRow();return changed;}
void TextInput(const char *label,char *text,std::size_t size) {
    BeginRow(label);ImGui::InputText("##value",text,size,ImGuiInputTextFlags_AutoSelectAll);EndRow();
}
}
static bool Number(const char *label,Json &j,const char *key,double scale=1) {
    const auto &n=j.at(key); if(!n.is_number()) return false;
    const std::string k=key; double value=n.get<double>()*scale;
    const bool logarithmic=k=="Nd_m3" || k=="Na_m3" || k=="Nc_ref_m3" || k=="Nv_ref_m3" || k=="Sn_m_s" || k=="Sp_m_s" ||
        k=="residual_tolerance" || k=="adaptive_target_relative_J_error" || k=="frequency_Hz" || k=="start_Hz" || k=="stop_Hz";
    BeginRow(label); bool changed=false;
    if(logarithmic || k=="Nt_m3" || k=="Nt_m2" || k=="peak_density_m2_eV" || k.find("sigma_")!=std::string::npos || k=="area_m2" || k=="series_ohm_m2" || k=="shunt_ohm_m2") {
        const bool density=k=="Nd_m3" || k=="Na_m3" || k=="Nc_ref_m3" || k=="Nv_ref_m3";
        const bool zeroAllowed=k=="Nd_m3" || k=="Na_m3" || k=="Sn_m_s" || k=="Sp_m_s" || k=="series_ohm_m2" || k=="Nt_m3" || k=="Nt_m2" || k=="peak_density_m2_eV" || k.find("sigma_")!=std::string::npos;
        bool zero=value==0;
        if(zeroAllowed) {ImGui::TextUnformatted("Zero");ImGui::SameLine();changed=ImGui::Checkbox("##zero",&zero);TrackGesture();ImGui::SameLine();}
        int exponent=value>0?int(std::floor(std::log10(value))):(density?14:0);
        float mantissa=value>0?float(value/std::pow(10.,exponent)):1.f;
        if(zero) ImGui::TextUnformatted("0");else ImGui::Text("%.2f x 10^%d",mantissa,exponent);
        ImGui::BeginDisabled(zero);
        ImGui::SetNextItemWidth(std::max(40.f,(ImGui::GetContentRegionAvail().x-ImGui::GetStyle().ItemSpacing.x)*.64f));
        changed|=ImGui::SliderFloat("##mantissa",&mantissa,1.f,9.99f,"");TrackGesture();if(ImGui::IsItemHovered()) ImGui::SetTooltip("Mantissa: Ctrl+click for exact typing.");ImGui::SameLine();
        ImGui::SetNextItemWidth(-1);changed|=ImGui::SliderInt("##exponent",&exponent,density?0:-30,density?23:20,"");TrackGesture();
        ImGui::EndDisabled();
        if(zero) ImGui::TextWrapped("Clear Zero to edit.");
        if(changed) value=zero?0:double(mantissa)*std::pow(10.,exponent);
    } else if(k=="points_per_layer" || k=="points" || k=="max_newton_iterations") {
        int v=int(value);const int minimum=k=="points_per_layer"?3:k=="points"?2:1;
        ImGui::Text("%d",v);ImGui::SetNextItemWidth(-1);
        changed=ImGui::SliderInt("##value",&v,minimum,k=="max_newton_iterations"?1000:2000,"");TrackGesture();value=v;
    } else {
        double lo=0.0,hi=10.0;
        if(k=="thickness_m") {lo=0.01;hi=50;}
        else if(k=="eps_r") {lo=1;hi=40;}
        else if(k=="Eg_eV") {lo=0.1;hi=5;}
        else if(k=="chi_eV" || k=="phi_m_eV") {lo=1;hi=7;}
        else if(k=="mu_n_m2_V_s" || k=="mu_p_m2_V_s") {lo=0.1;hi=5000;}
        else if(k=="temperature_K") {lo=100;hi=600;}
        else if(k=="step_V") {lo=0.001;hi=0.2;}
        else if(k=="characteristic_energy_eV") {lo=0.001;hi=1;}
        else if(k=="gaussian_width" || k=="tail_width") {lo=1;hi=20;}
        else {lo=-5;hi=5;}
        ImGui::Text("%.7g",value);ImGui::SetNextItemWidth(-1);
        changed=ImGui::SliderScalar("##value",ImGuiDataType_Double,&value,&lo,&hi,"");TrackGesture();
    }
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Ctrl+click to enter an exact value. Values are validated before applying.");
    EndRow();
    if(changed) j[key]=(k=="points_per_layer" || k=="points" || k=="max_newton_iterations")?Json(std::int64_t(value/scale)):Json(value/scale);
    return changed;
}
static bool Choice(const char *label,Json &j,const char *key,std::initializer_list<std::pair<const char*,const char*>> items) {
    const auto current=j.at(key).get<std::string>(); bool changed=false;
    const char *preview=current.c_str(); for(const auto &[name,value]:items) if(current==value) preview=name;
    BeginRow(label);
    if(ImGui::BeginCombo("##value",preview)) {for(const auto &[name,value]:items) if(ImGui::Selectable(name,current==value)) {j[key]=value;changed=true;++gesture;} ImGui::EndCombo();} EndRow();return changed;
}
void Panel::RenderContent() {
    if(view==10) {
        const auto saved=w->Current().plotViews.find("10.I-V compare");
        if(saved!=w->Current().plotViews.end() && saved->second.saved)absoluteLog=saved->second.yScale==ImPlotScale_Log10;
    }
    if(!placed && !gallery) {auto s=GetState();const auto *vp=ImGui::GetMainViewport();s.x+=vp->Pos.x;s.y+=vp->Pos.y;ApplyState(s);placed=true;}
    ImGui::TextDisabled("SCAPSLAB / %s",names[view]);
    if(view==4 || view==5 || (w->response.is_object() && !w->response.value("ok",true))) ImGui::TextWrapped("%s",w->status.c_str()); ImGui::Separator();
    if(view==15) {Devices();return;}
    if(view==10) {Compare();return;}
    if(view==5) {Results();return;}
    if(view>=6 && view<10) {AC();return;}
    const bool replacing=w->pending && (w->pending->request.at("operation")=="project_load" || w->pending->request.at("operation")=="load" || w->pending->request.at("operation")=="layer");
    ImGui::BeginDisabled(replacing);
    if(view==0) {
        char name[256];std::snprintf(name,sizeof(name),"%s",w->project.name.c_str());
        BeginRow("Project name");if(ImGui::InputText("##name",name,sizeof(name),ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll)) Send({{"operation","project_edit"},{"name",name}});EndRow();
        ImGui::TextWrapped("%s",w->path.c_str());
        if(w->dirty) ImGui::TextColored(ImVec4(1,.7f,.3f,1),"Unsaved changes *");
        if(ImGui::Button("Open")) w->fileAction="open";ImGui::SameLine();
        if(ImGui::Button("Save")) w->fileAction="save";ImGui::SameLine();
        if(ImGui::Button("Save As")) w->fileAction="save_as";
        if(ImGui::Button("Undo")) Send({{"operation","undo"}});ImGui::SameLine();
        if(ImGui::Button("Redo")) Send({{"operation","redo"}});
        ImGui::Text("%d devices | active: %s",int(w->project.devices.size()),w->Current().name.c_str());
        if(!w->Current().document.is_null()) {
            ImGui::Text("Case: %s",w->Current().document.at("case_id").get<std::string>().c_str());
            ImGui::Text("Layers: %d",int(w->Current().document.at("layers").size()));
            ImGui::TextWrapped("Full YAML mapping is retained, including defects, interfaces, illumination and external elements. Layer IDs persist in scapslab_id.");
            ImGui::TextDisabled("Ctrl+click sliders for exact values. Ctrl+A selects all text.");
        }
    } else if(w->Current().document.is_object()) {
        auto draft=w->Current().document;
        if(!w->edits.empty()) draft=w->edits.back().at("document");
        else if(w->pending && w->pendingDevice==w->project.active_device && w->pending->request.value("operation",std::string{})=="edit" && w->pending->request.contains("document")) draft=w->pending->request.at("document");
        bool changed=false;
        if(view==11 || view==12) {
            const bool wide=ImGui::GetContentRegionAvail().x>750;
            if(wide) {ImGui::BeginTable("Editor and preview",2,ImGuiTableFlags_SizingStretchSame);ImGui::TableNextColumn();}
            changed|=Defects(draft,view==12);
            if(wide) ImGui::TableNextColumn();
            Preview(view==12);
            if(wide) ImGui::EndTable();
        }
        else if(view==13) {
            auto &e=draft["external"];
            ImGui::TextWrapped("R_area = R x area. The solver stores Ohm m^2; controls show Ohm cm^2. Rs = 0 is allowed.");
            changed|=Number("Device area [cm^2]",e,"area_m2",1e4);
            changed|=Number("Rs area [Ohm cm^2]",e,"series_ohm_m2",1e4);
            bool open=e["shunt_ohm_m2"].is_string();
            if(Toggle("Rsh infinite (open)",open)) {e["shunt_ohm_m2"]=open?Json(".inf"):Json(1.0);changed=true;}
            if(!open) changed|=Number("Rsh area [Ohm cm^2]",e,"shunt_ohm_m2",1e4);
            const double area=e.at("area_m2");
            ImGui::Text("Rs = %.6g Ohm",e.at("series_ohm_m2").get<double>()/area);
            if(open) ImGui::TextUnformatted("Rsh = infinite Ohm");else ImGui::Text("Rsh = %.6g Ohm",e.at("shunt_ohm_m2").get<double>()/area);
        } else if(view==14) changed|=Structure(draft);
        else if(view==1) {
            auto &layers=draft["layers"]; auto &selected=w->Current().selectedLayer; selected=std::clamp(selected,0,int(layers.size())-1);
            BeginRow("Layer");if(ImGui::BeginCombo("##layer",layers[selected].at("name").get<std::string>().c_str())) {
                for(int i=0;i<int(layers.size());++i) {ImGui::PushID(i); if(ImGui::Selectable(layers[i].at("name").get<std::string>().c_str(),selected==i)) selected=i; ImGui::PopID();} ImGui::EndCombo();
            }
            EndRow();
            auto &l=layers[selected]; const auto id=l.at("scapslab_id");
            if(ImGui::Button("Add")) Send({{"operation","layer"},{"action","add"}}); ImGui::SameLine();
            if(ImGui::Button("Remove")) Send({{"operation","layer"},{"action","remove"},{"layer_id",id}}); ImGui::SameLine();
            if(ImGui::Button("Up") && selected>0) Send({{"operation","layer"},{"action","move"},{"layer_id",id},{"index",selected-1}}); ImGui::SameLine();
            if(ImGui::Button("Down") && selected+1<int(layers.size())) Send({{"operation","layer"},{"action","move"},{"layer_id",id},{"index",selected+1}});
            ImGui::TextDisabled("Stable ID: %s",id.get<std::string>().c_str());
            char name[256]; std::snprintf(name,sizeof(name),"%s",l.at("name").get<std::string>().c_str());
            BeginRow("Name");if(ImGui::InputText("##name",name,sizeof(name),ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll)) {l["name"]=name;changed=true;++gesture;}EndRow();
            changed|=Number("Thickness [µm]",l,"thickness_m",1e6);
            auto &m=l["material"];
            changed|=Number("Relative permittivity",m,"eps_r"); changed|=Number("Band gap [eV]",m,"Eg_eV"); changed|=Number("Affinity [eV]",m,"chi_eV");
            changed|=Number("Nc [cm^-3]",m,"Nc_ref_m3",1e-6); changed|=Number("Nv [cm^-3]",m,"Nv_ref_m3",1e-6);
            changed|=Number("Electron mobility [cm^2/(V s)]",m,"mu_n_m2_V_s",1e4); changed|=Number("Hole mobility [cm^2/(V s)]",m,"mu_p_m2_V_s",1e4);
            changed|=Number("Donors [cm^-3]",l["doping"],"Nd_m3",1e-6); changed|=Number("Acceptors [cm^-3]",l["doping"],"Na_m3",1e-6);
        } else if(view==2) {
            for(const auto *side:{"left","right"}) {
                ImGui::PushID(side); ImGui::SeparatorText(side); auto &c=draft["contacts"][side];
                const bool flat=c.value("flat_band",false);
                ImGui::BeginDisabled(flat);changed|=Number("Work function [eV]",c,"phi_m_eV");ImGui::EndDisabled();
                if(flat) ImGui::TextWrapped("Work function is derived from the adjacent material in Flat band mode. Select Work function to edit it.");
                int mode=c.contains("flat_band")?(c["flat_band"].get<bool>()?2:1):0;
                BeginRow("Boundary mode");if(ImGui::Combo("##mode",&mode,"Legacy default\0Work function\0Flat band\0")) {if(mode==0)c.erase("flat_band");else c["flat_band"]=mode==2;changed=true;++gesture;}EndRow();
                for(const auto *key:{"Sn_m_s","Sp_m_s"}) {
                    ImGui::PushID(key); bool infinite=c[key].is_string();
                    if(Toggle(key==std::string("Sn_m_s")?"Infinite Sn [m/s]":"Infinite Sp [m/s]",infinite)) {c[key]=infinite?Json(".inf"):Json(1e5);changed=true;}
                    
                    if(!infinite) changed|=Number("Surface velocity [m/s]",c,key);
                    else ImGui::TextDisabled("S is infinite: clear the toggle to edit velocity [m/s]."); ImGui::PopID();
                }
                ImGui::PopID();
            }
            const auto &computed=w->Current().bandResult.empty()?w->Current().result:w->Current().bandResult;
            if(computed.contains("contact_phi_eV") && ImGui::CollapsingHeader("Contact view",ImGuiTreeNodeFlags_DefaultOpen)) {
                double total=0;for(const auto &layer:draft.at("layers")) total+=layer.at("thickness_m").get<double>()*1e6;
                const double x[]={0,total},phi[]={computed.at("contact_phi_eV")[0],computed.at("contact_phi_eV")[1]};
                ImGui::Text("Effective phi: left %.3f eV | right %.3f eV",phi[0],phi[1]);
                if(BeginGraph("Contact work functions",ImVec2(-1,180))) {
                    ImPlot::SetupAxes("Position [um]","phi [eV]");BeginAxes("Contact work functions","Position [um]","phi [eV]");
                    PlotLine("Contacts",x,phi,2,{ImPlotProp_Marker,ImPlotMarker_Square,ImPlotProp_MarkerSize,6.f});EndAxes("Contact work functions");
                }
            }
        } else if(view==3) {
            changed|=Choice("Constants",draft,"constants_mode",{{"CODATA","codata"},{"SCAPS compatible","scaps_compat"}});
            changed|=Choice("Mobility µ(T)",draft,"mobility_temperature_model",{{"Constant","constant"},{"SqrtT","sqrt_T"},{"Arora (Caughey-Thomas T)","caughey_thomas_T"}});
            ImGui::TextWrapped("Arora uses the sourced caughey_thomas material parameters from the project; missing parameters are reported by the core.");
            auto &mesh=draft["mesh"];
            changed|=Choice("Mesh level",mesh,"adaptivity_level",{{"0","0"},{"1","1"},{"2","2"},{"3","3"},{"A","A"}});
            changed|=Number("Target relative J error",mesh,"adaptive_target_relative_J_error");
            changed|=Number("Points per layer",mesh,"points_per_layer");
            changed|=Number("Newton residual tolerance",draft["solver"],"residual_tolerance");
            changed|=Number("Newton iteration limit",draft["solver"],"max_newton_iterations");
        } else if(view==4) {
            changed|=Number("Start [V]",draft["voltage"],"start_V"); changed|=Number("Stop [V]",draft["voltage"],"stop_V");
            changed|=Number("Step [V]",draft["voltage"],"step_V"); changed|=Number("T [K]",draft,"temperature_K");
            ImGui::TextWrapped("Applied voltage: left minus right. Signed J follows the scaps_core terminal-current convention.");
            bool automatic=w->autoRecalculate;
            if(Toggle("Auto I-V",automatic)) Send({{"operation","auto_recalculate"},{"enabled",automatic}});
            ImGui::BeginDisabled(w->Busy());
            if(ImGui::Button("Calculate I-V")) Send({{"operation","run"}});
            ImGui::EndDisabled();
            bool bandAutomatic=w->autoRecalculateBand;
            if(Toggle("Auto band",bandAutomatic)) Send({{"operation","auto_recalculate"},{"enabled",w->autoRecalculate},{"band_enabled",bandAutomatic}});
            ImGui::BeginDisabled(w->Busy());
            if(ImGui::Button("Recalculate band")) Send({{"operation","band"},{"voltage_V",w->Current().biasVoltage_V}});
            ImGui::EndDisabled();
            if(w->Busy()) ImGui::TextDisabled("Calculation active: wait or Cancel. Parameter edits cancel an outdated sweep.");
        }
        if(changed) Send({{"operation","edit"},{"document",draft},{"gesture_id",std::to_string(gesture)}});
    }
    ImGui::EndDisabled();
    if(replacing) ImGui::TextWrapped("Project structure is changing; editing resumes when the operation finishes.");
    if(view==4 && w->active) {
        const auto j=w->jobs->GetJob(w->active); if(j) {ImGui::ProgressBar(j->totalWork>0?j->completedWork/j->totalWork:0);ImGui::TextWrapped("%s",j->currentStage.c_str());}
        if(ImGui::Button("Cancel")) Send({{"operation","cancel"}});
        ImGui::TextWrapped("Cancellation takes effect after mesh preparation or the current Newton solve.");
    }
}
bool Panel::Defects(Json &draft,bool sheet) {
    bool changed=false;auto &layers=draft["layers"];
    if(sheet && layers.size()<2) {ImGui::TextWrapped("Add a second layer to create a heterointerface.");return false;}
    auto &selected=sheet?w->Current().selectedInterface:w->Current().selectedLayer;
    selected=std::clamp(selected,0,int(layers.size())-(sheet?2:1));
    BeginRow(sheet?"Interface":"Layer");
    const auto name=layers[selected].at("name").get<std::string>()+(sheet?" / "+layers[selected+1].at("name").get<std::string>():"");
    if(ImGui::BeginCombo("##selection",name.c_str())) {
        for(int i=0;i<int(layers.size())-(sheet?1:0);++i) {
            ImGui::PushID(i);const auto label=layers[i].at("name").get<std::string>()+(sheet?" / "+layers[i+1].at("name").get<std::string>():"");
            if(ImGui::Selectable(label.c_str(),selected==i)) {selected=i;selectedDefect=0;}ImGui::PopID();
        }ImGui::EndCombo();
    }EndRow();
    auto &defects=sheet?draft["interface_defects"]:layers[selected]["defects"];
    if(!defects.is_array()) defects=Json::array();
    if(ImGui::Button("Add defect")) {
        auto d=NewDefect(sheet);unsigned n=1;std::set<std::string> ids;
        if(sheet) for(const auto &v:defects) ids.insert(v.at("id"));
        else for(const auto &l:layers) for(const auto &v:l["defects"]) ids.insert(v.at("scapslab_id"));
        const std::string prefix=sheet?"interface-defect-":"defect-";
        while(ids.contains(prefix+std::to_string(n))) ++n;
        d[sheet?"id":"scapslab_id"]=prefix+std::to_string(n);if(sheet) d["left_layer_index"]=selected;
        defects.push_back(d);selectedDefect=int(defects.size())-1;changed=true;++gesture;
    }
    std::vector<int> indices;for(int i=0;i<int(defects.size());++i) if(!sheet || defects[i].at("left_layer_index")==selected) indices.push_back(i);
    if(indices.empty()) {ImGui::TextUnformatted("No defects on this object.");return changed;}
    if(std::find(indices.begin(),indices.end(),selectedDefect)==indices.end()) selectedDefect=indices.front();
    BeginRow("Defect ID");
    if(ImGui::BeginCombo("##defect",defects[selectedDefect].at(sheet?"id":"scapslab_id").get<std::string>().c_str())) {
        for(int i:indices) if(ImGui::Selectable(defects[i].at(sheet?"id":"scapslab_id").get<std::string>().c_str(),i==selectedDefect)) selectedDefect=i;
        ImGui::EndCombo();
    }EndRow();
    ImGui::Text("%d defects on this %s",int(indices.size()),sheet?"interface":"layer");
    if(ImGui::Button("Remove selected defect")) {defects.erase(defects.begin()+selectedDefect);++gesture;return true;}
    auto &d=defects[selectedDefect];
    // Materialize editor defaults without replacing imported values or unknown fields.
    auto defaults=NewDefect(sheet);defaults.update(d,true);d=std::move(defaults);
    if(!sheet) {
        bool amphoteric=d.value("amphoteric",false);
        if(Toggle("Amphoteric (+/0/-)",amphoteric)) {d["amphoteric"]=amphoteric;if(amphoteric)d["energy_distribution"]="single";changed=true;}
        if(amphoteric) {
            bool correlated=d.value("correlated",true);if(Toggle("Correlated transitions",correlated)) {d["correlated"]=correlated;changed=true;}
            changed|=Number("Second Et offset [eV]",d,"second_energy_offset_eV");
            changed|=Number("Second sigma n [cm^2]",d,"second_sigma_n_m2",1e4);
            changed|=Number("Second sigma p [cm^2]",d,"second_sigma_p_m2",1e4);
        }
        if(amphoteric) ImGui::TextWrapped("Amphoteric model: two discrete transitions.");
        ImGui::BeginDisabled(amphoteric);
        changed|=Choice("Distribution",d,"energy_distribution",{{"Discrete","single"},{"Uniform","uniform"},{"Gaussian","gaussian"},{"CB tail","cb_tail"},{"VB tail","vb_tail"}});
        ImGui::EndDisabled();
        changed|=Choice("Energy reference",d,"energy_reference",{{"Ec - offset","relative_to_Ec"},{"Ev + offset","relative_to_Ev"},{"Ei + offset","relative_to_Ei"}});
        changed|=Number("Integrated Nt [cm^-3]",d,"Nt_m3",1e-6);
        changed|=Number("sigma n [cm^2]",d,"sigma_n_m2",1e4);changed|=Number("sigma p [cm^2]",d,"sigma_p_m2",1e4);
        changed|=Choice("Normalization",d,"distribution_normalization",{{"SCAPS analytic integral","scaps"},{"In-gap continuum integral","normalized_continuum"}});
    } else {
        auto previous=d;
        const bool shapeChanged=Choice("Distribution",d,"energy_distribution",{{"Discrete","single"},{"Uniform","uniform"},{"Gaussian","gaussian"}});
        changed|=shapeChanged;
        const char *refs[]={"3: higher Ev + offset","4: lower Ec - offset","5: left Ei + offset","6: right Ei + offset","7: left Ev + offset","8: right Ev + offset","9: overlap midgap + offset"};
        int ref=d.at("energy_reference").get<int>()-3;BeginRow("Energy reference");
        if(ImGui::Combo("##reference",&ref,refs,7)) {d["energy_reference"]=ref+3;changed=true;++gesture;}EndRow();
        if(d.at("energy_distribution")=="single") ImGui::TextWrapped("Discrete states use integrated sheet Nt; peak density applies to distributions.");
        ImGui::BeginDisabled(d.at("energy_distribution")=="single");
        const bool conventionChanged=Choice("Sheet density convention",d,"density_convention",{{"Integrated sheet","integrated_sheet"},{"SCAPS peak / eV","scaps_peak"}});
        ImGui::EndDisabled();
        if(shapeChanged || conventionChanged) {ChangeSheetDistribution(previous,d.at("energy_distribution"),d.at("density_convention"));d=std::move(previous);changed=true;}
        if(d.at("energy_distribution")=="single" || d.at("density_convention")=="integrated_sheet") {
            changed|=Number("Sheet Nt [cm^-2]",d,"Nt_m2",1e-4);
        } else {changed|=Number("Peak Dit [cm^-2/eV]",d,"peak_density_m2_eV",1e-4);}
        changed|=Number("Left sigma n [cm^2]",d,"sigma_n_left_m2",1e4);changed|=Number("Left sigma p [cm^2]",d,"sigma_p_left_m2",1e4);
        changed|=Number("Right sigma n [cm^2]",d,"sigma_n_right_m2",1e4);changed|=Number("Right sigma p [cm^2]",d,"sigma_p_right_m2",1e4);
    }
    ImGui::BeginDisabled(!sheet && d.value("amphoteric",false));
    changed|=Choice("Charge type",d,"charge_type",{{"Neutral","neutral"},{"Donor (+/0)","donor_like"},{"Acceptor (0/-)","acceptor_like"}});
    ImGui::EndDisabled();
    changed|=Number("Et offset [eV]",d,"energy_offset_eV");
    if(d.at("energy_distribution")!="single") {
        changed|=Number("Characteristic energy [eV]",d,"characteristic_energy_eV");
        if(d.at("energy_distribution")=="gaussian") changed|=Number("Gaussian span [Echar]",d,"gaussian_width");
        if(d.at("energy_distribution")=="cb_tail" || d.at("energy_distribution")=="vb_tail") changed|=Number("Tail span [Echar]",d,"tail_width");
        ImGui::TextWrapped("Gaussian: exp(-((E-Et)/Echar)^2), sigma = Echar/sqrt(2). Uniform width = Echar. Tails decay from the selected reference offset.");
    }
    return changed;
}
void Panel::Preview(bool sheet) {
    if(w->Current().bandResult.empty() && w->Current().result.empty()) {ImGui::TextWrapped("Preview waiting for auto-recalculate band. The previous model's occupancy is cleared on every edit.");return;}
    const auto &point=PointAtBias(w->Current().result,w->Current().bandResult,w->Current().selectedBias);
    ImGui::TextWrapped("Occupancy at %.5g V, %.5g K | %s | %s",point.at("voltage_V").get<double>(),w->Current().document.at("temperature_K").get<double>(),sheet?"interface sheet":"layer midpoint",point.value("validity_status",std::string("unknown")).c_str());
    ImPlot::PushStyleVar(ImPlotStyleVar_FitPadding,ImVec2(.03f,.08f));
    if(!BeginGraph("Nt(E) and occupancy",ImVec2(-1,260))) {ImPlot::PopStyleVar();return;}
    ImPlot::SetupAxes("E - Ev [eV]",sheet?"Dit [cm^-2/eV]":"Nt [cm^-3/eV]",ImPlotAxisFlags_AutoFit,ImPlotAxisFlags_AutoFit);
    ImPlot::SetupAxis(ImAxis_Y2,"Occupation fraction",ImPlotAxisFlags_AuxDefault);ImPlot::SetupAxisLimits(ImAxis_Y2,-.05,1.05,ImGuiCond_Always);
    BeginAxes("Nt(E) and occupancy","E - Ev [eV]",sheet?"Dit [cm^-2/eV]":"Nt [cm^-3/eV]");
    bool edgesDrawn=false;
    for(const auto &c:point.at("defect_previews")) {
        if(c.at("sheet").get<bool>()!=sheet) continue;
        if(sheet?c.at("left_layer_index")!=w->Current().selectedInterface:c.at("layer_id")!=w->Current().document.at("layers")[w->Current().selectedLayer].at("scapslab_id")) continue;
        const auto id=c.at("id").get<std::string>();auto x=c.at("energy_eV").get<std::vector<double>>(),y=c.at(sheet?"density_m2_eV":"density_m3_eV").get<std::vector<double>>();
        for(auto &v:y) v*=sheet?1e-4:1e-6;
        ImPlot::SetAxes(ImAxis_X1,ImAxis_Y1);
        if(c.at("single").get<bool>()) {const double e=c.at("level_energy_eV");PlotVerticalLines((id+" (discrete Nt)").c_str(),&e,1);if(c.contains("second_level_energy_eV")) {const double e2=c.at("second_level_energy_eV");PlotVerticalLines((id+" second transition").c_str(),&e2,1);}}
        else PlotLine(id.c_str(),x.data(),y.data(),int(x.size()));
        if(!edgesDrawn) {const auto edges=c.at("band_edges_eV").get<std::vector<double>>();PlotVerticalLines(sheet?"EvL / EcL / EvR / EcR":"Ev / Ec",edges.data(),int(edges.size()));edgesDrawn=true;}
        if(point.at("status")=="Converged") {
            x=c.at("occupation_energy_eV").get<std::vector<double>>();y.clear();for(const auto &v:c.at("occupation")) y.push_back(v.is_number()?v.get<double>():NAN);
            ImPlot::SetAxes(ImAxis_X1,ImAxis_Y2);plot::RenderSeries({id+(c.at("amphoteric").get<bool>() && c.at("correlated").get<bool>()?" P-":" f"),{x.data(),y.data(),x.size()},plot::SeriesKind::Scatter});
        }
    }EndAxes("Nt(E) and occupancy");ImPlot::PopStyleVar();
}
bool Panel::Structure(Json &draft) {
    auto &layers=draft["layers"];double total=0,emin=0,emax=-1e10;
    for(const auto &l:layers) {total+=l.at("thickness_m").get<double>();const auto &m=l.at("material");emin=std::min(emin,-m.at("chi_eV").get<double>()-m.at("Eg_eV").get<double>());emax=std::max(emax,-m.at("chi_eV").get<double>());}
    ImGui::TextWrapped("Structure to scale | total %.5g um. Click layer/interface; drag a layer's right edge to change thickness.",total*1e6);
    const auto origin=ImGui::GetCursorScreenPos();const float width=std::max(1.f,ImGui::GetContentRegionAvail().x),height=158;
    auto *draw=ImGui::GetWindowDrawList();double offset=0;bool changed=false;
    auto y=[&](double e){return origin.y+16+float((emax-e)/(emax-emin))*78;};
    for(int i=0;i<int(layers.size());++i) {
        auto &l=layers[i];const auto &m=l.at("material");const float x1=origin.x+float(offset/total)*width;offset+=l.at("thickness_m").get<double>();const float x2=origin.x+float(offset/total)*width;
        draw->AddRectFilled(ImVec2(x1,origin.y),ImVec2(x2,origin.y+height),w->Current().selectedInterface<0 && w->Current().selectedLayer==i?IM_COL32(44,86,116,255):IM_COL32(25+15*(i%3),48,67,255));
        const double ec=-m.at("chi_eV").get<double>(),ev=ec-m.at("Eg_eV").get<double>();
        draw->AddLine(ImVec2(x1,y(ec)),ImVec2(x2,y(ec)),IM_COL32(110,200,255,255),2);draw->AddLine(ImVec2(x1,y(ev)),ImVec2(x2,y(ev)),IM_COL32(255,173,110,255),2);
        if(i>0) {const auto &a=layers[i-1].at("material");const double prevEc=-a.at("chi_eV").get<double>();draw->AddLine(ImVec2(x1,y(prevEc)),ImVec2(x1,y(ec)),IM_COL32(110,200,255,255),2);draw->AddLine(ImVec2(x1,y(prevEc-a.at("Eg_eV").get<double>())),ImVec2(x1,y(ev)),IM_COL32(255,173,110,255),2);}
        draw->PushClipRect(ImVec2(x1+2,origin.y),ImVec2(x2-2,origin.y+height),true);
        draw->AddText(ImVec2(x1+5,origin.y+100),IM_COL32_WHITE,l.at("name").get<std::string>().c_str());
        char parameters[100];std::snprintf(parameters,sizeof(parameters),"chi %.3g eV | Eg %.3g eV",-ec,ec-ev);
        if(x2-x1>ImGui::CalcTextSize(parameters).x+10) draw->AddText(ImVec2(x1+5,origin.y+120),IM_COL32(205,220,235,255),parameters);
        draw->PopClipRect();
        ImGui::PushID(i);ImGui::SetCursorScreenPos(ImVec2(x1,origin.y));ImGui::InvisibleButton("##select-layer",ImVec2(std::max(1.f,x2-x1-7),height));
        if(ImGui::IsItemClicked()) {w->Current().selectedLayer=i;w->Current().selectedInterface=-1;w->focusLayers=true;}
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s | %.6g um | chi %.4g eV | Eg %.4g eV",l.at("name").get<std::string>().c_str(),l.at("thickness_m").get<double>()*1e6,m.at("chi_eV").get<double>(),m.at("Eg_eV").get<double>());
        ImGui::SetCursorScreenPos(ImVec2(x2-7,origin.y));ImGui::InvisibleButton("##thickness-interface",ImVec2(7,height));TrackGesture();
        if(ImGui::IsItemClicked()) {w->Current().selectedInterface=i+1<int(layers.size())?i:-1;w->Current().selectedLayer=i;w->focusLayers=true;}
        if(ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {l["thickness_m"]=std::max(1e-9,l.at("thickness_m").get<double>()+ImGui::GetIO().MouseDelta.x*total/width);changed|=ImGui::GetIO().MouseDelta.x!=0;}
        if(ImGui::IsItemHovered()) {ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);ImGui::SetTooltip("Drag: thickness [um]. Click: interface after %s",l.at("name").get<std::string>().c_str());}
        if(i+1<int(layers.size())) {
            const auto &right=layers[i+1].at("material");char offsets[100];
            const double deltaEc=m.at("chi_eV").get<double>()-right.at("chi_eV").get<double>();
            std::snprintf(offsets,sizeof(offsets),"dEc %.3g eV / dEv %.3g eV",deltaEc,deltaEc+m.at("Eg_eV").get<double>()-right.at("Eg_eV").get<double>());
            if(x2-origin.x>ImGui::CalcTextSize(offsets).x) draw->AddText(ImVec2(x2-ImGui::CalcTextSize(offsets).x,origin.y+140),IM_COL32(230,210,140,255),offsets);
            int count=0;for(const auto &d:draft.value("interface_defects",Json::array())) if(d.at("left_layer_index")==i) ++count;
            draw->AddLine(ImVec2(x2-3,origin.y),ImVec2(x2-3,origin.y+height),IM_COL32(235,196,90,255),2);
            const auto badge=std::to_string(count);draw->AddCircleFilled(ImVec2(x2-13,origin.y+12),9,IM_COL32(120,85,22,255));draw->AddText(ImVec2(x2-13-ImGui::CalcTextSize(badge.c_str()).x*.5f,origin.y+5),IM_COL32_WHITE,badge.c_str());
        }ImGui::PopID();
    }
    ImGui::SetCursorScreenPos(ImVec2(origin.x,origin.y+height+6));ImGui::Dummy(ImVec2(width,1));
    return changed;
}
void Panel::Results() {
    const bool bandOnly=view==5 && w->Current().result.empty() && !w->Current().bandResult.empty();
    const auto &result=bandOnly?w->Current().bandResult:w->Current().result;
    const auto &layers=w->Current().document.at("layers");
    double total=0;for(const auto &l:layers) total+=l.at("thickness_m").get<double>();
    if(view==5) {auto draft=w->Current().document;if(Structure(draft)) Send({{"operation","edit"},{"document",draft},{"gesture_id",std::to_string(gesture)}});}
    if(!result.contains("points") || result["points"].empty()) {ImGui::TextUnformatted("Calculate I-V to view results.");return;}
    const auto &points=result.at("points");int bias=bandOnly?0:w->Current().selectedBias;bias=std::clamp(bias,0,int(points.size())-1);
    BeginRow("Bias point");ImGui::SliderInt("##bias",&bias,0,int(points.size())-1);EndRow();if(!bandOnly)w->Current().selectedBias=bias;
    const auto &band=w->Current().bandResult;
    const auto &p=view==5?PointAtBias(w->Current().result,band,bias):points[bias];
    const bool preview=view==5 && !band.empty() && &p==&band.at("points")[0];
    const auto &metrics=preview?band:result;
    ImGui::Text("%.2f ms | %d mesh nodes",metrics.value("compute_time_ms",0.0),metrics.value("mesh_node_count",0));
    w->Current().biasVoltage_V=p.at("voltage_V");
    ImGui::TextWrapped("Terminal %.5g V | internal %.5g V | %s | %d iterations",p.at("terminal_voltage_V").get<double>(),p.at("internal_voltage_V").get<double>(),p.at("status").get<std::string>().c_str(),p.at("iterations").get<int>());
    if(view==10) {
        const bool previousLog=absoluteLog;
        Toggle("Log |J|",absoluteLog);
        if(absoluteLog!=previousLog) {auto& state=w->Current().plotViews["10.I-V"];state.yScale=absoluteLog?ImPlotScale_Log10:ImPlotScale_Linear;state.yFlags|=ImPlotAxisFlags_AutoFit;state.restored=false;}
        std::vector<double> v,j; int failed=0;
        for(const auto &pt:points) {
            v.push_back(pt.at("voltage_V"));const bool valid=pt.value("valid",false) && pt.at("J_A_m2").is_number();
            if(!valid) ++failed;
            const double current=valid?pt.at("J_A_m2").get<double>():NAN;
            j.push_back(absoluteLog?(current==0?NAN:std::abs(current)):current);
        }
        ImGui::TextWrapped("Curve validity: %s | %d / %d valid points; invalid points masked",result.value("validity_status",std::string("unknown")).c_str(),int(points.size())-failed,int(points.size()));
        if(ImGui::CollapsingHeader("Per-point convergence")) {
            for(const auto &pt:points) ImGui::TextWrapped("%s | %.5g V | %s | %s",pt.at("bias_id").get<std::string>().c_str(),pt.at("voltage_V").get<double>(),pt.at("status").get<std::string>().c_str(),pt.at("validity_status").get<std::string>().c_str());
        }
        if(BeginGraph("I-V",ImVec2(-1,-1))) {
            ImPlot::SetupAxes("Voltage [V]",absoluteLog?"|J| [A/m^2]":"Signed J [A/m^2]",ImPlotAxisFlags_AutoFit,ImPlotAxisFlags_AutoFit);
            if(absoluteLog) ImPlot::SetupAxisScale(ImAxis_Y1,ImPlotScale_Log10);
            BeginAxes("I-V","Voltage [V]",absoluteLog?"|J| [A/m^2]":"Signed J [A/m^2]",plot::AxisScale::Linear,absoluteLog?plot::AxisScale::Log10:plot::AxisScale::Linear);
            PlotLine("I-V",v.data(),j.data(),int(v.size()));
            plot::RenderSeries({"Selected bias",{&v[bias],&j[bias],1},plot::SeriesKind::Scatter,plot::FromImPlotStyle({ImPlotProp_Marker,ImPlotMarker_Circle,ImPlotProp_MarkerSize,6.f})});
            double selectedVoltage=v[bias];
            if(ImPlot::DragLineX(1,&selectedVoltage,ImVec4(1,.7f,.3f,1))) {
                bias=int(std::min_element(v.begin(),v.end(),[&](double a,double b){return std::abs(a-selectedVoltage)<std::abs(b-selectedVoltage);})-v.begin());
            }
            w->Current().selectedBias=bias;w->Current().biasVoltage_V=v[bias];
            EndAxes("I-V");
        }
        return;
    }
    const double current=p.at("J_A_m2").is_number()?std::abs(p.at("J_A_m2").get<double>()):0;
    if(current>0) ImGui::Text("Residual %.3e | relative dJ %.3e",p.at("residual").get<double>(),p.at("conservation_error_A_m2").get<double>()/current);
    if(p.at("status")!="Converged" || p.at("J_A_m2").is_null()) {ImGui::TextWrapped("This bias did not converge; profiles are masked. Select a converged bias.");return;}
    auto x=p.at("x_m").get<std::vector<double>>();for(auto &value:x)value*=1e6;
    if(x.empty()) return;
    const float h=std::max(120.f,(ImGui::GetContentRegionAvail().y-10)/2);
    if(BeginGraph("Bands / contacts",ImVec2(-1,h))) {
        ImPlot::SetupAxes("Position [um]","Energy [eV]");ImPlot::SetupLegend(ImPlotLocation_NorthEast,ImPlotLegendFlags_Horizontal);
        const double end=total*1e6,metal=end*.08;
        ImPlot::SetupAxisLimits(ImAxis_X1,-metal,end+metal,ImGuiCond_Always);
        BeginAxes("Bands / contacts","Position [um]","Energy [eV]");
        for(const auto *key:{"Ec_eV","Ev_eV","EFn_eV","EFp_eV"}) {const auto y=p.at(key).get<std::vector<double>>();if(y.size()==x.size())PlotLine(key,x.data(),y.data(),int(x.size()));}
        const auto limits=ImPlot::GetPlotLimits();
        auto& scene=w->Current().plotViews[std::to_string(view)+"."+drawingGraph];
        using Overlay=plot::SceneOverlay;
        for(int side=0;side<2;++side) {
            const double lo=side?end:-metal,hi=side?end+metal:0;
            PaintNativeGraphOverlay(scene,{Overlay::Kind::Rectangle,Overlay::Coordinates::Axes,0,3,
                {{lo,limits.Y.Max},{hi,limits.Y.Min}},{1,176/255.f,66/255.f,38/255.f}});
            const double phi=result.at("contact_phi_eV")[side];
            const double chi=layers[side?layers.size()-1:0].at("material").at("chi_eV");
            const auto ec=p.at("Ec_eV").get<std::vector<double>>();
            if(!ec.empty()) {
                const double ef=(side?ec.back():ec.front())+chi-phi;const double xx[]={lo,hi},yy[]={ef,ef};
                PlotLine(side?"EFm right":"EFm left",xx,yy,2);
                char label[80];std::snprintf(label,sizeof(label),"EFm / phi %.3f eV",phi);
                const auto point=ImPlot::PlotToPixels((lo+hi)/2,ef);const auto frame=ImPlot::GetCurrentPlot()->FrameRect;
                const auto extent=ImGui::CalcTextSize(label);
                const float left=std::clamp(point.x+(side?-90.f:5.f),frame.Min.x,std::max(frame.Min.x,frame.Max.x-extent.x-4));
                const float top=std::clamp(point.y-28.f,frame.Min.y,std::max(frame.Min.y,frame.Max.y-extent.y-4));
                const auto fraction=[&](float x,float y){return std::array<double,2>{(double(x)-frame.Min.x)/frame.GetWidth(),(double(y)-frame.Min.y)/frame.GetHeight()};};
                PaintNativeGraphOverlay(scene,{Overlay::Kind::Rectangle,Overlay::Coordinates::Frame,0,3,
                    {fraction(left,top),fraction(left+extent.x+4,top+extent.y+4)},{1,.8f,.4f,1}});
                PaintNativeGraphOverlay(scene,{Overlay::Kind::Text,Overlay::Coordinates::Frame,0,3,{fraction(left+2,top+2)},{0,0,0,1},1,label});
            }
        }
        double boundary=0;
        for(std::size_t i=0;i+1<layers.size();++i) {
            boundary+=layers[i].at("thickness_m").get<double>()*1e6;
            PaintNativeGraphOverlay(scene,{Overlay::Kind::Line,Overlay::Coordinates::Axes,0,3,
                {{boundary,limits.Y.Min},{boundary,limits.Y.Max}},{210/255.f,210/255.f,220/255.f,130/255.f},.75});
        }
        EndAxes("Bands / contacts");
    }
    if(BeginGraph("Carriers",ImVec2(-1,h))) {
        ImPlot::SetupAxes("Position [um]","Density [cm^-3]");ImPlot::SetupAxisScale(ImAxis_Y1,ImPlotScale_Log10);
        ApplyGraphView();
        ImPlot::SetupAxisFormat(ImAxis_Y1,[](double value,char *buffer,int size,void*) {return std::snprintf(buffer,size,"1e%.0f",std::log10(value));});
        BeginAxes("Carriers","Position [um]","Density [cm^-3]",plot::AxisScale::Linear,plot::AxisScale::Log10);
        for(const auto *key:{"n_m3","p_m3"}) {auto y=p.at(key).get<std::vector<double>>();for(auto &value:y)value*=1e-6;if(y.size()==x.size())PlotLine(key==std::string("n_m3")?"n":"p",x.data(),y.data(),int(x.size()));}
        EndAxes("Carriers");
    }
}
void Panel::AC() {
    const bool cv=view<8; const char *kind=cv?"cv":"cf";
    ImGui::BeginDisabled(w->Busy());
    ImGui::SetNextItemWidth(130); Number("T [K]",acRequest,"temperature_K");
    if(ImGui::CollapsingHeader("Sweep settings",ImGuiTreeNodeFlags_DefaultOpen)) {
        if(cv) {
            Number("Start [V]",acRequest,"start_V"); Number("Stop [V]",acRequest,"stop_V"); Number("Step [V]",acRequest,"step_V"); Number("Frequency [Hz]",acRequest,"frequency_Hz");
        } else {
            Number("Bias [V]",acRequest,"voltage_V"); Number("Start [Hz]",acRequest,"start_Hz"); Number("Stop [Hz]",acRequest,"stop_Hz"); Number("Log points",acRequest,"points");
        }
    }
    if(ImGui::Button(cv?"Run C-V":"Run C-f")) Send(acRequest);
    ImGui::SameLine(); ImGui::SetNextItemWidth(220); TextInput("CSV path",csvFile,sizeof(csvFile)); ImGui::SameLine();
    if(ImGui::Button("Export CSV")) Send({{"operation","export_ac"},{"kind",kind},{"path",csvFile}});
    ImGui::EndDisabled();
    if(w->Busy()) {
        ImGui::TextDisabled("AC controls disabled while a job is active; wait or Cancel.");
        const auto job=w->jobs->GetJob(w->active); if(job) {ImGui::ProgressBar(job->totalWork>0?job->completedWork/job->totalWork:0); ImGui::TextWrapped("%s",job->currentStage.c_str());}
        if(ImGui::Button("Cancel")) Send({{"operation","cancel"}});
    }
    const Json *snapshot=nullptr;
    if(w->Current().acResults.contains(kind)) snapshot=&w->Current().acResults.at(kind);
    else for(const auto &d:w->project.devices) if(w->project.compare_set.contains(d->id) && d->acResults.contains(kind)) {snapshot=&d->acResults.at(kind);break;}
    if(!snapshot) {ImGui::TextWrapped("Run the sweep to view AC results. Voltage: left minus right.");return;}
    const auto &data=*snapshot;const auto &points=data.at("points");
    ImGui::TextWrapped("Curve validity: %s (1%% conservation gate)",data.value("validity_status",std::string("unknown")).c_str());
    const auto &first=points.front();
    ImGui::Text("Result: %.6g K | %s = %.6g %s | %d points",first.at("temperature_K").get<double>(),cv?"f":"V",first.at(cv?"frequency_Hz":"voltage_V").get<double>(),cv?"Hz":"V",int(points.size()));
    std::vector<double> x,y,g; int failed=0;
    const char *key=view==7?"inverse_C2_F_minus2":view==9?"G_over_omega_F":"capacitance_F";
    for(const auto &pt:points) {
        const bool valid=pt.value("valid",false); if(!valid) ++failed;
        x.push_back(pt.at(cv?"voltage_V":"frequency_Hz")); y.push_back(valid && pt.at(key).is_number()?pt.at(key).get<double>():NAN);
        g.push_back(valid && pt.at("G_over_omega_F").is_number()?pt.at("G_over_omega_F").get<double>():NAN);
    }
    if(failed) ImGui::TextWrapped("%d invalid points (convergence/current conservation); raw CSV rows retain validity flags.",failed);
    if(ImGui::CollapsingHeader("Per-point convergence"))
        for(const auto &pt:points) ImGui::TextWrapped("%s | %.5g V | %.5g Hz | %s | %s",pt.at("point_id").get<std::string>().c_str(),pt.at("voltage_V").get<double>(),pt.at("frequency_Hz").get<double>(),pt.at("status").get<std::string>().c_str(),pt.at("validity_status").get<std::string>().c_str());
    const char *ylabel=view==7?"1/C^2 [F^-2]":view==9?"G/omega [F]":"C [F]";
    if(BeginGraph(names[view],ImVec2(-1,-1))) {
        ImPlot::SetupAxes(cv?"Voltage [V]":"Frequency [Hz]",ylabel,ImPlotAxisFlags_AutoFit,ImPlotAxisFlags_AutoFit);
        if(view==6 || view==8) ImPlot::SetupAxis(ImAxis_Y2,"G/omega [F]",ImPlotAxisFlags_AuxDefault | ImPlotAxisFlags_AutoFit);
        ImPlot::SetupAxisFormat(ImAxis_Y1,view==8?"%.8g":"%.3g");
        if(!cv) ImPlot::SetupAxisScale(ImAxis_X1,ImPlotScale_Log10);
        BeginAxes(names[view],cv?"Voltage [V]":"Frequency [Hz]",ylabel,cv?plot::AxisScale::Linear:plot::AxisScale::Log10);
        for(const auto &d:w->project.devices) if(w->project.compare_set.contains(d->id) && d->acResults.contains(kind)) {
            std::vector<double> xx,yy,gg;for(const auto &pt:d->acResults.at(kind).at("points")) {xx.push_back(pt.at(cv?"voltage_V":"frequency_Hz"));yy.push_back(pt.value("valid",false) && pt.at(key).is_number()?pt.at(key).get<double>():NAN);gg.push_back(pt.value("valid",false) && pt.at("G_over_omega_F").is_number()?pt.at("G_over_omega_F").get<double>():NAN);}
            const auto c=d->colour.get<std::vector<float>>();const auto label=d->name+"##"+d->id;
            ImPlot::SetAxes(ImAxis_X1,ImAxis_Y1);PlotLine(label.c_str(),xx.data(),yy.data(),int(xx.size()),{ImPlotProp_LineColor,ImVec4(c[0],c[1],c[2],c[3])});
            if(view==6 || view==8) {ImPlot::SetAxes(ImAxis_X1,ImAxis_Y2);PlotLine((d->name+" G/omega##"+d->id).c_str(),xx.data(),gg.data(),int(xx.size()),{ImPlotProp_LineColor,ImVec4(c[0],c[1],c[2],c[3])});}
        }
        EndAxes(names[view]);
    }
}
void Panel::Devices() {
    if(ImGui::Button("Clear plot settings for this device")) {
        auto& device=w->Current();device.plotViews.clear();device.exportSettings.reset();++device.plotGeneration;w->projectDirty=true;
    }
    ImGui::BeginDisabled(w->Busy());
    if(ImGui::Button("New (template)")) Send({{"operation","device_add"}});ImGui::SameLine();
    if(ImGui::Button("Duplicate")) Send({{"operation","device_duplicate"}});ImGui::SameLine();
    ImGui::BeginDisabled(w->project.devices.size()==1);
    if(ImGui::Button("Delete")) Send({{"operation","device_remove"}});ImGui::EndDisabled();
    if(ImGui::Button("Import YAML")) {try {if(const auto path=OpenFileDialog({"Device YAML","yaml,yml"})) Send({{"operation","device_add"},{"path",path->Utf8()}});}catch(const std::exception &e){w->status=e.what();}}
    ImGui::SameLine();if(ImGui::Button("Undo delete")) {w->preferProjectUndo=true;Send({{"operation","undo"}});}
    ImGui::TextWrapped("Import supports YAML. .def import is not available in this build.");
    ImGui::EndDisabled();
    if(ImGui::BeginTable("Device list",3,ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("Device",ImGuiTableColumnFlags_WidthStretch,1.8f);ImGui::TableSetupColumn("Status");ImGui::TableSetupColumn("Compare",ImGuiTableColumnFlags_WidthFixed,75);ImGui::TableHeadersRow();
        for(const auto &d:w->project.devices) {
            ImGui::PushID(d->id.c_str());ImGui::TableNextRow();ImGui::TableNextColumn();
            const auto c=d->colour.get<std::vector<float>>();ImGui::ColorButton("##colour",ImVec4(c[0],c[1],c[2],c[3]),ImGuiColorEditFlags_NoTooltip,ImVec2(12,12));ImGui::SameLine();
            if(ImGui::Selectable((d->name+(d->dirty?" *":"")+"##select").c_str(),w->project.active_device==d->id)) Send({{"operation","device_select"},{"device_id",d->id}});
            if(ImGui::BeginDragDropSource()) {ImGui::SetDragDropPayload("SCAPSLAB_DEVICE",d->id.c_str(),d->id.size()+1);ImGui::TextUnformatted(d->name.c_str());ImGui::EndDragDropSource();}
            if(ImGui::BeginDragDropTarget()) {if(const auto *payload=ImGui::AcceptDragDropPayload("SCAPSLAB_DEVICE")) Send({{"operation","device_move"},{"device_id",static_cast<const char*>(payload->Data)},{"index",int(&d-&w->project.devices[0])}});ImGui::EndDragDropTarget();}
            ImGui::TableNextColumn();ImGui::TextUnformatted(d->status.c_str());ImGui::TableNextColumn();
            bool compare=w->project.compare_set.contains(d->id);ImGui::TextUnformatted("Show");ImGui::SameLine();ImGui::BeginDisabled(w->Busy());if(ImGui::Checkbox("##compare",&compare)) Send({{"operation","device_update"},{"device_id",d->id},{"compare",compare}});ImGui::EndDisabled();
            ImGui::PopID();
        }ImGui::EndTable();
    }
    ImGui::BeginDisabled(w->Busy());
    char name[256];std::snprintf(name,sizeof(name),"%s",w->Current().name.c_str());BeginRow("Rename active");
    if(ImGui::InputText("##rename",name,sizeof(name),ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll)) Send({{"operation","device_update"},{"name",name}});EndRow();
    BeginRow("Colour");auto c=w->Current().colour.get<std::vector<float>>();if(ImGui::ColorEdit4("##value",c.data(),ImGuiColorEditFlags_NoInputs)) Send({{"operation","device_update"},{"colour",c}});EndRow();
    ImGui::TextWrapped("%s",w->Current().description.c_str());
    if(ImGui::Button("Run all checked")) Send({{"operation","run_all"}});ImGui::EndDisabled();
    if(w->Busy()) {
        if(w->batchTotal) {ImGui::ProgressBar(float(w->batchCompleted)/float(w->batchTotal));ImGui::Text("Devices: %d / %d",int(w->batchCompleted),int(w->batchTotal));}
        const auto job=w->jobs->GetJob(w->active);if(job) {ImGui::ProgressBar(job->totalWork>0?job->completedWork/job->totalWork:0);ImGui::TextWrapped("%s",job->currentStage.c_str());}
        if(ImGui::Button("Cancel")) Send({{"operation","cancel"}});
    }
}
void Panel::Compare() {
    const bool previousLog=absoluteLog;
    if(Toggle("Log |J|",absoluteLog)) {auto ui=w->project.ui;ui["iv_absolute_log"]=absoluteLog;Send({{"operation","project_edit"},{"ui",ui}});}
    if(absoluteLog!=previousLog) {auto& state=w->Current().plotViews["10.I-V compare"];state.yScale=absoluteLog?ImPlotScale_Log10:ImPlotScale_Linear;state.yFlags|=ImPlotAxisFlags_AutoFit;state.restored=false;}
    ImGui::BeginDisabled(w->Busy());if(ImGui::Button("Run all checked")) Send({{"operation","run_all"}});ImGui::EndDisabled();
    bool any=false;for(const auto &d:w->project.devices) any|=w->project.compare_set.contains(d->id) && !d->result.empty();
    if(!any) {ImGui::TextWrapped("Check devices in Devices, then Run all checked to compare their I-V curves.");return;}
    bool light=false;for(const auto &d:w->project.devices) light|=w->project.compare_set.contains(d->id) && d->result.contains("solar_metrics");
    if(light && ImGui::BeginTable("Solar metrics",5,ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) {
        for(const auto *label:{"Device","Voc [V]","Jsc [A/m^2]","FF [%]","Efficiency [%]"}) ImGui::TableSetupColumn(label);ImGui::TableHeadersRow();
        for(const auto &d:w->project.devices) if(w->project.compare_set.contains(d->id) && d->result.contains("solar_metrics")) {
            ImGui::TableNextRow();ImGui::TableNextColumn();ImGui::TextUnformatted(d->name.c_str());
            for(const auto *key:{"Voc_V","Jsc_A_m2","FF","efficiency"}) {ImGui::TableNextColumn();const auto &value=d->result.at("solar_metrics").at(key);if(value.is_number()) ImGui::Text("%.5g",value.get<double>()*(std::string(key)=="FF" || std::string(key)=="efficiency"?100:1));else ImGui::TextUnformatted("--");}
        }ImGui::EndTable();
    }
    if(BeginGraph("I-V compare",ImVec2(-1,-1))) {
        ImPlot::SetupAxes("Voltage [V]",absoluteLog?"|J| [A/m^2]":"Signed J [A/m^2]",ImPlotAxisFlags_AutoFit,ImPlotAxisFlags_AutoFit);
        ImPlot::SetupLegend(ImPlotLocation_NorthWest);
        if(absoluteLog) ImPlot::SetupAxisScale(ImAxis_Y1,ImPlotScale_Log10);
        BeginAxes("I-V compare","Voltage [V]",absoluteLog?"|J| [A/m^2]":"Signed J [A/m^2]",plot::AxisScale::Linear,absoluteLog?plot::AxisScale::Log10:plot::AxisScale::Linear);
        for(const auto &d:w->project.devices) if(w->project.compare_set.contains(d->id) && !d->result.empty()) {
            std::vector<double> x,y;for(const auto &pt:d->result.at("points")) {x.push_back(pt.at("voltage_V"));double j=pt.value("valid",false) && pt.at("J_A_m2").is_number()?pt.at("J_A_m2").get<double>():NAN;y.push_back(absoluteLog?(j==0?NAN:std::abs(j)):j);}
            const auto c=d->colour.get<std::vector<float>>();const auto label=d->name+"##"+d->id;
            PlotLine(label.c_str(),x.data(),y.data(),int(x.size()),{ImPlotProp_LineColor,ImVec4(c[0],c[1],c[2],c[3])});
            if(d->id==w->project.active_device && !x.empty()) {
                int bias=std::clamp(d->selectedBias,0,int(x.size())-1);double voltage=x[bias];
                plot::RenderSeries({"Selected bias",{&x[bias],&y[bias],1},plot::SeriesKind::Scatter,plot::FromImPlotStyle({ImPlotProp_Marker,ImPlotMarker_Circle,ImPlotProp_MarkerSize,6.f})});
                if(ImPlot::DragLineX(1,&voltage,ImVec4(c[0],c[1],c[2],c[3]))) {bias=int(std::min_element(x.begin(),x.end(),[&](double a,double b){return std::abs(a-voltage)<std::abs(b-voltage);})-x.begin());}
                d->selectedBias=bias;d->biasVoltage_V=x[bias];
            }
        }EndAxes("I-V compare");
    }
}

bool Panel::BeginGraph(const char* id,ImVec2 size) {
    drawingGraph=id;ImGui::PushID(w->project.active_device.c_str());ImGui::PushID(static_cast<int>(w->Current().plotGeneration));
    RestoreNativeGraph(id,w->Current().plotViews[std::to_string(view)+"."+id]);
    if(ImPlot::BeginPlot(id,size))return true;
    ImGui::PopID();ImGui::PopID();return false;
}
void Panel::ApplyGraphView() {
    ApplyNativeGraphState(w->Current().plotViews[std::to_string(view)+"."+drawingGraph]);
}
void Panel::EndGraph() {
    namespace pl=sst::plotlab;namespace plot=sst::ui::plot;
    const auto key=std::to_string(view)+"."+drawingGraph;
    const auto deviceId=w->project.active_device;auto* owner=w;
    GraphExportSource source;source.name=std::string(drawingGraph)+"-"+deviceId;source.settingsScope="device";
    source.settings=[owner,deviceId]{const auto& saved=owner->Device(deviceId).exportSettings;return saved?*saved:DefaultGraphExportSettings();};
    source.store=[owner,deviceId](const plot::ExportOptions& options){owner->Device(deviceId).exportSettings=options;owner->projectDirty=true;};
    source.clear=[owner,deviceId]{owner->Device(deviceId).exportSettings.reset();owner->projectDirty=true;};
    source.clearView=[owner,deviceId]{auto& device=owner->Device(deviceId);device.plotViews.clear();device.exportSettings.reset();++device.plotGeneration;owner->projectDirty=true;};
    const auto limits=ImPlot::GetPlotLimits();const plot::Bounds bounds{limits.X.Min,limits.X.Max,limits.Y.Min,limits.Y.Max};
    NativeSnapshotSource data=[owner,deviceId,name=std::string(drawingGraph),panel=view,log=absoluteLog,bounds](std::array<double,2> size){
        const auto& device=owner->Device(deviceId);
        auto out=std::make_shared<pl::GraphSnapshot>();out->widthMm=size[0];out->heightMm=size[1];out->ranges=bounds;out->spec.customAxes=true;
        out->spec.legend.outside=true;out->spec.legend.position=plot::LegendPosition::OutsideRight;
        const auto add=[&](std::string label,std::vector<double> x,std::vector<double> y,bool secondary=false,plot::SeriesKind kind=plot::SeriesKind::Line){
            if(x.size()!=y.size())throw std::invalid_argument("Graph source arrays have different lengths");
            pl::SnapshotSeries series;series.plot=out->series.size()+1;series.label=std::move(label);series.x=std::move(x);series.y=std::move(y);series.kind=kind;
            series.style.color=plot::ScientificColor(out->series.size());series.style.lineWidthPt=1;out->series.push_back(std::move(series));
            out->seriesAxes.push_back({0,secondary?4:3});
        };
        const auto number=[](const Json& value){return value.is_number()?value.get<double>():NAN;};
        if(name=="I-V" || name=="I-V compare") {
            for(const auto& d:owner->project.devices)if((name=="I-V"?d->id==deviceId:owner->project.compare_set.contains(d->id)) && d->result.contains("points")) {
                std::vector<double> x,y;for(const auto& point:d->result.at("points")){x.push_back(number(point.at("voltage_V")));auto j=point.value("valid",false)?number(point.at("J_A_m2")):NAN;y.push_back(log?std::abs(j):j);}
                add(name=="I-V"?"I-V":d->name+"##"+d->id,std::move(x),std::move(y));
            }
        } else if(name=="Bands / contacts" || name=="Carriers") {
            const auto& point=PointAtBias(device.result,device.bandResult,device.selectedBias);
            auto x=point.at("x_m").get<std::vector<double>>();for(auto& v:x)v*=1e6;
            const std::vector<std::string> fields=name=="Carriers"?std::vector<std::string>{"n_m3","p_m3"}:std::vector<std::string>{"Ec_eV","Ev_eV","EFn_eV","EFp_eV"};
            for(const auto& field:fields){auto y=point.at(field).get<std::vector<double>>();if(name=="Carriers")for(auto& v:y)v*=1e-6;add(field=="n_m3"?"n":field=="p_m3"?"p":field,x,std::move(y));}
            if(name=="Bands / contacts" && !out->series.front().y.empty()) {
                const auto& layers=device.document.at("layers");const auto& result=device.bandResult.empty()?device.result:device.bandResult;
                double end=0;for(const auto& layer:layers)end+=layer.at("thickness_m").get<double>()*1e6;
                const auto& ec=out->series.front().y;
                const double ef[]={ec.front()+layers.front().at("material").at("chi_eV").get<double>()-result.at("contact_phi_eV")[0].get<double>(),
                                   ec.back()+layers.back().at("material").at("chi_eV").get<double>()-result.at("contact_phi_eV")[1].get<double>()};
                for(int side=0;side<2;++side)add(side?"EFm right":"EFm left",{side?end:-end*.08,side?end*1.08:0},{ef[side],ef[side]});
            }
        } else if(name=="Contact work functions") {
            const auto& computed=device.bandResult.empty()?device.result:device.bandResult;double length=0;
            for(const auto& layer:device.document.at("layers"))length+=layer.at("thickness_m").get<double>()*1e6;
            add("Contacts",{0,length},computed.at("contact_phi_eV").get<std::vector<double>>());
        } else if(name=="Nt(E) and occupancy") {
            const bool sheet=panel==12;const auto& point=PointAtBias(device.result,device.bandResult,device.selectedBias);
            const auto vertical=[&](std::string label,const std::vector<double>& positions) {
                auto data=VerticalLinePoints(positions.data(),int(positions.size()),bounds.minY,bounds.maxY);
                add(std::move(label),std::move(data[0]),std::move(data[1]));
            };
            bool edgesDrawn=false;
            for(const auto& curve:point.at("defect_previews")) {
                if(curve.at("sheet").get<bool>()!=sheet)continue;
                if(sheet?curve.at("left_layer_index")!=device.selectedInterface:curve.at("layer_id")!=device.document.at("layers")[device.selectedLayer].at("scapslab_id"))continue;
                const auto id=curve.at("id").get<std::string>();
                if(curve.at("single").get<bool>()) {
                    vertical(id+" (discrete Nt)",{curve.at("level_energy_eV").get<double>()});
                    if(curve.contains("second_level_energy_eV"))vertical(id+" second transition",{curve.at("second_level_energy_eV").get<double>()});
                } else {
                    auto y=curve.at(sheet?"density_m2_eV":"density_m3_eV").get<std::vector<double>>();for(auto& v:y)v*=sheet?1e-4:1e-6;
                    add(id,curve.at("energy_eV").get<std::vector<double>>(),std::move(y));
                }
                if(!edgesDrawn){vertical(sheet?"EvL / EcL / EvR / EcR":"Ev / Ec",curve.at("band_edges_eV").get<std::vector<double>>());edgesDrawn=true;}
                if(point.at("status")=="Converged") {std::vector<double> occupation;for(const auto& v:curve.at("occupation"))occupation.push_back(number(v));add(id+(curve.at("amphoteric").get<bool>() && curve.at("correlated").get<bool>()?" P-":" f"),curve.at("occupation_energy_eV").get<std::vector<double>>(),std::move(occupation),true,plot::SeriesKind::Scatter);}
            }
        } else {
            const bool cv=panel<8;const char* field=panel==7?"inverse_C2_F_minus2":panel==9?"G_over_omega_F":"capacitance_F";
            for(const auto& d:owner->project.devices)if(owner->project.compare_set.contains(d->id) && d->acResults.contains(cv?"cv":"cf")) {
                std::vector<double> x,y,g;for(const auto& point:d->acResults.at(cv?"cv":"cf").at("points")){x.push_back(number(point.at(cv?"voltage_V":"frequency_Hz")));y.push_back(point.value("valid",false)?number(point.at(field)):NAN);g.push_back(point.value("valid",false)?number(point.at("G_over_omega_F")):NAN);}
                add(d->name+"##"+d->id,x,std::move(y));if(panel==6 || panel==8)add(d->name+" G/omega##"+d->id,std::move(x),std::move(g),true);
            }
        }
        if(out->series.empty())throw std::invalid_argument("Graph has no exportable series");
        for(const auto& series:out->series)out->legendEntries.push_back({series.plot,series.label,series.style,true,series.kind});
        return out;
    };
    NativeGraphContext(drawingGraph,w->Current().plotViews[key],std::move(source),std::move(data),[owner]{owner->projectDirty=true;});
    EndNativeGraphScene(w->Current().plotViews[key]);ImGui::PopID();ImGui::PopID();
}

}





