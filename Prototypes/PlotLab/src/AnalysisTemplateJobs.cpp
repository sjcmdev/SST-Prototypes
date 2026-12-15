#include "AnalysisTemplateJobs.hpp"
#include "Core/JobSystem/JobContext.hpp"
#include <algorithm>
#include <thread>

namespace SST::Prototypes::PlotLab {
void SnapshotJob::Execute(JobContext& context) {
    const auto cancelled=[&]{return context.IsCancellationRequested() || parentStop.stop_requested();};
    try{operations=work(*snapshot,{cancelled,[&](double done){context.SetProgress(static_cast<float>(done),1);}});}
    catch(...){if(cancelled())throw JobCancelledException();throw;}   // engine cancellation surfaces as a Core cancel
}
pl::AnalysisTemplate CaptureSheetTemplate(const Document& d,pl::Id sheet,std::string name,const std::vector<pl::Id>& graphs) {
    const auto& p=*d.project;
    if(!p.objects().contains(sheet) || !std::holds_alternative<pl::Worksheet>(p.object(sheet).data))throw std::invalid_argument("Choose an imported worksheet");
    const auto& links=std::get<pl::Worksheet>(p.object(sheet).data).importLinks;
    if(links.size()!=1)throw std::invalid_argument("An analysis template needs a sheet with exactly one import source");
    const auto recipe=d.ImportRecipeHistory().find(links.front().recipeFingerprint);
    if(recipe==d.ImportRecipeHistory().end())throw std::invalid_argument("Saved import profile missing; import the file again first");
    return pl::captureAnalysisTemplate(p,sheet,*recipe->second,std::move(name),graphs);
}
SnapshotJobController::SnapshotJobController(Document& doc,Ref<JobSystem> pool):document(doc),jobs(std::move(pool)) {
    if(!jobs)throw std::invalid_argument("Pass the shared Core JobSystem to the analysis template jobs");
}
SnapshotJobController::~SnapshotJobController() {if(work)(void)jobs->RequestCancel(status.job);}
JobId SnapshotJobController::Submit(std::string name,SnapshotWork fn,std::shared_ptr<std::vector<pl::ReplayResult>> rows) {
    Cancel();
    auto next=CreateRef<SnapshotJob>();next->name=std::move(name);next->snapshot=document.project->operationSnapshot();next->work=std::move(fn);
    auto* context=document.ActiveJobContext();if(context)next->parentStop=context->GetStopToken();
    const auto id=context?context->SubmitJob(next):jobs->Submit(next);
    if(!id)throw std::runtime_error("Could not submit "+next->name);
    base=document.project;files=std::move(rows);
    status={};status.stage=SnapshotStage::Running;status.job=id;status.message=next->name+": running";
    work=std::move(next);return id;
}
JobId SnapshotJobController::ReplayTemplate(std::shared_ptr<const pl::AnalysisTemplate> t,std::vector<std::filesystem::path> inputs,pl::Id folder) {
    if(!t)throw std::invalid_argument("Choose an analysis template file");
    if(inputs.empty())throw std::invalid_argument("Select at least one file to apply the analysis template to");
    const auto target=folder?folder:document.project->root();
    auto rows=std::make_shared<std::vector<pl::ReplayResult>>();
    return Submit("Apply analysis template",[t,inputs=std::move(inputs),target,rows](pl::Project& p,const pl::WorkContext& work) {
        std::vector<pl::Operation> out;
        for(std::size_t i=0;i<inputs.size();++i) {
            work.check();
            pl::ReplayResult row;
            try{row=pl::replayAnalysisTemplate(p,target,*t,pl::planAnalysisTemplateFile(*t,inputs[i],work),work);}
            catch(const std::exception& e){row.path=Path(inputs[i]).Utf8();row.status=pl::ReplayStatus::Failed;row.message=e.what();}
            if(row.status==pl::ReplayStatus::Done) {
                auto staged=row.operation;staged.apply(p);   // later files see the earlier books (unique names, IDs)
                out.push_back(std::move(row.operation));
            }
            row.operation={};rows->push_back(std::move(row));
            if(work.progress)work.progress(static_cast<double>(i+1)/static_cast<double>(inputs.size()));
        }
        return out;
    },rows);
}
JobId SnapshotJobController::RecalculateFit(pl::Id report) {
    return Submit("Recalculate fit",[report](pl::Project& p,const pl::WorkContext& work) {
        std::vector<pl::Operation> out;out.push_back(pl::recalculateFit(p,report,work));return out;
    },nullptr);
}
void SnapshotJobController::Cancel() {
    if(work){(void)jobs->RequestCancel(status.job);work.reset();files.reset();status.stage=SnapshotStage::Cancelled;status.message="Cancelled; nothing applied";}
}
const SnapshotJobStatus& SnapshotJobController::Poll() {
    if(!work)return status;
    const auto job=jobs->GetJob(status.job);
    if(!job || job->status==JobStatus::Queued || job->status==JobStatus::Running)return status;
    const auto finished=std::move(work);
    if(files){status.files=std::move(*files);files.reset();}
    if(job->status==JobStatus::Cancelled || job->cancellationRequested){status.stage=SnapshotStage::Cancelled;status.message="Cancelled; nothing applied";return status;}
    if(base.lock()!=document.project){status.stage=SnapshotStage::Stale;status.message="Project changed; run it again";return status;}
    if(job->status==JobStatus::Failed){status.stage=SnapshotStage::Failed;status.message=job->errorMessage.empty()?finished->name+" failed without diagnostic details.":job->errorMessage;return status;}
    try {
        if(!finished->operations.empty()) {
            try{document.project->acceptScriptSnapshot(*finished->snapshot);}
            catch(const std::exception&){throw std::runtime_error("Project changed while "+finished->name+" ran; run it again");}
            auto group=document.undo->ScopedGroup(finished->name);
            try{for(auto& operation:finished->operations)document.Execute(std::move(operation));auto committed=group.Commit();if(!committed)throw std::runtime_error(committed.Error().technicalDetails);}
            catch(...){(void)group.Cancel();throw;}
        }
    } catch(const std::exception& e){status.stage=SnapshotStage::Failed;status.message=e.what();return status;}   // nothing applied
    status.stage=SnapshotStage::Published;
    if(status.files.empty())status.message=finished->name+": done";
    else {
        const auto count=[&](pl::ReplayStatus s){return std::count_if(status.files.begin(),status.files.end(),[&](const auto& r){return r.status==s;});};
        status.message=std::to_string(status.files.size())+" files: "+std::to_string(count(pl::ReplayStatus::Done))+" done, "+
            std::to_string(count(pl::ReplayStatus::Blocked))+" blocked, "+std::to_string(count(pl::ReplayStatus::Failed))+" failed";
    }
    return status;
}
const SnapshotJobStatus& SnapshotJobController::Wait() {
    if(work && document.ActiveJobContext())(void)document.ActiveJobContext()->WaitForJob(status.job);
    while(Poll().stage==SnapshotStage::Running)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return status;
}
}
