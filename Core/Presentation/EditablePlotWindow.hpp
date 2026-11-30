#pragma once
#include "PlotClipboard.hpp"
#include "Core/Presentation/Panels/EditorWindow.hpp"
#include <implot.h>
namespace SST {
class EditablePlotWindow final:public EditorWindow {
    std::shared_ptr<const PlotClipboard::Snapshot> snapshot;
    std::vector<bool> visible;
    std::vector<std::array<float,4>> colours;
    std::vector<char> xLabel,yLabel;
public:
    std::function<void()> onActivated;
    std::array<std::array<double,2>,6> viewport{};
    std::shared_ptr<const PlotClipboard::Snapshot> Capture() const {
        auto out=std::make_shared<PlotClipboard::Snapshot>(*snapshot);out->spec.x.label=xLabel.data();out->spec.y.label=yLabel.data();
        out->axes[0].label=xLabel.data();out->axes[3].label=yLabel.data();
        for(int i=0;i<6;++i)if(viewport[i][1]>viewport[i][0]){out->axes[i].min=viewport[i][0];out->axes[i].max=viewport[i][1];}
        if(viewport[0][1]>viewport[0][0] && viewport[3][1]>viewport[3][0])out->ranges={viewport[0][0],viewport[0][1],viewport[3][0],viewport[3][1]};
        for(std::size_t i=0;i<colours.size();++i)out->series[i].style.color=colours[i];return out;
    }
    explicit EditablePlotWindow(std::shared_ptr<const PlotClipboard::Snapshot> s):EditorWindow("plot.imported","Editable plot",true,WindowCapabilities{.kind=PanelKind::Document}),snapshot(std::move(s)),visible(snapshot->series.size(),true) {
        for(const auto& line:snapshot->series)colours.push_back(line.style.color);
        xLabel.resize(std::max(std::size_t(256),snapshot->spec.x.label.size()+256));yLabel.resize(std::max(std::size_t(256),snapshot->spec.y.label.size()+256));
        std::snprintf(xLabel.data(),xLabel.size(),"%s",snapshot->spec.x.label.c_str());std::snprintf(yLabel.data(),yLabel.size(),"%s",snapshot->spec.y.label.c_str());
    }
protected:
    void RenderContent() override {
        if(onActivated && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))onActivated();
        ImGui::TextWrapped("Save PNG/SVG from Copy Graph as Image to keep this editable snapshot.");
        if(ImGui::BeginTable("labels",2)){ImGui::TableNextColumn();ImGui::TextUnformatted("X label");ImGui::TableNextColumn();ImGui::SetNextItemWidth(-1);ImGui::InputText("##x",xLabel.data(),xLabel.size());ImGui::TableNextColumn();ImGui::TextUnformatted("Y label");ImGui::TableNextColumn();ImGui::SetNextItemWidth(-1);ImGui::InputText("##y",yLabel.data(),yLabel.size());ImGui::EndTable();}
        if(ImPlot::BeginPlot("##editable",{ -1,ImGui::GetContentRegionAvail().y-70},snapshot->spec.legend.visible?0:ImPlotFlags_NoLegend)) {
            ImPlot::SetupAxes(xLabel.data(),yLabel.data());
            for(int i=0;i<6;++i)if(snapshot->axes[i].enabled){const auto& a=snapshot->axes[i];ImPlot::SetupAxis(i,i==0?xLabel.data():i==3?yLabel.data():a.label.c_str(),(a.opposite?ImPlotAxisFlags_Opposite:0)|(a.inverted?ImPlotAxisFlags_Invert:0));ImPlot::SetupAxisLimits(i,a.min,a.max,ImPlotCond_Once);if(a.log)ImPlot::SetupAxisScale(i,ImPlotScale_Log10);}
            if(snapshot->spec.x.scale==sst::ui::plot::AxisScale::Log10)ImPlot::SetupAxisScale(ImAxis_X1,ImPlotScale_Log10);
            if(snapshot->spec.y.scale==sst::ui::plot::AxisScale::Log10)ImPlot::SetupAxisScale(ImAxis_Y1,ImPlotScale_Log10);
            ImPlot::SetupAxesLimits(snapshot->ranges.minX,snapshot->ranges.maxX,snapshot->ranges.minY,snapshot->ranges.maxY,ImPlotCond_Once);
            for(std::size_t i=0;i<snapshot->series.size();++i)if(visible[i]){const auto& a=snapshot->series[i];const auto& c=colours[i];ImPlotSpec spec;spec.LineColor={c[0],c[1],c[2],c[3]};spec.LineWeight=a.style.lineWidthPt;
                if(!a.style.legend)spec.Flags|=ImPlotItemFlags_NoLegend;
                const auto axes=i<snapshot->seriesAxes.size()?snapshot->seriesAxes[i]:std::array<int,2>{0,3};ImPlot::SetAxes(axes[0],axes[1]);
                const auto label=a.label+"##imported-series-"+std::to_string(i);
                if(a.kind==sst::ui::plot::SeriesKind::Scatter)ImPlot::PlotScatter(label.c_str(),a.x.data(),a.y.data(),int(a.x.size()),spec);else ImPlot::PlotLine(label.c_str(),a.x.data(),a.y.data(),int(a.x.size()),spec);}
            for(std::size_t i=0;i<snapshot->bars.size();++i){const auto& a=snapshot->bars[i];ImPlot::SetAxes(a.xAxis,a.yAxis);ImPlotSpec spec;spec.FillColor={a.colour[0],a.colour[1],a.colour[2],a.colour[3]};ImPlot::PlotBars((a.label+"##bar"+std::to_string(i)).c_str(),&a.x,&a.y,1,a.width,spec);}
            for(int i=0;i<3;++i){if(snapshot->axes[i].enabled || i==0){const auto limits=ImPlot::GetPlotLimits(i,3);viewport[i]={limits.X.Min,limits.X.Max};}if(snapshot->axes[i+3].enabled || i==0){const auto limits=ImPlot::GetPlotLimits(0,i+3);viewport[i+3]={limits.Y.Min,limits.Y.Max};}}
            ImPlot::EndPlot();
        }
        if(ImGui::BeginTable("series",2)) {for(std::size_t i=0;i<snapshot->series.size();++i){ImGui::PushID(int(i));ImGui::TableNextColumn();ImGui::TextUnformatted(snapshot->series[i].label.c_str());ImGui::TableNextColumn();ImGui::ColorEdit4("##colour",colours[i].data(),ImGuiColorEditFlags_NoInputs);ImGui::PopID();}ImGui::EndTable();}
    }
};
}
