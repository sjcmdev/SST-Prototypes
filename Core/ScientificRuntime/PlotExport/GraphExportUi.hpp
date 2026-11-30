#pragma once
#include "PlotExport.hpp"
#include <sst/ui/Plot/Editor.hpp>
#include "Core/Commands/CommandRegistry.hpp"
#include "Core/JobSystem/JobSystem.hpp"

namespace SST {
using GraphSnapshotSource = std::function<std::shared_ptr<const sst::plotlab::GraphSnapshot>(std::array<double,2>)>;
struct GraphExportSource {
    std::string name;
    std::string settingsScope="project";
    GraphSnapshotSource snapshot;
    std::function<sst::ui::plot::ExportOptions()> settings;
    std::function<void(const sst::ui::plot::ExportOptions&)> store;
    std::function<std::vector<GraphExportSource>()> all;
    std::function<void()> clear;
    std::function<void()> clearView;
    std::function<void(const std::filesystem::path&)> validateDestination;
};
sst::ui::plot::ExportOptions GraphExportSettings(const sst::plotlab::Project&);
void StoreGraphExportSettings(sst::plotlab::Project&,const sst::ui::plot::ExportOptions&);
void ClearGraphExportSettings(sst::plotlab::Project&);
void ClearPlotViewSettings(sst::plotlab::Project&);
void ClearPlotViewSettings(GraphExportSource, bool global);
GraphExportSource EngineGraphExportSource(WeakRef<sst::plotlab::Project>,sst::plotlab::Id,
    GraphSnapshotSource current={},std::function<void()> changed={},bool allGraphs=false);
void BindGraphExport(sst::ui::plot::PlotEditorState&,GraphExportSource);
void OpenGraphExport(GraphExportSource,bool clipboard=false,bool allGraphs=false);
// Called once per app frame by Core; File and plot menus share these actions.
void RenderGraphExportMenu(Ref<CommandRegistry>,Ref<JobSystem>);
void RenderGraphExportDialog(Ref<CommandRegistry>,Ref<JobSystem>);
void ResetGraphExportUi();
JobId SubmitGraphExports(CommandRegistry&,Ref<JobSystem>,std::vector<PlotExportRequest>,bool clipboard=false);
}
