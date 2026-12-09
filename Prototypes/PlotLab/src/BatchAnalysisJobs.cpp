#include "BatchAnalysisJobs.hpp"
#include "Core/JobSystem/JobContext.hpp"
#include <algorithm>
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
        if(d.project->objects().contains(it->first) && it->second->used.name==name)return it->first;
    return 0;
}
pl::Id PublishBatchSummary(Document& d,std::shared_ptr<const pl::BatchSummary> summary,pl::Id replace) {
    auto& p=*d.project;const auto table=pl::batchSummaryTable(*summary);
    const auto folder=replace?p.object(replace).parent:p.root();
    const pl::Id book=p.reserveId(),sheet=p.reserveId();
    pl::Worksheet s;s.source=table.source;
    const auto count=table.columns.empty()?0:std::visit([](const auto& v){return v.size();},table.columns.front().values());
    for(std::size_t r=0;r<count;++r)s.rows.push_back(p.reserveId());
    std::vector<pl::Object> objects{{book,folder,summary->used.name,0,pl::Workbook{}},{sheet,book,"Summary",0,std::move(s)}};
    for(std::size_t c=0;c<table.columns.size();++c)objects.push_back({p.reserveId(),sheet,table.names[c],0,table.columns[c],c});
    d.Execute(p.change("Batch processing: "+summary->used.name,std::move(objects),replace?d.RemovalIds(replace):std::vector<pl::Id>{}));
    d.workflowState.batches[book]=std::move(summary);d.workflowDirty=true;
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
    if(replace)next->previous=document.workflowState.batches.at(replace);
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
    status.summary=finished->result;
    status.workbook=PublishBatchSummary(document,finished->result,document.project->objects().contains(replace)?replace:0);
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
