#include "PlotWorkflow.hpp"
#include "PlotLabExport.hpp"
#include "WorksheetPython.hpp"
#include <sst/plotlab/host/PlotExport.hpp>
#include <sst/plotlab/host/PlotRaster.hpp>
#include "Core/Threading/ThreadAffinity.hpp"
#include "Core/JobSystem/JobContext.hpp"
#include <chrono>
#include <thread>

namespace SST::Prototypes::PlotLab {
void PlotWorkflow::SetRange(pl::Id layer,pl::GraphRange range,std::uint64_t gesture,bool record) {
    if(!range.id)range.id=doc.project->reserveId();
    doc.Execute(pl::setGraphRange(*doc.project,layer,range),gesture,layer);
    rangeLayer=layer;rangeId=range.id;
    if(record) {
        std::string curves="[";for(auto id:range.curves){if(curves.size()>1)curves+=", ";curves+=std::to_string(id);}curves+="]";
        std::string settings;
        if(range.linearFit){const auto& fit=*range.linearFit;std::string parameters="[";
            for(const auto& p:fit.parameters){if(parameters.size()>1)parameters+=", ";parameters+="dict(name="+PythonString(p.name)+", units="+PythonString(p.units)+", start_parameter_units="+pl::fullPrecision(p.start)+", lower_parameter_units="+pl::fullPrecision(p.lower)+", upper_parameter_units="+pl::fullPrecision(p.upper)+", fixed="+(p.fixed?"True":"False")+")";}parameters+="]";
            settings=", operation="+PythonString(pl::scientificOperationIds[static_cast<unsigned>(fit.operation)])+", degree="+std::to_string(fit.degree)+", auto_initial_guess="+(fit.autoInitialGuess?"True":"False")+", combined_report="+(fit.combinedReport?"True":"False")+", parameters="+parameters+", user_model_id="+PythonString(fit.userModelId)+", model_version="+std::to_string(fit.modelVersion)+", find_x_at_y_y_units="+(fit.findXAtY?pl::fullPrecision(*fit.findXAtY):"None")+", find_y_at_x_x_units="+(fit.findYAtX?pl::fullPrecision(*fit.findYAtX):"None");
        }
        doc.RecordPython("project.by_id("+std::to_string(layer)+").set_range(range_id="+std::to_string(range.id)+", name="+PythonString(range.name)+", x_range_x_units=("+pl::fullPrecision(range.lower)+", "+pl::fullPrecision(range.upper)+"), curve_ids="+curves+", row_from="+std::to_string(range.rowFrom)+", row_to="+std::to_string(range.rowTo)+", visible="+(range.visible?"True":"False")+", quick_fit="+(range.linearFit?"True":"False")+", axis_scale="+(range.linearFit && range.linearFit->axisScale?"True":"False")+", log_x="+(range.linearFit && range.linearFit->logX?"True":"False")+", log_y="+(range.linearFit && range.linearFit->logY?"True":"False")+settings+")");
    }
}
JobId PlotWorkflow::RunRange(pl::Id layer,pl::Id id,bool save,bool select) {
    const auto& range=pl::graphRange(*doc.project,layer,id);
    std::vector<std::pair<std::string,pl::AnalysisRecipe>> recipes;
    const auto prefix=save?"quick-save-"+std::to_string(doc.project->reserveId()):"range-live-"+std::to_string(id);
    for(auto curve:range.curves){auto key=prefix+"-"+std::to_string(curve);recipes.emplace_back(key,pl::graphRangeRecipe(*doc.project,layer,id,curve,key));}
    // OWN1210-38: the live range fit is exact (default tolerance) so it updates while dragging; only a save rewrites Fit report sheets.
    // Gadgets step 1: every range (gadget instance) has its own controller and preview, so several gadgets on one layer run side by side.
    auto& run=Run(id);run.analysis.updateReports=save;auto job=run.analysis.SubmitBatch(std::move(recipes),panel.userModel,false);
    if(save)doc.RecordPython("next(r for r in project.by_id("+std::to_string(layer)+").ranges if r.id == "+std::to_string(id)+").fit(save=True)");
    if(select){rangeLayer=layer;rangeId=id;}run.saving=save;return job;
}
PlotWorkflow::RangeRun& PlotWorkflow::Run(pl::Id range) {
    auto& run=rangeRuns[range];if(!run)run=std::make_unique<RangeRun>(doc,jobs);return *run;
}
const AnalysisStatus& PlotWorkflow::PollRange() {
    for(auto& [id,run]:rangeRuns) {
        const auto& status=run->analysis.Poll();
        if(status.stage==AnalysisStage::PreviewReady) {
            run->preview=status.preview;
            if(run->saving){run->analysis.Accept();run->saving=false;}
        }
        if(status.stage==AnalysisStage::Failed || status.stage==AnalysisStage::Stale || status.stage==AnalysisStage::Cancelled)run->saving=false;
    }
    return RangeAnalysis().Status();
}
void PlotWorkflow::OpenRangeAnalysis(pl::Id layer,pl::Id id,pl::Id curve) {
    auto recipe=pl::graphRangeRecipe(*doc.project,layer,id,curve,"range-analysis-"+std::to_string(doc.project->reserveId()));
    recipe.combinedFitReport=false;panel.SetRecipe(std::move(recipe));panel.open=true;doc.workflowDirty=true;
}
plot::PlotViewState CapturePublicationView(const plot::PlotViewState& v) {
    // Only publication state crosses to a worker; contour/axis caches can contain large source-derived arrays.
    return plot::CapturePlotView(v);
}
std::shared_ptr<const pl::GraphSnapshot> PublicationSnapshot(const pl::Project& p,pl::Id graph,const plot::PlotViewState* current,std::optional<std::array<double,2>> sizeMm,const std::map<pl::Id,plot::PlotViewState>* allViews) {
    const auto layer=p.children(graph).front();const auto& settings=std::get<pl::Layer>(p.object(layer).data);auto view=CapturePublicationView(current?*current:settings.view);
    if(!view.viewport) {
        std::vector<plot::SeriesEntryView> series;for(auto id:p.children(layer))series.push_back(p.series(id));
        auto boundsSpec=settings.spec;boundsSpec.autoFit=plot::AutoFit::Always;
        view.viewport=plot::ResolveBounds(boundsSpec,series.data(),series.size(),view);
        if(!view.viewport)throw std::invalid_argument("Graph has no finite visible values in the axis domains");
    }
    if(!view.camera)view.camera=pl::resolveLayerView(p,layer,allViews).camera;
    return pl::snapshotGraph(p,graph,view,sizeMm,allViews);
}
namespace {
class FileExportJob final:public IJob {
public:
    ExportRequest request;
    std::stop_token parentStop;
    std::string GetName() const override {return "Export PlotLab file";}
    std::string GetType() const override {return "plotlab.export";}
    bool UsesPythonRuntime() const override {return true;}
    void Execute(JobContext& context) override {
        context.ThrowIfCancellationRequested();if(parentStop.stop_requested())throw JobCancelledException();context.SetStage("Writing publication/data file");
        const auto destination=request.destination;
        struct Staging {std::filesystem::path directory;~Staging(){if(!directory.empty()){std::error_code error;std::filesystem::remove_all(directory,error);}}} staging;
        if(request.failIfExists) {
            if(std::filesystem::exists(destination))throw std::invalid_argument("Batch destination appeared before writing; existing file preserved");
            auto directory=destination;directory+=L".batch-writing";
            if(!std::filesystem::create_directory(directory))throw std::runtime_error("Batch destination is already being written");
            staging.directory=directory;request.destination=directory/destination.filename();
        }
        if(request.graph) {
            PlotExportRequest graph;graph.snapshot=request.graph;graph.destination=request.destination;graph.format=request.format;graph.dpi=request.dpi;
            graph.options.format=request.format;graph.options.widthMm=request.graph->widthMm;graph.options.heightMm=request.graph->heightMm;graph.options.dpi=request.dpi;
            std::copy(request.background.begin(),request.background.end(),graph.options.background.begin());
            if(request.options)graph.options=*request.options;
            ExportPlotsJson(context,std::span{&graph,1});
        }
        else ExportData(*request.data,request.destination,request.format,request.pythonRoot,[&]{return context.IsCancellationRequested() || parentStop.stop_requested();});
        context.ThrowIfCancellationRequested();if(parentStop.stop_requested())throw JobCancelledException();
        // Exclusive publication preserves a destination created while rendering or encoding.
        if(request.failIfExists)std::filesystem::create_hard_link(request.destination,destination);
        request.graph.reset();request.data.reset();context.SetProgress(1,1);
    }
};
struct ExportSubmission {Ref<JobSystem> jobs;Ref<FileExportJob> work;JobId id=0;JobContext* context=nullptr;};
class ExportCommand final:public ICommand {
    Ref<ExportSubmission> submission;
public:
    explicit ExportCommand(Ref<ExportSubmission> s):submission(std::move(s)) {}
    Result<void> Execute(CommandContext&) override {submission->id=submission->context?submission->context->SubmitJob(submission->work):submission->jobs->Submit(submission->work);return {};}
    std::string Description() const override {return "Export PlotLab file";}
};
pl::Id NewGraph(const pl::Project& project,const std::set<pl::Id>& before) {
    for(const auto& [id,o]:project.objects())if(std::holds_alternative<pl::Graph>(o->data) && !before.contains(id))return id;
    throw std::runtime_error("No graph was created");
}
std::set<pl::Id> GraphIds(const pl::Project& p) {
    std::set<pl::Id> ids;for(const auto& [id,o]:p.objects())if(std::holds_alternative<pl::Graph>(o->data))ids.insert(id);return ids;
}
}
BatchPlotPreview PreviewBatchPlot(const pl::Project& source,const pl::BatchPlotPlan& plan,std::size_t index) {
    if(plan.sourceProject && (plan.sourceProject!=source.id() || plan.sourceRevision!=source.revision()))throw std::invalid_argument("Template source changed; preflight again");
    auto project=std::shared_ptr<pl::Project>(source.operationSnapshot().release());
    const auto ids=GraphIds(*project);
    pl::applyBatchPlotItem(*project,project->root(),plan,index).apply(*project);
    const auto graph=NewGraph(*project,ids);
    return {std::move(project),graph};
}
PlotWorkflow::PlotWorkflow(Document& d,Ref<JobSystem> pool):analysis(d,pool),panel(analysis),batchAnalysis(d,pool),templateJobs(d,pool),doc(d),jobs(std::move(pool)) {
    panel.SetRecipe(doc.workflowState.recipe);panel.open=doc.workflowState.analysisOpen;
    panel.previewView=doc.workflowState.previewView;panel.residualView=doc.workflowState.residualView;
    if(!doc.commands->HasCommand(CommandID{"plotlab.export.file"})) {
        auto result=doc.commands->Register({CommandID{"plotlab.export.file"},"Export publication/data","PlotLab","",{},CommandFlags::AsyncCapable},[](CommandContext& c)->Unique<ICommand> {
            auto s=c.TryGet<Ref<ExportSubmission>>("export.submission");return s?CreateUnique<ExportCommand>(*s):nullptr;
        });
        if(!result)throw std::runtime_error(result.Error().technicalDetails);
    }
}
PlotWorkflow::~PlotWorkflow() {CancelBatch();if(mapJob)(void)jobs->RequestCancel(mapJob);}
void PlotWorkflow::StoreState() {doc.workflowState.recipe=panel.Recipe();doc.workflowState.analysisOpen=panel.open;doc.workflowState.previewView=CapturePublicationView(panel.previewView);doc.workflowState.residualView=CapturePublicationView(panel.residualView);}
pl::Id PlotWorkflow::CreateMap(const pl::MapPlotRequest& request) {auto ids=GraphIds(*doc.project);doc.Execute(pl::createMapPlot(*doc.project,doc.project->root(),request));return NewGraph(*doc.project,ids);}
pl::Id PlotWorkflow::CreateImage(pl::ImageGrid grid) {auto ids=GraphIds(*doc.project);doc.Execute(pl::createImageMap(*doc.project,doc.project->root(),std::move(grid)));return NewGraph(*doc.project,ids);}
JobId PlotWorkflow::Export(ExportRequest request) {
    if(Threading::IsMainThread())PlotRaster::Start();
    if((!request.graph)==(!request.data))throw std::invalid_argument("Choose exactly one graph or data snapshot");
    if(std::filesystem::exists(request.destination))for(const auto& [id,object]:doc.project->objects())if(const auto* sheet=std::get_if<pl::Worksheet>(&object->data)) {
        for(const auto& [key,path]:sheet->source)if(key=="path" || key=="file" || key=="filename") {
            std::error_code error;
            const auto source=std::filesystem::path(std::u8string(path.begin(),path.end()));
            if(std::filesystem::equivalent(request.destination,source,error))throw std::invalid_argument("Export cannot replace a source file; choose a different destination");
        }
    }
    auto s=CreateRef<ExportSubmission>();s->jobs=jobs;s->work=CreateRef<FileExportJob>();s->work->request=std::move(request);
    s->context=doc.ActiveJobContext();if(s->context)s->work->parentStop=s->context->GetStopToken();
    CommandContext c;c.Set("export.submission",s);auto result=doc.commands->Execute(CommandID{"plotlab.export.file"},std::move(c));
    if(!result)throw std::runtime_error(result.Error().technicalDetails);return s->id;
}
void PlotWorkflow::WaitExport(JobId id) {
    if(auto parent=doc.ActiveJobContext())(void)parent->WaitForJob(id);
    for(;;) {auto job=jobs->GetJob(id);if(!job)throw std::invalid_argument("Unknown export job");
        if(job->status==JobStatus::Completed)return;
        if(job->status==JobStatus::Failed || job->status==JobStatus::Cancelled)throw std::runtime_error(job->errorMessage.empty()?"Export cancelled":job->errorMessage);
        if(Threading::IsMainThread())PlotRaster::Pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}
void PlotWorkflow::StartBatch(pl::BatchPlotPlan plan,std::string format,std::filesystem::path pythonRoot) {
    if(Threading::IsMainThread())PlotRaster::Start();
    if(status.running)throw std::invalid_argument("A template batch is already running");
    if(!plan.valid() || plan.items.empty())throw std::invalid_argument("Resolve every template mapping and output collision before Run");
    if(plan.sourceProject && (plan.sourceProject!=doc.project->id() || plan.sourceRevision!=doc.project->revision()))throw std::invalid_argument("Template source changed; preflight again");
    for(const auto& item:plan.items) {
        if(!pl::mapGraphTemplate(*doc.project,item.worksheet,*plan.graphTemplate,item.mapping.columns).valid())throw std::invalid_argument("Template source changed; preflight again");
        for(const auto& member:item.members)if(!pl::mapGraphTemplate(*doc.project,member.worksheet,*plan.graphTemplate,member.mapping.columns).valid())throw std::invalid_argument("Template member changed; preflight again");
        if(!item.destination.empty() && std::filesystem::exists(item.destination))throw std::invalid_argument("Batch destination appeared after preflight; choose another output");
    }
    batch=std::move(plan);batchFormat=std::move(format);batchPythonRoot=std::move(pythonRoot);owner=doc.project;revision=doc.project->revision();status={};status.running=true;
    for(const auto& item:batch.items)status.items.push_back({item.worksheet,0,item.graphName,{},item.destination});
}
const BatchPlotStatus& PlotWorkflow::PollBatch() {
    if(!status.running)return status;
    if(status.job) {
        auto job=jobs->GetJob(status.job);if(job && (job->status==JobStatus::Queued || job->status==JobStatus::Running))return status;
        auto& item=status.items.at(status.next-1);
        if(job && job->status==JobStatus::Completed)item.stage=BatchItemStage::Completed;
        else {
            item.stage=job && job->status==JobStatus::Cancelled?BatchItemStage::Cancelled:BatchItemStage::Failed;
            item.message=job?(job->errorMessage.empty()?"Export cancelled or failed":job->errorMessage):"Export job disappeared";
            if(item.stage==BatchItemStage::Failed)status.errors.push_back(item.message);
        }
        status.job=0;
    }
    if(status.cancelled || status.next==batch.items.size()) {
        for(std::size_t i=status.next;i<status.items.size();++i)status.items[i].stage=BatchItemStage::Cancelled;
        status.running=false;return status;
    }
    if(owner.lock()!=doc.project || revision!=doc.project->revision()) {
        const std::string message="Project changed; preflight the remaining batch again";
        status.errors.push_back(message);
        for(std::size_t i=status.next;i<status.items.size();++i){status.items[i].stage=BatchItemStage::Failed;status.items[i].message=message;}
        status.running=false;return status;
    }
    const auto index=status.next++;auto& result=status.items.at(index);result.stage=BatchItemStage::Creating;
    try {
        if(!batch.items[index].destination.empty() && std::filesystem::exists(batch.items[index].destination))throw std::invalid_argument("Batch destination already exists");
        auto ids=GraphIds(*doc.project);doc.Execute(pl::applyBatchPlotItem(*doc.project,doc.project->root(),batch,index));
        revision=doc.project->revision();auto graph=NewGraph(*doc.project,ids);status.graphs.push_back(graph);result.graph=graph;
        const auto& item=batch.items[index];
        if(!item.destination.empty()) {
            ExportRequest r;r.graph=doc.SnapshotGraph(graph);r.destination=item.destination;r.format=batchFormat;r.pythonRoot=batchPythonRoot;r.failIfExists=true;status.job=Export(std::move(r));result.stage=BatchItemStage::Exporting;
        } else result.stage=BatchItemStage::Completed;
    } catch(const std::exception& e) {result.stage=BatchItemStage::Failed;result.message=e.what();status.errors.push_back(result.message);}
    return status;
}
const BatchPlotStatus& PlotWorkflow::WaitBatch() {while(PollBatch().running){if(Threading::IsMainThread())PlotRaster::Pump();if(status.job && doc.ActiveJobContext())(void)doc.ActiveJobContext()->WaitForJob(status.job);else std::this_thread::sleep_for(std::chrono::milliseconds(1));}return status;}
void PlotWorkflow::CancelBatch() {if(!status.running)return;status.cancelled=true;if(status.job)(void)jobs->RequestCancel(status.job);}
class MapPreviewJob final:public IJob {
public:
    std::shared_ptr<pl::Project> project;
    pl::MapPlotRequest request;
    pl::Id graph=0;
    std::string GetName() const override {return "Preview map / contours";}
    std::string GetType() const override {return "plotlab.map.preview";}
    void Execute(JobContext& context) override {
        context.ThrowIfCancellationRequested();auto ids=GraphIds(*project);
        pl::createMapPlot(*project,project->root(),request).apply(*project);graph=NewGraph(*project,ids);context.ThrowIfCancellationRequested();
    }
};
void PlotWorkflow::PreviewMap(pl::MapPlotRequest request) {
    if(mapJob)(void)jobs->RequestCancel(mapJob);mapWork=CreateRef<MapPreviewJob>();mapWork->request=std::move(request);
    mapWork->project=std::shared_ptr<pl::Project>(doc.project->operationSnapshot().release());mapOwner=doc.project;mapRevision=doc.project->revision();
    mapJob=jobs->Submit(mapWork);mapStatus.running=true;mapStatus.message="Computing map preview";
}
const MapPreviewStatus& PlotWorkflow::PollMap() {
    if(!mapWork)return mapStatus;auto job=jobs->GetJob(mapJob);
    if(!job || job->status==JobStatus::Queued || job->status==JobStatus::Running)return mapStatus;
    mapStatus.running=false;
    if(mapOwner.lock()!=doc.project || mapRevision!=doc.project->revision())mapStatus.message="Source changed; edit a setting to recalculate";
    else if(job->status==JobStatus::Completed) {mapStatus.project=std::move(mapWork->project);mapStatus.graph=mapWork->graph;mapStatus.message.clear();}
    else mapStatus.message=job->errorMessage;
    mapWork.reset();return mapStatus;
}
}
