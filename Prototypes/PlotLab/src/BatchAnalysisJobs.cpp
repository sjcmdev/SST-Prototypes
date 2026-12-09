#include "BatchAnalysisJobs.hpp"
#include "Core/JobSystem/JobContext.hpp"
#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <thread>

namespace SST::Prototypes::PlotLab {
namespace {
struct BatchSubmission {Ref<JobSystem> jobs;Ref<BatchAnalysisJob> work;JobId id=0;JobContext* context=nullptr;};
class SubmitBatchCommand final : public ICommand {
public:
    explicit SubmitBatchCommand(Ref<BatchSubmission> submission):submission(std::move(submission)) {}
    Result<void> Execute(CommandContext&) override {submission->id=submission->context?submission->context->SubmitJob(submission->work):submission->jobs->Submit(submission->work);return {};}
    std::string Description() const override {return "Run batch processing";}
private:
    Ref<BatchSubmission> submission;
};
}
void BatchAnalysisJob::Execute(JobContext& context) {
    const auto cancelled=[&]{return context.IsCancellationRequested() || parentStop.stop_requested();};
    const auto inputs=std::move(files);
    try {
        auto summary=pl::runBatch(inputs,batchTemplate,previous.get(),{cancelled,[&](double done){context.SetProgress(static_cast<float>(done),1);}});
        result=std::make_shared<const pl::BatchSummary>(std::move(summary));
    } catch(...) {if(cancelled())throw JobCancelledException();throw;}   // engine cancellation surfaces as a Core cancel
}
pl::Id BatchSummaryWorkbook(const Document& d,const std::string& name) {
    for(auto it=d.workflowState.batches.rbegin();it!=d.workflowState.batches.rend();++it)
        if(d.project->objects().contains(it->first.workbook) && it->second->used.name==name)return it->first.workbook;
    return 0;
}
pl::Id BatchSummarySheet(const pl::Project& p,pl::Id workbook) {
    if(!p.objects().contains(workbook))return 0;
    for(auto id:p.children(workbook))if(std::holds_alternative<pl::Worksheet>(p.object(id).data))return id;
    return 0;
}
bool BatchStateCurrent(const pl::Project& p,const BatchStateKey& key) {
    const auto sheet=BatchSummarySheet(p,key.workbook);return sheet && p.object(sheet).revision==key.sheetRevision;
}
std::shared_ptr<const pl::BatchSummary> BatchSummaryState(const Document& d,pl::Id workbook) {
    const auto sheet=BatchSummarySheet(*d.project,workbook);if(!sheet)return nullptr;
    const auto it=d.workflowState.batches.find({workbook,d.project->object(sheet).revision});
    return it==d.workflowState.batches.end()?nullptr:it->second;
}
namespace {
void Resize(pl::Column& c,std::size_t n) {
    std::visit([&](auto& v){using T=typename std::decay_t<decltype(v)>::value_type;if constexpr(std::is_same_v<T,double>)v.resize(n,std::numeric_limits<double>::quiet_NaN());else v.resize(n);},c.values());
}
}
pl::Id PublishBatchSummary(Document& d,std::shared_ptr<const pl::BatchSummary> summary,pl::Id replace,const pl::BatchSummary* previous) {
    auto& p=*d.project;const auto table=pl::batchSummaryTable(*summary);
    const auto count=table.columns.empty()?0:std::visit([](const auto& v){return v.size();},table.columns.front().values());
    pl::Id book=replace,sheet=BatchSummarySheet(p,replace);
    std::vector<pl::Object> objects;std::set<pl::Id> erase;
    if(!sheet) {
        book=p.reserveId();sheet=p.reserveId();
        pl::Worksheet s;s.source=table.source;
        for(std::size_t r=0;r<count;++r)s.rows.push_back(p.reserveId());
        objects={{book,p.root(),summary->used.name,0,pl::Workbook{}},{sheet,book,"Summary",0,std::move(s)}};
        for(std::size_t c=0;c<table.columns.size();++c)objects.push_back({p.reserveId(),sheet,table.names[c],0,table.columns[c],c});
    } else {
        // In place: curves and derived columns keep their column IDs and see the new values.
        auto s=p.object(sheet);auto& rows=std::get<pl::Worksheet>(s.data).rows;const bool resized=rows.size()!=count;
        rows.resize(std::min(rows.size(),count));while(rows.size()<count)rows.push_back(p.reserveId());   // row k = file k
        std::get<pl::Worksheet>(s.data).source=table.source;objects.push_back(std::move(s));
        std::map<std::string,pl::Id> existing;std::uint64_t order=0;const auto columns=p.children(sheet);
        for(auto id:columns)if(const auto& o=p.object(id);std::holds_alternative<pl::Column>(o.data)){existing.try_emplace(o.name,id);order=std::max(order,o.order+1);}
        std::set<pl::Id> refreshed;
        for(std::size_t c=0;c<table.columns.size();++c) {
            const auto it=existing.find(table.names[c]);
            if(it==existing.end()){objects.push_back({p.reserveId(),sheet,table.names[c],0,table.columns[c],order++});continue;}   // appended
            auto o=p.object(it->second);auto& column=std::get<pl::Column>(o.data);column.values()=table.columns[c].values();column.units=table.columns[c].units;
            objects.push_back(std::move(o));refreshed.insert(it->second);
        }
        std::set<std::string> owned;if(previous){const auto old=pl::batchSummaryTable(*previous);owned.insert(old.names.begin(),old.names.end());}
        for(auto id:columns) {
            const auto& o=p.object(id);if(!std::holds_alternative<pl::Column>(o.data) || refreshed.contains(id))continue;
            if(owned.contains(o.name)){const auto ids=d.RemovalIds(id);erase.insert(ids.begin(),ids.end());}   // vanished batch column
            // ponytail: user columns are padded/truncated like a row insert; a formula column there blocks a row-count change.
            else if(resized){auto copy=o;Resize(std::get<pl::Column>(copy.data),count);objects.push_back(std::move(copy));}
        }
        std::erase_if(objects,[&](const pl::Object& o){return erase.contains(o.id);});
    }
    d.Execute(p.change("Batch processing: "+summary->used.name,std::move(objects),std::vector<pl::Id>(erase.begin(),erase.end())));
    d.workflowState.batches[{book,p.object(sheet).revision}]=std::move(summary);d.workflowDirty=true;
    return book;
}
BatchAnalysisController::BatchAnalysisController(Document& doc,Ref<JobSystem> pool):document(doc),jobs(std::move(pool)) {
    if(!jobs)throw std::invalid_argument("Pass the shared Core JobSystem to batch processing");
    if(!document.commands->HasCommand(CommandID{"plotlab.batch.run"})) {
        auto registered=document.commands->Register({CommandID{"plotlab.batch.run"},"Run batch processing","PlotLab","",{},CommandFlags::AsyncCapable},
            [](CommandContext& context)->Unique<ICommand> {
                const auto* submission=context.TryGet<Ref<BatchSubmission>>("batch.submission");
                return submission?CreateUnique<SubmitBatchCommand>(*submission):nullptr;
            });
        if(!registered)throw std::runtime_error(registered.Error().technicalDetails);
    }
}
BatchAnalysisController::~BatchAnalysisController() {if(work)(void)jobs->RequestCancel(status.job);}
JobId BatchAnalysisController::Submit(pl::BatchTemplate t,std::vector<std::filesystem::path> files) {
    Cancel();
    if(files.empty())throw std::invalid_argument("Select at least one file for batch processing");
    if(t.x.empty() || t.y.empty())throw std::invalid_argument("Choose the X and Y columns of the batch template");
    auto next=CreateRef<BatchAnalysisJob>();
    replace=BatchSummaryWorkbook(document,t.name);
    next->previous=BatchSummaryState(document,replace);
    next->files=std::move(files);next->batchTemplate=std::move(t);
    auto submission=CreateRef<BatchSubmission>();submission->jobs=jobs;submission->work=next;
    submission->context=document.ActiveJobContext();if(submission->context)next->parentStop=submission->context->GetStopToken();
    CommandContext context;context.Set("batch.submission",submission);
    const auto outcome=document.commands->Execute(CommandID{"plotlab.batch.run"},std::move(context));
    if(!outcome)throw std::runtime_error(outcome.Error().technicalDetails);
    base=document.project;work=std::move(next);
    status.job=submission->id;status.progress=0;status.stage=BatchStage::Running;status.message="Processing files";return status.job;
}
void BatchAnalysisController::Cancel() {
    if(work){(void)jobs->RequestCancel(status.job);work.reset();status.stage=BatchStage::Cancelled;status.message="Batch processing cancelled; previous summary kept";}
}
const BatchAnalysisStatus& BatchAnalysisController::Poll() {
    if(!work)return status;
    const auto job=jobs->GetJob(status.job);
    if(job)status.progress=job->totalWork>0?std::clamp(job->completedWork/job->totalWork,0.f,1.f):0;
    if(!job || job->status==JobStatus::Queued || job->status==JobStatus::Running)return status;
    const auto finished=std::move(work);
    if(job->status==JobStatus::Cancelled || job->cancellationRequested){status.stage=BatchStage::Cancelled;status.message="Batch processing cancelled; previous summary kept";return status;}
    if(base.lock()!=document.project){status.stage=BatchStage::Stale;status.message="Project changed; run the batch again";return status;}
    if(job->status==JobStatus::Failed || !finished->result){status.stage=BatchStage::Failed;status.message=job->errorMessage.empty()?"Batch processing failed without diagnostic details.":job->errorMessage;return status;}
    const auto& rows=finished->result->rows;
    status.analysed=std::count_if(rows.begin(),rows.end(),[](const auto& r){return r.status==pl::BatchStatus::Done;});
    status.reused=std::count_if(rows.begin(),rows.end(),[](const auto& r){return r.status==pl::BatchStatus::Reused;});
    status.failed=rows.size()-status.analysed-status.reused;
    try{status.workbook=PublishBatchSummary(document,finished->result,document.project->objects().contains(replace)?replace:0,finished->previous.get());}
    catch(const std::exception& e){status.stage=BatchStage::Failed;status.message=e.what();return status;}   // nothing applied
    status.summary=finished->result;
    status.stage=BatchStage::Published;status.progress=1;
    status.message=std::to_string(rows.size())+" files: "+std::to_string(status.analysed)+" analysed, "+std::to_string(status.reused)+" reused, "+std::to_string(status.failed)+" failed";
    return status;
}
const BatchAnalysisStatus& BatchAnalysisController::Wait() {
    if(work && document.ActiveJobContext())(void)document.ActiveJobContext()->WaitForJob(status.job);
    while(Poll().stage==BatchStage::Running)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return status;
}
}
