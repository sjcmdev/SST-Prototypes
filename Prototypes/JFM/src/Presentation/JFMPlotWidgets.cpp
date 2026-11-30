#include "Core/PlotExport/PlotExportControls.hpp"
#include "Presentation/JFMPlotWidgets.hpp"
#include "Core/Presentation/PlotSnapshotUi.hpp"
#include "Core/PlotExport/PlotEditing.hpp"
#include "IO/JFMPlotExport.hpp"
#include "Core/ScientificRuntime/PlotExport/PlotExport.hpp"
#include "Core/Platform/NativeFileDialog.hpp"
#include <imgui.h>
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <implot.h>
#include <implot_internal.h>
#include <sst/ui/Plot/ImPlotRenderer.hpp>
#include <map>

namespace SST::Prototypes::JFM
{
    namespace pl = sst::plotlab;
    namespace plot = sst::ui::plot;
    bool BeginJFMPlotFrame(JFMPlotDocument &doc, ImVec2 available)
    {
        try {
            if (available.x<=0 || available.y<=0) available=ImGui::GetContentRegionAvail();
            doc.preview=plot::InteractivePreview(available);
            ImGui::PushFont(nullptr, 0);
            doc.BeginFrame();return true;
        } catch (const std::exception &e) { ImGui::TextWrapped("Graph font unavailable: %s", e.what()); return false; }
    }
    void AddJFMPlotSeries(JFMPlotDocument &doc, const plot::SeriesEntryView &input, bool positiveCurrentOnly)
    {
        auto source=input;source.group=doc.currentGroup;
        const auto id = doc.SetSeries(source, positiveCurrentOnly);
        (void)id; // Draw once in persisted z-order after all domain series have been refreshed.
    }
    void SetupJFMPlotAxes(JFMPlotDocument &doc, bool seriesReady)
    {
        const auto& spec = std::get<pl::Layer>(doc.project.object(doc.layer).data).spec;
        if(spec.autoFit==plot::AutoFit::Always || spec.x.rescale==plot::RescaleMode::Auto || spec.y.rescale==plot::RescaleMode::Auto) {
            auto fit=spec;fit.autoFit=plot::AutoFit::Always;fit.bounds.reset();
            std::vector<plot::SeriesEntryView> entries;
            if (seriesReady) for (const auto& [id,name] : doc.rendered) entries.push_back(doc.project.series(id));
            else for (auto id : doc.project.children(doc.layer)) entries.push_back(doc.project.series(id));
            plot::PlotViewState fitView; fitView.visibility = doc.view.visibility;
            if (!seriesReady) fitView.excluded = doc.view.excluded;
            if(const auto bounds=plot::ResolveBounds(fit,entries.data(),entries.size(),fitView)) {
                if(spec.autoFit==plot::AutoFit::Always || spec.x.rescale==plot::RescaleMode::Auto) ImPlot::SetupAxisLimits(ImAxis_X1,bounds->minX,bounds->maxX,ImPlotCond_Always);
                if(spec.autoFit==plot::AutoFit::Always || spec.y.rescale==plot::RescaleMode::Auto) ImPlot::SetupAxisLimits(ImAxis_Y1,bounds->minY,bounds->maxY,ImPlotCond_Always);
            }
        }
        plot::SetupPlotEditorAxes(spec, doc.view, doc.preview.metrics, &doc.editor);
    }
    void CaptureJFMPlotView(JFMPlotDocument& doc,const char* plotId) {
        const auto* currentPlot=ImPlot::GetCurrentPlot();
        if(ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))PlotDocument::Active=doc.weak_from_this();
        const auto limits=ImPlot::GetPlotLimits();
        doc.view.viewport=plot::Bounds{limits.X.Min,limits.X.Max,limits.Y.Min,limits.Y.Max};
        doc.transferName=std::string(ImGui::GetCurrentWindow()->Name)+" / "+plotId;
        PlotDocument::Open[doc.transferName]=doc.weak_from_this();
        const auto rect=currentPlot->FrameRect, area=currentPlot->PlotRect;
        doc.screen.widthMm=rect.GetWidth()*25.4/96.; doc.screen.heightMm=rect.GetHeight()*25.4/96.;
        doc.screen.plotRect={(area.Min.x-rect.Min.x)/rect.GetWidth(),(area.Min.y-rect.Min.y)/rect.GetHeight(),(area.Max.x-rect.Min.x)/rect.GetWidth(),(area.Max.y-rect.Min.y)/rect.GetHeight()};
        CapturePlotTicks(currentPlot->Axes[ImAxis_X1],doc.view.xTicks);
        CapturePlotTicks(currentPlot->Axes[ImAxis_Y1],doc.view.yTicks);
    }
    void EndJFMPlot(JFMPlotDocument &doc, plot::PlotSpec requested, const char* plotId)
    {
        const auto id = std::string(plotId);
        const auto spec = std::get<pl::Layer>(doc.project.object(doc.layer).data).spec;
        std::vector<plot::SeriesEntryView> entries;
        for (auto key : doc.project.children(doc.layer)) {
            if (std::none_of(doc.rendered.begin(),doc.rendered.end(),[&](const auto& e) {return e.first==key;})) continue;
            auto entry = doc.project.series(key);
            entry.id = doc.project.object(key).name + "###" + std::to_string(key);
            entries.push_back(entry);
        }
        plot::PaintPlotEditorAxes(spec, doc.view, true, doc.preview.metrics);
        for (auto entry : entries) {
            if (std::find(doc.editor.selected.begin(),doc.editor.selected.end(),plot::SeriesKey(entry.id))!=doc.editor.selected.end())
                entry.style.lineWidthPt=(entry.style.lineWidthPt<0 ? 1 : entry.style.lineWidthPt)+1.5f;
            plot::RenderSeries(entry, doc.preview.metrics, &spec);
        }
        plot::PaintPlotEditorAxes(spec, doc.view, false, doc.preview.metrics);
        const auto* currentPlot = ImPlot::GetCurrentPlot();
        doc.autoFitInterrupted |= currentPlot->Held || currentPlot->Selecting
            || (currentPlot->Hovered && ImGui::GetIO().MouseWheel != 0);
        CaptureJFMPlotView(doc,plotId);
        ImPlot::EndPlot();
        doc.EndFrame(std::move(requested));
        plot::RenderPlotEditor(id.c_str(), spec, entries.data(), entries.size(), doc.view, doc.editor, doc.preview.metrics);
        doc.ApplyEdits();
    }
    void JFMPlotExportControls(JFMPlotDocument &doc) { PlotExportControls(doc); }
}
