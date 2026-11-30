#pragma once
#include "Core/PlotExport/PlotExportControls.hpp"
#include "Presentation/Panels/EditorWindow.hpp"
#include <implot.h>
namespace SST {
class PlotTools final : public EditorWindow {
public:
    explicit PlotTools(bool palettes) : EditorWindow(palettes?"plot.palettes":"plot.export",palettes?"Palettes":"Export",false,
        {.kind=PanelKind::Tool,.home=DockZone::Bottom}), m_Palettes(palettes) {}
    void RenderContent() override {
        const auto doc=PlotDocument::Active.lock();
        if (!doc) { ImGui::TextDisabled("Focus a plot to edit it."); return; }
        if (!m_Palettes) { PlotExportControls(*doc); return; }
        for (int palette=0;palette<ImPlot::GetColormapCount();++palette) {
            if (!ImPlot::ColormapButton(ImPlot::GetColormapName(palette),{0,0},palette)) continue;
            std::vector<sst::plotlab::Object> changes;
            const auto ids=doc->project.children(doc->layer);
            for (std::size_t i=0;i<ids.size();++i) {
                auto object=doc->project.object(ids[i]);
                auto& style=std::get<sst::plotlab::Plot>(object.data).style;
                const auto color=ImPlot::SampleColormap(ids.size()>1?float(i)/float(ids.size()-1):0.f,palette);
                style.color=style.markerFill=style.markerOutline={color.x,color.y,color.z,color.w};
                changes.push_back(std::move(object));
            }
            if (changes.empty()) continue;
            UndoScope undo(*doc->editUndo,"Apply palette");
            sst::ui::plot::PlotEdit edit;
            // Apply individual style edits through the shared command path.
            for (const auto& object:changes) {
                edit.kind=sst::ui::plot::PlotEditKind::Style; edit.series={std::to_string(object.id)};
                edit.style=std::get<sst::plotlab::Plot>(object.data).style;
                doc->editor.pending.push_back(edit);
            }
            doc->ApplyEdits();
            const auto result=undo.Commit();
            if (!result) doc->editor.error=result.Error().userMessage;
        }
    }
private: bool m_Palettes;
};
}
