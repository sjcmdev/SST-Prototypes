#pragma once
// "Batch Processing" dialog (Origin: Analysis > Batch Processing): template inputs, files, Run/Cancel, progress, summary.
#include "BatchAnalysisJobs.hpp"

namespace SST::Prototypes::PlotLab {
class PlotWorkflow;
class BatchAnalysisPanel {
public:
    explicit BatchAnalysisPanel(Document& document):document(document) {}
    void Open() {document.workflowState.batchOpen=true;Changed();}
    void Draw(PlotWorkflow&);
private:
    Document& document;
    std::string metadataText,message;
    void Changed() {document.workflowDirty=true;}
    void AddFolder(const std::filesystem::path&);
};
}
