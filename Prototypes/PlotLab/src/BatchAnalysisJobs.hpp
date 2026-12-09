#pragma once
// Batch Processing app layer (plbatch1): Core command -> job runs sst::plotlab::runBatch over a file list;
// on success the summary workbook and its incremental state are published as ONE undoable edit.
#include "PlotLabDocument.hpp"
#include <sst/plotlab/BatchAnalysis.hpp>

namespace SST::Prototypes::PlotLab {
class BatchAnalysisJob final : public IJob {
public:
    std::vector<std::filesystem::path> files;
    pl::BatchTemplate batchTemplate;
    std::shared_ptr<const pl::BatchSummary> previous;
    std::stop_token parentStop;
    std::shared_ptr<const pl::BatchSummary> result;
    std::string GetName() const override {return "PlotLab batch processing";}
    std::string GetType() const override {return "plotlab.batch";}
    void Execute(JobContext&) override;
};
enum class BatchStage {Idle,Running,Published,Failed,Cancelled,Stale};
inline constexpr const char* batchStageNames[]={"idle","running","published","failed","cancelled","stale"};
struct BatchAnalysisStatus {
    BatchStage stage=BatchStage::Idle;
    std::string message;
    JobId job=0;
    float progress=0;
    pl::Id workbook=0;                                  // published summary workbook
    std::size_t analysed=0,reused=0,failed=0;           // rows of the published summary
    std::shared_ptr<const pl::BatchSummary> summary;
};
// Latest published summary workbook for this template name that still exists in the project (0: none).
pl::Id BatchSummaryWorkbook(const Document&,const std::string& name);
// One undoable edit: new summary workbook (+ erase `replace` and its contents) and its incremental state.
pl::Id PublishBatchSummary(Document&,std::shared_ptr<const pl::BatchSummary>,pl::Id replace);
// Owner-thread controller. GUI and Python call Submit -> Core command -> Core job -> Poll publishes.
class BatchAnalysisController {
public:
    BatchAnalysisController(Document&,Ref<JobSystem>);
    ~BatchAnalysisController();
    BatchAnalysisController(const BatchAnalysisController&)=delete;
    BatchAnalysisController& operator=(const BatchAnalysisController&)=delete;
    JobId Submit(pl::BatchTemplate,std::vector<std::filesystem::path> files);
    const BatchAnalysisStatus& Poll();
    const BatchAnalysisStatus& Wait();
    void Cancel();
    const BatchAnalysisStatus& Status() const {return status;}
private:
    Document& document;
    Ref<JobSystem> jobs;
    Ref<BatchAnalysisJob> work;
    std::weak_ptr<pl::Project> base;
    pl::Id replace=0;
    BatchAnalysisStatus status;
};
}
