#pragma once
// Analysis Template app layer (plreimp4): applying a template file and recalculating a fit run as Core jobs on a
// project snapshot (M04, never on the UI thread); the owner thread publishes their operations as one undo step.
// GUI and Python call the same controller (M05).
#include "PlotLabDocument.hpp"
#include <sst/plotlab/AnalysisTemplate.hpp>
#include <functional>

namespace SST::Prototypes::PlotLab {
using SnapshotWork = std::function<std::vector<pl::Operation>(pl::Project&,const pl::WorkContext&)>;
// Runs `work` on a snapshot of the project; the operations it returns are applied to the project on the owner thread.
class SnapshotJob final : public IJob {
public:
    std::string name;
    std::unique_ptr<pl::Project> snapshot;
    SnapshotWork work;
    std::stop_token parentStop;
    std::vector<pl::Operation> operations;
    std::string GetName() const override {return name;}
    std::string GetType() const override {return "plotlab.snapshot";}
    void Execute(JobContext&) override;
};
enum class SnapshotStage {Idle,Running,Published,Failed,Cancelled,Stale};
inline constexpr const char* snapshotStageNames[]={"idle","running","published","failed","cancelled","stale"};
struct SnapshotJobStatus {
    SnapshotStage stage=SnapshotStage::Idle;
    std::string message;
    JobId job=0;
    std::vector<pl::ReplayResult> files; // template replay: one row per input file, in order (operations cleared)
};
// Captures the chain of an imported sheet with the import recipe the project remembers for it (GUI and Python).
pl::AnalysisTemplate CaptureSheetTemplate(const Document&,pl::Id sheet,std::string name,const std::vector<pl::Id>& graphs={});
// Owner-thread controller: one job at a time. Poll publishes when the job finishes and the project did not change.
class SnapshotJobController {
public:
    SnapshotJobController(Document&,Ref<JobSystem>);
    ~SnapshotJobController();
    SnapshotJobController(const SnapshotJobController&)=delete;
    SnapshotJobController& operator=(const SnapshotJobController&)=delete;
    // Each file becomes a new book with the template's chain; blocked or failed files are reported, the others published.
    JobId ReplayTemplate(std::shared_ptr<const pl::AnalysisTemplate>,std::vector<std::filesystem::path> files,pl::Id folder=0);
    JobId RecalculateFit(pl::Id report);
    const SnapshotJobStatus& Poll();
    const SnapshotJobStatus& Wait();
    void Cancel();
    const SnapshotJobStatus& Status() const {return status;}
private:
    JobId Submit(std::string name,SnapshotWork,std::shared_ptr<std::vector<pl::ReplayResult>> files);
    Document& document;
    Ref<JobSystem> jobs;
    Ref<SnapshotJob> work;
    std::shared_ptr<std::vector<pl::ReplayResult>> files;
    std::weak_ptr<pl::Project> base;
    SnapshotJobStatus status;
};
}
