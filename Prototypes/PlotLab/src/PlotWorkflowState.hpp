#pragma once
#include <sst/plotlab/Analysis.hpp>
#include <sst/plotlab/GraphSnapshot.hpp>
#include <sst/plotlab/BatchAnalysis.hpp>
namespace SST::Prototypes::PlotLab {
sst::ui::plot::PlotViewState CapturePublicationView(const sst::ui::plot::PlotViewState&);
// Summary workbook ID + revision of its summary sheet as published (undo/redo restores that revision).
struct BatchStateKey {
    sst::plotlab::Id workbook=0;
    std::uint64_t sheetRevision=0;
    auto operator<=>(const BatchStateKey&) const = default;
};
struct WorkflowState {
    sst::plotlab::AnalysisRecipe recipe;
    sst::ui::plot::PlotViewState previewView,residualView;
    bool analysisOpen=false;
    std::map<sst::plotlab::Id,std::shared_ptr<const sst::plotlab::AnalysisRecipe>> acceptedRecipes;
    // Batch Processing: last dialog inputs, and the incremental state of each published summary version.
    sst::plotlab::BatchTemplate batchTemplate;
    std::vector<std::string> batchFiles;
    bool batchOpen=false;
    std::map<BatchStateKey,std::shared_ptr<const sst::plotlab::BatchSummary>> batches;
};
WorkflowState LoadWorkflowState(const std::filesystem::path& project);
void SaveWorkflowState(const std::filesystem::path& project,const WorkflowState&);
}
