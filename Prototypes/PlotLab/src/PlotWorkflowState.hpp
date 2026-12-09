#pragma once
#include <sst/plotlab/Analysis.hpp>
#include <sst/plotlab/GraphSnapshot.hpp>
#include <sst/plotlab/BatchAnalysis.hpp>
namespace SST::Prototypes::PlotLab {
sst::ui::plot::PlotViewState CapturePublicationView(const sst::ui::plot::PlotViewState&);
struct WorkflowState {
    sst::plotlab::AnalysisRecipe recipe;
    sst::ui::plot::PlotViewState previewView,residualView;
    bool analysisOpen=false;
    std::map<sst::plotlab::Id,std::shared_ptr<const sst::plotlab::AnalysisRecipe>> acceptedRecipes;
    // Batch Processing: last dialog inputs, and the incremental state of each published summary workbook.
    // Keyed by workbook ID (never reused), so undo/redo of a publication selects the matching state.
    sst::plotlab::BatchTemplate batchTemplate;
    std::vector<std::string> batchFiles;
    bool batchOpen=false;
    std::map<sst::plotlab::Id,std::shared_ptr<const sst::plotlab::BatchSummary>> batches;
};
WorkflowState LoadWorkflowState(const std::filesystem::path& project);
void SaveWorkflowState(const std::filesystem::path& project,const WorkflowState&);
}
