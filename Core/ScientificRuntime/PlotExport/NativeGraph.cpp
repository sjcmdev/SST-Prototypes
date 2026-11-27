#include "Core/dspch.hpp"
#include "NativeGraph.hpp"
#include <implot.h>
#include <implot_internal.h>

namespace SST {
void AppendNativeSeries(sst::plotlab::GraphSnapshot& snapshot,const sst::ui::plot::SeriesEntryView& input,bool absoluteY) {
    if(!input.visible) return;
    sst::plotlab::SnapshotSeries series;series.plot=snapshot.series.size()+1;series.label=input.id;
    series.kind=input.kind;series.style=input.style;
    for(std::size_t i=0;i<input.data.count;++i) {
        const double y=absoluteY?std::abs(input.data.y[i]):input.data.y[i];
        if(!std::isfinite(input.data.x[i]) || !std::isfinite(y) || (absoluteY && y<=0))continue;
        series.x.push_back(input.data.x[i]);series.y.push_back(y);
        if(input.data.yError)series.yError.push_back(input.data.yError[i]);
    }
    if(input.style.legend)snapshot.legendEntries.push_back({series.plot,series.label,series.style,true,series.kind});
    snapshot.series.push_back(std::move(series));
}
void RestoreNativeGraph(const char* id,NativeGraphState& state) {
    if(!state.saved || state.restored)return;
    ImPlot::SetNextAxesLimits(state.ranges.minX,state.ranges.maxX,state.ranges.minY,state.ranges.maxY,ImPlotCond_Always);
}
void ApplyNativeGraphState(NativeGraphState& state) {
    if(!state.saved)return;
    if(auto* plot=ImPlot::GetCurrentPlot()) {
        // ImPlot resets scale setup every frame, including after the initial restore.
        if(plot->Axes[ImAxis_X1].Enabled)ImPlot::SetupAxisScale(ImAxis_X1,state.xScale);
        if(plot->Axes[ImAxis_Y1].Enabled)ImPlot::SetupAxisScale(ImAxis_Y1,state.yScale);
        if(state.restored)return;
        plot->Flags=state.flags;
        plot->Axes[ImAxis_X1].Flags=state.xFlags;plot->Axes[ImAxis_Y1].Flags=state.yFlags;
        plot->Items.Legend.Flags=state.legendFlags;plot->Items.Legend.Location=state.legendLocation;
        for(int i=0;i<plot->Items.GetLegendCount();++i) {
            auto* item=plot->Items.GetLegendItem(i);const auto label=std::string(plot->Items.GetLegendLabel(i));
            if(state.visibility.contains(label))item->Show=state.visibility.at(label);
        }
        state.restored=true;state.applyVisibility=true;
    }
}
void NativeGraphContext(const char* id,NativeGraphState& state,GraphExportSource source,NativeSnapshotSource data,std::function<void()> changed) {
    auto* current=ImPlot::GetCurrentPlot();
    if(!current)return;
    if(state.applyVisibility) {
        current->Items.Legend.Flags=state.legendFlags;current->Items.Legend.Location=state.legendLocation;
        for(int i=0;i<current->Items.GetLegendCount();++i) {
            auto* item=current->Items.GetLegendItem(i);const auto label=std::string(current->Items.GetLegendLabel(i));
            if(state.visibility.contains(label))item->Show=state.visibility.at(label);
        }
        state.applyVisibility=false;
    }
    const auto limits=ImPlot::GetPlotLimits();NativeGraphState next;
    next.ranges={limits.X.Min,limits.X.Max,limits.Y.Min,limits.Y.Max};
    next.flags=current->Flags & ~ImPlotFlags_NoMenus;next.xFlags=current->Axes[ImAxis_X1].Flags;next.yFlags=current->Axes[ImAxis_Y1].Flags;
    next.xScale=current->Axes[ImAxis_X1].Scale;next.yScale=current->Axes[ImAxis_Y1].Scale;
    next.legendFlags=current->Items.Legend.Flags;next.legendLocation=current->Items.Legend.Location;
    for(int i=0;i<current->Items.GetLegendCount();++i) {
        const auto* item=current->Items.GetLegendItem(i);next.visibility[current->Items.GetLegendLabel(i)]=item->Show;
    }
    next.saved=true;next.restored=true;
    const bool edited=state.saved && (std::tie(state.ranges,state.flags,state.xFlags,state.yFlags,state.xScale,state.yScale,state.legendFlags,state.legendLocation,state.visibility)!=
        std::tie(next.ranges,next.flags,next.xFlags,next.yFlags,next.xScale,next.yScale,next.legendFlags,next.legendLocation,next.visibility));
    state=std::move(next);if(edited && changed)changed();
    const auto captured=state;
    std::map<std::string,sst::ui::plot::Color> colors;
    for(int i=0;i<current->Items.GetLegendCount();++i) {
        const auto color=ImGui::ColorConvertU32ToFloat4(current->Items.GetLegendItem(i)->Color);
        colors[current->Items.GetLegendLabel(i)]={color.x,color.y,color.z,color.w};
    }
    const auto xLabel=std::string(current->Axes[ImAxis_X1].HasLabel()?current->GetAxisLabel(current->Axes[ImAxis_X1]):"");
    const auto yLabel=std::string(current->Axes[ImAxis_Y1].HasLabel()?current->GetAxisLabel(current->Axes[ImAxis_Y1]):"");
    source.snapshot=[data,captured,xLabel,yLabel,colors](std::array<double,2> size){
        if((captured.xScale!=ImPlotScale_Linear && captured.xScale!=ImPlotScale_Log10) ||
           (captured.yScale!=ImPlotScale_Linear && captured.yScale!=ImPlotScale_Log10))
            throw std::invalid_argument("Native publication export supports Linear and Log10 axes; choose one of these scales before exporting");
        auto snapshot=data(size);snapshot->ranges=captured.ranges;snapshot->spec.customAxes=true;
        snapshot->spec.x.label=xLabel;snapshot->spec.y.label=yLabel;
        snapshot->spec.x.scale=captured.xScale==ImPlotScale_Log10?sst::ui::plot::AxisScale::Log10:sst::ui::plot::AxisScale::Linear;
        snapshot->spec.y.scale=captured.yScale==ImPlotScale_Log10?sst::ui::plot::AxisScale::Log10:sst::ui::plot::AxisScale::Linear;
        snapshot->spec.x.grid=!(captured.xFlags & ImPlotAxisFlags_NoGridLines);snapshot->spec.y.grid=!(captured.yFlags & ImPlotAxisFlags_NoGridLines);
        snapshot->spec.x.reverse=captured.xFlags & ImPlotAxisFlags_Invert;snapshot->spec.y.reverse=captured.yFlags & ImPlotAxisFlags_Invert;
        snapshot->spec.legend.visible=!(captured.flags & ImPlotFlags_NoLegend);
        snapshot->spec.legend.outside=captured.legendFlags & ImPlotLegendFlags_Outside;
        snapshot->spec.legend.position=snapshot->spec.legend.outside?sst::ui::plot::LegendPosition::OutsideRight:
            (captured.legendLocation & ImPlotLocation_West)?sst::ui::plot::LegendPosition::TopLeft:sst::ui::plot::LegendPosition::TopRight;
        snapshot->spec.legend.columns=captured.legendFlags & ImPlotLegendFlags_Horizontal?std::max(1u,static_cast<unsigned>(snapshot->legendEntries.size())):1;
        for(auto& entry:snapshot->legendEntries) {
            if(captured.visibility.contains(entry.label))entry.visible=captured.visibility.at(entry.label);
            if(colors.contains(entry.label))entry.style.color=colors.at(entry.label);
            if(const auto suffix=entry.label.find("##");suffix!=std::string::npos)entry.label.resize(suffix);
        }
        std::erase_if(snapshot->series,[&](const auto& s){return captured.visibility.contains(s.label) && !captured.visibility.at(s.label);});
        for(auto& series:snapshot->series) {
            if(colors.contains(series.label))series.style.color=colors.at(series.label);
            if(const auto suffix=series.label.find("##");suffix!=std::string::npos)series.label.resize(suffix);
        }
        return snapshot;
    };
    sst::ui::plot::PlotEditorState editor;BindGraphExport(editor,source);
    if(ImPlot::IsPlotHovered() && editor.activateGraph)editor.activateGraph();
    current->Flags|=ImPlotFlags_NoMenus;
    ImGui::PushID(id);
    if(ImPlot::IsPlotHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Right) && !ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Right))ImGui::OpenPopup("Graph actions");
    if(ImGui::BeginPopup("Graph actions")) {
        if(ImGui::MenuItem("Export Graph..."))editor.exportGraph();
        if(ImGui::MenuItem("Copy graph to clipboard"))editor.copyGraph();
        ImGui::Separator();ImPlot::ShowPlotContextMenu(*current);ImGui::EndPopup();
        if(state.xScale!=current->Axes[ImAxis_X1].Scale || state.yScale!=current->Axes[ImAxis_Y1].Scale) {
            state.xScale=current->Axes[ImAxis_X1].Scale;state.yScale=current->Axes[ImAxis_Y1].Scale;
            if(changed)changed();
        }
    }
    ImGui::PopID();
}
}
