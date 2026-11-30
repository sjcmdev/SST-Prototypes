#include "Core/dspch.hpp"
#include "Core/PlotExport/PlotExportControls.hpp"
#include "Core/PlotExport/PlotExportJobs.hpp"
#include "Core/ScientificRuntime/PlotExport/PlotExport.hpp"
#include "Core/Platform/NativeFileDialog.hpp"
#include <sst/ui/Widgets/LabelledControls.hpp>
namespace SST { namespace pl=sst::plotlab;
    void PlotExportControls(PlotDocument &doc)
    {
        ImGui::PushID(&doc);
        if (ImGui::Button("Undo plot")) (void)doc.editUndo->Undo();
        ImGui::SameLine(); if (ImGui::Button("Redo plot")) (void)doc.editUndo->Redo();
        ImGui::SameLine(); if (ImGui::Button("Save figure...")) {
            try { if (auto file=SaveFileDialog({"JFM figure", "plotlab"}, "figure.plotlab", PlotExportDirectory())) doc.Save(file->Native()); }
            catch (const std::exception& e) { doc.exportStatus=e.what(); }
        }
        ImGui::SameLine(); if (ImGui::Button("Open figure...")) {
            try { if (auto file=OpenFileDialog({"JFM figure", "plotlab"})) doc.Load(file->Native()); }
            catch (const std::exception& e) { doc.exportStatus=e.what(); }
        }
        if (ImGui::Button("Export SVG/PDF/PNG...")) ImGui::OpenPopup("Publication export");
        // Stretch columns need a resolved width inside an auto-sized popup.
        ImGui::SetNextWindowSize({30 * ImGui::GetFontSize(), 0});
        if (ImGui::BeginPopup("Publication export")) {
            auto o = doc.project.object(doc.graph);
            auto &g = std::get<pl::Graph>(o.data);
            bool changed = sst::ui::widgets::Double("Width (mm)", &g.widthMm);
            changed |= sst::ui::widgets::Double("Height (mm)", &g.heightMm);
            changed |= sst::ui::widgets::Double("Font (pt)", &g.fontSizePt);
            if (sst::ui::widgets::BeginCombo("Family", g.fontFamily.c_str())) {
                for (const char *family : {"DejaVu Sans", "DejaVu Serif", "DejaVu Sans Mono"})
                    if (ImGui::Selectable(family, g.fontFamily == family)) { g.fontFamily = family; g.fontFile.clear(); changed = true; }
                sst::ui::widgets::EndCombo();
            }
            if (ImGui::Button("Load font (.ttf/.otf)...")) {
                try {
                    if (auto file = OpenFileDialog({"Font", "ttf,otf"})) {
                        auto resolved = ResolvePlotFont("", file->Utf8());
                        g.fontFile = resolved.first; g.fontFamily = resolved.second; changed = true;
                    }
                } catch (const std::exception &e) { ImGui::TextWrapped("%s", e.what()); }
            }
            static int dpi = 300, format = 0;
            auto &status = doc.exportStatus;
            sst::ui::widgets::Int("Resolution (dpi)", &dpi);
            sst::ui::widgets::Combo("Format", &format, "SVG\0PDF\0PNG\0");
            try {
                if (changed) doc.project.change("Publication settings", {o}).apply(doc.project);
                if (ImGui::Button("Export")) {
                    const char *formats[] = {"svg", "pdf", "png"};
                    auto destination = SaveFileDialog({"Publication figure", formats[format]}, (std::string("figure.")+formats[format]).c_str(), PlotExportDirectory());
                    if (destination) {
                        auto result = ExportPlot(doc.Snapshot(), destination->Utf8(), formats[format], dpi);
                        if (result) { doc.exportJob = *result; status = "Export queued"; }
                        else status = result.Error().userMessage;
                    }
                }
            } catch (const std::exception &e) { status = e.what(); }
            if (doc.exportJob) {
                const auto result = PlotExportStatus(doc.exportJob);
                static constexpr const char *names[] = {"queued", "running", "completed", "failed", "cancelled"};
                status = !result ? result.Error().userMessage :
                    (result->status == JobStatus::Failed || result->status == JobStatus::Cancelled) ? result->errorMessage :
                    std::string("Export ") + names[static_cast<int>(result->status)];
            }
            ImGui::TextWrapped("%s", status.c_str());
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
}
