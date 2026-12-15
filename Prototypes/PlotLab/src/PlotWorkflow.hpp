#pragma once
#include "AnalysisPanel.hpp"
#include "BatchAnalysisJobs.hpp"
#include "AnalysisTemplateJobs.hpp"
#include <sst/plotlab/GraphTemplates.hpp>
#include <sst/plotlab/PlotEditing.hpp>
#include <set>

namespace SST::Prototypes::PlotLab {
std::shared_ptr<const pl::GraphSnapshot> PublicationSnapshot(const pl::Project&,pl::Id,const plot::PlotViewState* current=nullptr,std::optional<std::array<double,2>> sizeMm={},const std::map<pl::Id,plot::PlotViewState>* allViews=nullptr);
struct ExportRequest {
    std::shared_ptr<const pl::GraphSnapshot> graph;
    std::shared_ptr<const pl::DataExportSnapshot> data;
    std::filesystem::path destination,pythonRoot;
    std::string format;
    double dpi=300;
    bool failIfExists=false;
    std::optional<plot::ExportOptions> options;
    std::array<double,3> background{1,1,1};
};
enum class BatchItemStage { Pending, Creating, Exporting, Completed, Failed, Cancelled };
struct BatchItemStatus {
    pl::Id worksheet=0,graph=0;
    std::string name,message;
    std::filesystem::path destination;
    BatchItemStage stage=BatchItemStage::Pending;
};
struct BatchPlotPreview {std::shared_ptr<const pl::Project> project;pl::Id graph=0;};
BatchPlotPreview PreviewBatchPlot(const pl::Project&,const pl::BatchPlotPlan&,std::size_t item);
struct BatchPlotStatus {
    bool running=false,cancelled=false;
    std::size_t next=0;
    JobId job=0;
    std::vector<pl::Id> graphs;
    std::vector<std::string> errors;
    std::vector<BatchItemStatus> items;
};
struct MapPreviewStatus {std::shared_ptr<pl::Project> project;pl::Id graph=0;bool running=false;std::string message;};
class MapPreviewJob;
class PlotWorkflow {
public:
    PlotWorkflow(Document&,Ref<JobSystem>);
    ~PlotWorkflow();
    AnalysisController analysis;
    AnalysisPanel panel;
    BatchAnalysisController batchAnalysis;
    SnapshotJobController templateJobs; // analysis template replay and fit recalculation (plreimp4)
    pl::Id rangeLayer=0,rangeId=0; // selected range / gadget instance (inspector)
    // Run state of one range (gadget instance): its own job controller and last preview (view state, not persisted).
    struct RangeRun {RangeRun(Document& d,Ref<JobSystem> j):analysis(d,std::move(j)){} AnalysisController analysis;std::shared_ptr<const AnalysisJobResult> preview;bool saving=false;};
    RangeRun& Run(pl::Id range);
    AnalysisController& RangeAnalysis(pl::Id range=0) {return Run(range?range:rangeId).analysis;} // 0 = selected range
    std::shared_ptr<const AnalysisJobResult> RangePreview(pl::Id range=0) {return Run(range?range:rangeId).preview;}
    bool RangeSaving(pl::Id range=0) {return Run(range?range:rangeId).saving;}
    void SetRange(pl::Id layer,pl::GraphRange,std::uint64_t gesture=0,bool record=true);
    JobId RunRange(pl::Id layer,pl::Id range,bool save=false,bool select=true); // select=false: refresh a gadget without changing the inspector
    const AnalysisStatus& PollRange();
    void OpenRangeAnalysis(pl::Id layer,pl::Id range,pl::Id curve);
    pl::Id CreateMap(const pl::MapPlotRequest&);
    pl::Id CreateImage(pl::ImageGrid);
    JobId Export(ExportRequest);
    void WaitExport(JobId);
    void StartBatch(pl::BatchPlotPlan,std::string format,std::filesystem::path pythonRoot);
    const BatchPlotStatus& PollBatch();
    const BatchPlotStatus& WaitBatch();
    void CancelBatch();
    void StoreState();
    void PreviewMap(pl::MapPlotRequest);
    const MapPreviewStatus& PollMap();
private:
    Document& doc;
    Ref<JobSystem> jobs;
    pl::BatchPlotPlan batch;
    BatchPlotStatus status;
    std::weak_ptr<pl::Project> owner;
    std::uint64_t revision=0;
    std::string batchFormat;
    std::filesystem::path batchPythonRoot;
    std::map<pl::Id,std::unique_ptr<RangeRun>> rangeRuns; // ponytail: kept until the workflow closes; a removed range's controller is tiny and idle
    Ref<MapPreviewJob> mapWork;
    MapPreviewStatus mapStatus;
    JobId mapJob=0;
    std::weak_ptr<pl::Project> mapOwner;
    std::uint64_t mapRevision=0;
};
}
