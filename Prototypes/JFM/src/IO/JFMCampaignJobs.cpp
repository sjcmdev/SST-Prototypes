#include "Core/dspch.hpp"
#include "IO/JFMCampaignJobs.hpp"
#include "IO/JFMPythonPrefitBridge.hpp"
#include "IO/JFMMonteCarloStorage.hpp"
#include "Analysis/JFMFitEngine.hpp"
#include "Core/Commands/CommandRegistry.hpp"
#include "Core/Diagnostics/OperationOutcome.hpp"
#include "Core/JobSystem/JobContext.hpp"
#include "Core/JobSystem/JobSystem.hpp"
#include <chrono>
#include <ctime>

namespace SST::Prototypes::JFM {
namespace {
class CellJob final:public IJob {
    Ref<JFMWorkspaceStore> store;
    ProjectHandle project;
    std::string runId;
    Path pythonRoot, outputRoot;
    void Update(const std::function<void(JFMRunRecord&)>& fn) { (void)store->UpdateAnalysisRun(project,runId,fn); }
    void Stage(JobContext& context,JFMRunStatus status) {
        context.SetStage(JFMRunStatusName(status)); Update([&](auto& r){r.status=status;});
    }
public:
    CellJob(Ref<JFMWorkspaceStore> s,ProjectHandle p,std::string id,Path python,Path output)
        :store(std::move(s)),project(p),runId(std::move(id)),pythonRoot(std::move(python)),outputRoot(std::move(output)){}
    ~CellJob() override {
        Update([](auto& r){r.status=JFMRunStatus::Cancelled;r.finishedUtc=JFMCampaignUtcNow();r.error="Cancelled before execution.";});
    }
    std::string GetName() const override{return "JFM campaign cell "+runId;}
    std::string GetType() const override{return "jfm.campaign.cell";}
    LogContext GetLogContext() const override {
        const auto run=store->FindAnalysisRun(project,runId);
        return {"jfm.campaign.cell","JFM","job.lifecycle",runId,run?run->cellId:std::string{},0,0,outputRoot/Path(runId)/Path("attempt-0001")};
    }
    void Execute(JobContext& context) override {
        auto run=store->FindAnalysisRun(project,runId);
        if(!run || !run->input) throw std::runtime_error("Missing frozen campaign input.");
        if(run->status!=JFMRunStatus::Queued)
            throw OperationException(MakeOperationError(ErrorCategory::Validation,"Queue this cell again to create a new Run/Attempt; an existing Run cannot be retried in place.","JFM campaign","jfm.campaign.immutable"));
        auto cancelled=[&] {
            const auto current=store->FindAnalysisRun(project,runId);
            return context.IsCancellationRequested() || !current || current->cancelRequested;
        };
        JobContext work([&](float done,float total){
            context.SetProgress(done,total);
            Update([&](auto& r){r.attempted=static_cast<int>(done);});
        },{}, {},[&](JobLogLevel,const std::string& message){context.LogInfo(message);},cancelled,
            [&](const Ref<IJob>& job,JobPriority p){return context.SubmitJob(job,p);},
            [&](JobId id){return context.WaitForJob(id);},context.GetWorkerCount(),context.GetStopToken());
        try {
            work.ThrowIfCancellationRequested();
            const auto directory=outputRoot/Path(runId)/Path("attempt-0001");
            const auto frozen=SaveJFMCampaignRun(store->GetProjectSnapshot(project),*run,directory);
            if(!frozen)throw OperationException(frozen.Error());
            auto record=run->input->characteristic;
            JFMPrefitState prefit;
            JFMFitState point;
            Stage(context,JFMRunStatus::Prefitting);
            if(record.info.prefit && record.info.prefit->status=="completed")prefit=*record.info.prefit;
            else {
                auto prepared=JFMPythonPrefitBridge(pythonRoot).Run(record);
                if(!prepared)throw OperationException(prepared.Error());
                prefit=std::move(prepared->state);
                // The bridge returns numerical state; mirror the workspace's successful-prefit lifecycle.
                prefit.status="completed";
                prefit.manualLowerVoltage=record.info.prefit->manualLowerVoltage;
                prefit.manualUpperVoltage=record.info.prefit->manualUpperVoltage;
            }
            work.ThrowIfCancellationRequested();record.info.prefit=prefit;
            Ref<const JFMRunRecord> reused;
            for(const auto& candidate:store->GetProjectSnapshot(project).analysisRuns)
                if(candidate->id!=runId && candidate->input && candidate->pointFit && candidate->prefit
                    && *candidate->prefit==prefit && candidate->pointFit->accepted && JFMSamePointInput(*run->input,*candidate->input)) {reused=candidate;break;}
            if(reused) {
                prefit=*reused->prefit; point=*reused->pointFit;
                Update([&](auto& r){r.reusedPointRunId=reused->id;r.prefit=reused->prefit;r.pointFit=reused->pointFit;});
            } else {
                Stage(context,JFMRunStatus::Fitting);
                auto fitted=RunJFMSimplexFit(record,run->input->settings);
                if(!fitted) throw OperationException(fitted.Error());
                point=std::move(fitted->state);
                if(!point.accepted) throw std::runtime_error("Point fit did not produce an accepted endpoint.");
                Update([&](auto& r){r.prefit=CreateRef<const JFMPrefitState>(prefit);r.pointFit=CreateRef<const JFMFitState>(point);});
            }
            work.ThrowIfCancellationRequested();
            Stage(context,JFMRunStatus::Sampling);
            auto mc=RunJFMMonteCarlo(record,prefit,point,run->input->settings,&work);
            if(!mc) throw OperationException(mc.Error());
            if(run->input->settings.preferGpu && (mc->state.backend!="cuda" || std::any_of(mc->result.samples.begin(),mc->result.samples.end(),[](const auto& s){return !s.usedGpu;})))
                throw std::runtime_error("Campaign GPU FP64 did not complete entirely on CUDA; CPU fallback is not a GPU campaign result.");
            work.ThrowIfCancellationRequested();
            auto samples=CreateRef<const JFMMonteCarloResult>(std::move(mc->result));
            Update([&](auto& r){r.summary=mc->state;r.result=samples;r.attempted=static_cast<int>(samples->samples.size());});
            if(run->input->output==JFMCampaignOutput::ParameterSamples) {
                Stage(context,JFMRunStatus::Saving);
                const auto file=directory/Path("samples.h5");
                const auto saved=SaveJFMMonteCarloHdf5(file,*samples,[&]{work.ThrowIfCancellationRequested();});
                if(!saved) throw OperationException(saved.Error());
                const auto contentHash=JFMCampaignArtifactHash(file);
                Update([&](auto& r){
                    r.chunk={r.workId,0,samples->samples.size(),file,true,mc->state.backend,contentHash};
                    r.durable=static_cast<int>(samples->samples.size());r.summary.outputPath=directory;
                    r.summary.sampleSaveStatus="saved";r.summary.sampleStorageId=runId;
                    r.result.reset();
                });
            } else Update([](auto& r){r.result.reset();r.summary.sampleSaveStatus="summary_only";});
            auto completed=*store->FindAnalysisRun(project,runId);completed.status=JFMRunStatus::Completed;completed.finishedUtc=JFMCampaignUtcNow();
            const auto saved=SaveJFMCampaignRun(store->GetProjectSnapshot(project),completed,directory);
            if(!saved)throw OperationException(saved.Error());
            Update([&](auto& r){r.status=JFMRunStatus::Completed;r.finishedUtc=completed.finishedUtc;});
            context.SetProgress(1,1);
        } catch(const std::exception& e) {
            const bool stopped=cancelled();
            Update([&](auto& r){r.status=stopped?JFMRunStatus::Cancelled:JFMRunStatus::Failed;r.error=e.what();r.finishedUtc=JFMCampaignUtcNow();
                if(!r.chunk.committed){r.summary.sampleSaveStatus=stopped?"cancelled":"failed";r.summary.sampleSaveError=e.what();}});
            if(stopped) throw JobCancelledException(e.what());
            throw;
        }
    }
};
class CampaignCommand final:public ICommand {
    Ref<JobSystem> jobs; Ref<JFMWorkspaceStore> store; Path pythonRoot,outputRoot;
public:
    CampaignCommand(Ref<JobSystem> j,Ref<JFMWorkspaceStore> s,Path p,Path o):jobs(std::move(j)),store(std::move(s)),pythonRoot(std::move(p)),outputRoot(std::move(o)){}
    std::string Description() const override{return "JFM campaign";}
    Result<void> Execute(CommandContext& context) override {
        const auto request=context.TryGet<JFMCampaignRequest>("request");
        const auto response=context.TryGet<Ref<JFMCampaignResponse>>("response");
        const auto invalid=[](const std::string& error)->Result<void>{return MakeOperationError(ErrorCategory::Validation,error,"JFM campaign","jfm.campaign.validation");};
        if(!request || !response || !*response || !store || !jobs) return invalid("Missing campaign command context.");
        const auto p=request->project;
        if(!store->CaptureProjectState(p)) return invalid("Unknown project_id.");
        auto& out=**response;
        if(request->operation==JFMCampaignOperation::Create || request->operation==JFMCampaignOperation::Preview) {
            std::vector<JFMCharacteristicRecord> records;
            for(auto id:request->definition.curves) if(auto c=store->FindCharacteristicRecord({p,id})) records.push_back(std::move(*c));
            auto plan=PlanJFMCampaign(request->definition,records);
            if(!plan) return plan.Error();
            out.campaignId=plan->definition.id;
            out.plan=CreateRef<const JFMCampaign>(std::move(*plan));
            if(request->operation==JFMCampaignOperation::Create && !store->AddCampaign(p,out.plan)) return invalid("Cannot attach campaign.");
            return {};
        }
        if(request->operation==JFMCampaignOperation::Cancel) {
            // Validate the entire selection before mutating it.
            for(const auto& id:request->runIds) {
                const auto run=store->FindAnalysisRun(p,id);
                if(!run)return invalid("Unknown run_id: "+id);
                if(!JFMRunFinished(run->status) && run->input->solverPolicy!=JFMCampaignPointPolicy)
                    return invalid("Cancel interactive work in the Jobs panel; this action cancels campaign Runs.");
            }
            for(const auto& id:request->runIds) {
                const auto run=store->FindAnalysisRun(p,id);
                if(JFMRunFinished(run->status))continue;
                (void)store->UpdateAnalysisRun(p,id,[](auto& r){r.cancelRequested=true;if(r.status==JFMRunStatus::Queued){r.status=JFMRunStatus::Cancelled;r.finishedUtc=JFMCampaignUtcNow();}});
                if(run->jobId) (void)jobs->RequestCancel(run->jobId);
            }
            return {};
        }
        const auto project=store->GetProjectSnapshot(p);
        const auto found=std::find_if(project.campaigns.begin(),project.campaigns.end(),[&](const auto& c){return c->definition.id==request->campaignId;});
        if(found==project.campaigns.end()) return invalid("Unknown campaign_id.");
        if((*found)->definition.type==JFMCampaignType::KnownTruthClosure) return invalid("KnownTruthClosure execution requires C3.");
        const bool gpu=(*found)->definition.backend==JFMCampaignBackend::GpuFp64;
        if(!gpu && (*found)->definition.backend!=JFMCampaignBackend::CpuFp64)return invalid("Unsupported campaign backend.");
        if(gpu) {
            std::string message;
            if(!JFMGpuAvailable(&message))return invalid("Campaign GPU FP64 is unavailable: "+message);
        }
        for(const auto& cell:(*found)->cells) {
            if(!cell.input || !cell.input->characteristic.data || !cell.input->characteristic.info.prefit) return invalid("Frozen input data or prefit policy is missing; restore it before submitting.");
            if(cell.input->solverPolicy!=JFMCampaignPointPolicy || cell.input->rngContract!=JFMCampaignRngContract
                || cell.input->settings.preferGpu!=gpu || cell.input->settings.useCpuWithGpu || cell.input->settings.saveSamples)
                return invalid("Freeze a new campaign from this curve set to rerun its historical execution recipe.");
            if(gpu) {
                const auto& metadata=cell.input->characteristic.info.metadata;
                const auto validation=metadata.find(JFMCampaignGpuValidationKey);
                const auto& model=cell.input->characteristic.info.prefit->modelId;
                if(validation==metadata.end() || validation->second!=JFMCampaignGpuValidationRecord || cell.input->settings.fitMethod!="lm"
                    || (model!="SD-RsRsh" && model!="SD-RsRsh-alpha-Rsh2"))
                    return invalid("Freeze a new GPU FP64 campaign with the current matching validation record.");
            }
            if(cell.input->buildIdentity!=JFMCampaignBuildIdentity()) return invalid("Frozen plan belongs to another executable build. Create a new campaign revision; cross-build resume requires C2.");
        }
        for(const auto& id:request->cellIds)
            if(std::none_of((*found)->cells.begin(),(*found)->cells.end(),[&](const auto& c){return c.id==id;})) return invalid("Unknown cell_id: "+id);
        for(const auto& cell:(*found)->cells) {
            if(!request->cellIds.empty() && std::find(request->cellIds.begin(),request->cellIds.end(),cell.id)==request->cellIds.end()) continue;
            auto run=CreateRef<JFMRunRecord>();run->id=NewJFMCampaignId("run");run->attemptId=run->id+"/attempt-0001";
            run->workId=run->attemptId+"/0-"+std::to_string(cell.input->settings.monteCarloSamples);
            run->campaignId=request->campaignId;run->cellId=cell.id;run->input=cell.input;run->createdUtc=JFMCampaignUtcNow();
            if(!store->AppendAnalysisRun(p,run)) return invalid("Cannot create Run.");
            out.runIds.push_back(run->id);
            const auto id=jobs->Submit(CreateRef<CellJob>(store,p,run->id,pythonRoot,outputRoot));
            (void)store->UpdateAnalysisRun(p,run->id,[&](auto& r){r.jobId=id;if(!id){r.status=JFMRunStatus::Failed;r.error="Core JobSystem rejected the cell.";}});
        }
        out.campaignId=request->campaignId;
        return {};
    }
};
}
void RegisterJFMCampaignCommand(CommandRegistry& commands,Ref<JobSystem> jobs,Ref<JFMWorkspaceStore> store,Path python,Path output) {
    if(commands.HasCommand(CommandID{JFMCampaignCommandId})) return;
    const auto result=commands.Register({CommandID{JFMCampaignCommandId},"JFM Campaign","JFM","Create, queue or cancel frozen campaign cells.",{},CommandFlags::AsyncCapable},
        [jobs=std::move(jobs),store=std::move(store),python=std::move(python),output=std::move(output)](CommandContext&){return CreateUnique<CampaignCommand>(jobs,store,python,output);});
    if(!result) throw OperationException(result.Error());
}
}
