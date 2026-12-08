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
#ifdef SST_GUI_TESTS
namespace { std::mutex testHookMutex;std::function<void(const JFMRunRecord&)> runningTestHook; }
void SetJFMCampaignRunningTestHook(std::function<void(const JFMRunRecord&)> hook) {
    std::scoped_lock lock(testHookMutex);runningTestHook=std::move(hook);
}
#endif
namespace {
std::mutex campaignCommitMutex;
bool ValidCampaignBackend(const JFMRunInput& input) {
    const auto& s=input.settings;const auto& info=input.characteristic.info;
    if(s.useCpuWithGpu)return false;
    if(!s.preferGpu)return true;
    const auto record=info.metadata.find(JFMCampaignGpuValidationKey);
    return s.fitMethod=="lm" && info.prefit && (info.prefit->modelId=="SD-RsRsh" || info.prefit->modelId=="SD-RsRsh-alpha-Rsh2")
        && record!=info.metadata.end() && record->second==JFMCampaignGpuValidationRecord;
}
std::uint64_t CampaignDiskBytes(const Path& directory) {
    std::uint64_t bytes=0;
    if(std::filesystem::exists(directory.Native()))for(const auto& file:std::filesystem::recursive_directory_iterator(directory.Native()))
        if(file.is_regular_file())bytes+=file.file_size();
    return bytes;
}
class CellJob final:public IJob {
    Ref<JFMWorkspaceStore> store;
    ProjectHandle project;
    std::string runId;
    Path pythonRoot, outputRoot;
    std::uint64_t generation=0;
    bool executed=false;
    void Update(const std::function<void(JFMRunRecord&)>& fn) {
        (void)store->UpdateAnalysisRun(project,runId,[&](auto& r){
            const auto job=r.jobId,generation=r.executionGeneration;const bool cancel=r.cancelRequested;
            fn(r);r.jobId=job;r.executionGeneration=generation;r.cancelRequested=r.cancelRequested||cancel;
        });
    }
    void Stage(JobContext& context,JFMRunStatus status) {
        context.SetStage(JFMRunStatusName(status)); Update([&](auto& r){r.status=status;});
    }
public:
    CellJob(Ref<JFMWorkspaceStore> s,ProjectHandle p,std::string id,Path python,Path output)
        :store(std::move(s)),project(p),runId(std::move(id)),pythonRoot(std::move(python)),outputRoot(std::move(output)){if(auto run=store->FindAnalysisRun(project,runId))generation=run->executionGeneration;}
    ~CellJob() override {
        if(!executed)Update([&](auto& r){if(r.status==JFMRunStatus::Queued && r.executionGeneration==generation){r.status=r.cancelRequested?JFMRunStatus::Cancelled:JFMRunStatus::Interrupted;r.finishedUtc=JFMCampaignUtcNow();r.error="Execution stopped before sampling; committed chunks retained.";}});
    }
    std::string GetName() const override{return "JFM campaign cell "+runId;}
    std::string GetType() const override{return "jfm.campaign.cell";}
    LogContext GetLogContext() const override {
        const auto run=store->FindAnalysisRun(project,runId);
        return {"jfm.campaign.cell","JFM","job.lifecycle",runId,run?run->cellId:std::string{},0,0,outputRoot/Path(runId)/Path("attempt-0001")};
    }
    void Execute(JobContext& context) override {
        executed=true;
        auto run=store->FindAnalysisRun(project,runId);
        if(!run || !run->input) throw std::runtime_error("Missing frozen campaign input.");
        if(!store->BeginAnalysisRun(project,runId,generation))
            throw OperationException(MakeOperationError(ErrorCategory::Validation,"Use campaign Resume for a stopped Attempt; another executor cannot claim this Run.","JFM campaign","jfm.campaign.immutable"));
        auto cancelled=[&] {
            const auto current=store->FindAnalysisRun(project,runId);
            return context.IsCancellationRequested() || !current || current->cancelRequested;
        };
        const auto directory=outputRoot/Path(run->campaignId)/Path(runId)/Path("attempt-0001");
        Update([&](auto& r){r.checkpointDirectory=directory;});
        const std::string expectedBackend=run->input->settings.preferGpu?"cuda":"cpu";
        bool journalReady=false;
        try {
            context.ThrowIfCancellationRequested();
            // Project references are read-only; only the configured campaign root is a writer.
            const bool ownJournal=std::filesystem::is_regular_file((directory/Path("manifest.yaml")).Native());
            if(ownJournal || (!run->checkpointDirectory.Empty() && std::filesystem::is_regular_file((run->checkpointDirectory/Path("manifest.yaml")).Native()))) {
                auto recovered=*run;if(ownJournal)recovered.checkpointDirectory=directory;
                auto recovery=RecoverJFMCampaignRun(recovered);if(!recovery)throw OperationException(recovery.Error());
                journalReady=ownJournal;
                Update([&](auto& r){r.chunks=recovered.chunks;r.prefit=recovered.prefit;r.pointFit=recovered.pointFit;r.summary=recovered.summary;r.chunk=recovered.chunk;});
            }
            run=store->FindAnalysisRun(project,runId);
            auto frozen=SaveJFMCampaignRun(store->GetProjectSnapshot(project),*run,directory);
            if(!frozen)throw OperationException(frozen.Error());journalReady=true;
            Update([&](auto& r){
                for(auto& c:r.chunks)c.artifact=directory/Path("mc-"+std::to_string(c.firstSampleId)+"-"+std::to_string(c.count)+".h5");
                if(!r.chunks.empty() && r.input->output==JFMCampaignOutput::ParameterSamples)r.chunk=r.chunks.front();
            });
            run=store->FindAnalysisRun(project,runId);
            auto record=run->input->characteristic;
            JFMPrefitState prefit;
            JFMFitState point;
            Stage(context,JFMRunStatus::Prefitting);
            if(run->prefit && run->pointFit) {prefit=*run->prefit;point=*run->pointFit;}
            else {
                if(record.info.prefit && record.info.prefit->status=="completed")prefit=*record.info.prefit;
                else {
                    auto prepared=JFMPythonPrefitBridge(pythonRoot).Run(record);
                    if(!prepared)throw OperationException(prepared.Error());
                    prefit=std::move(prepared->state);prefit.status="completed";
                    prefit.manualLowerVoltage=record.info.prefit->manualLowerVoltage;
                    prefit.manualUpperVoltage=record.info.prefit->manualUpperVoltage;
                }
                context.ThrowIfCancellationRequested();record.info.prefit=prefit;
                Ref<const JFMRunRecord> reused;
                for(const auto& candidate:store->GetProjectSnapshot(project).analysisRuns)
                    if(candidate->id!=runId && candidate->input && candidate->pointFit && candidate->prefit
                        && *candidate->prefit==prefit && candidate->pointFit->accepted && JFMSamePointInput(*run->input,*candidate->input)) {reused=candidate;break;}
                if(reused) {
                    prefit=*reused->prefit;point=*reused->pointFit;
                    Update([&](auto& r){r.reusedPointRunId=reused->id;r.prefit=reused->prefit;r.pointFit=reused->pointFit;});
                } else {
                    Stage(context,JFMRunStatus::Fitting);
                    auto fitted=RunJFMSimplexFit(record,run->input->settings,false,&context);if(!fitted)throw OperationException(fitted.Error());
                    point=std::move(fitted->state);
                    if(!point.accepted)throw std::runtime_error("Point fit did not produce an accepted endpoint.");
                    Update([&](auto& r){r.prefit=CreateRef<const JFMPrefitState>(prefit);r.pointFit=CreateRef<const JFMFitState>(point);});
                }
            }
            if(point.backend!=expectedBackend)
                throw std::runtime_error("Campaign point fit backend differs from the frozen backend; CPU fallback is not a GPU campaign result.");
            record.info.prefit=prefit;
            run=store->FindAnalysisRun(project,runId);
            // Only exact populations are reused; N, seed, build and execution identity must all match.
            if(run->chunks.empty() && run->input->output==JFMCampaignOutput::ParameterSamples) {
                for(const auto& candidate:store->GetProjectSnapshot(project).analysisRuns) {
                    if(candidate->id==runId || candidate->status!=JFMRunStatus::Completed || !candidate->input || !candidate->prefit || !candidate->pointFit
                        || candidate->campaignId!=run->campaignId || candidate->cacheGeneration!=run->cacheGeneration || candidate->summary.backend!=expectedBackend
                        || *candidate->prefit!=prefit || candidate->pointFit->parameters!=point.parameters || candidate->pointFit->backend!=point.backend
                        || !JFMSamePopulationInput(*run->input,*candidate->input))continue;
                    bool valid=true;std::uint64_t next=0;
                    const auto chunks=candidate->chunks.empty()?std::vector<JFMChunkRecord>{candidate->chunk}:candidate->chunks;
                    for(const auto& c:chunks){auto loaded=ReadJFMCampaignChunk(c);if(!loaded || c.firstSampleId!=next || c.backend!=expectedBackend){valid=false;break;}next+=c.count;}
                    if(!valid || next!=run->input->settings.monteCarloSamples)continue;
                    std::scoped_lock commitLock(campaignCommitMutex);
                    const auto used=CampaignDiskBytes(directory.parent_path().parent_path());
                    std::uint64_t additional=0;
                    for(const auto& c:chunks) {
                        const auto target=directory/Path("mc-"+std::to_string(c.firstSampleId)+"-"+std::to_string(c.count)+".h5");
                        const auto existing=std::filesystem::is_regular_file(target.Native())?std::filesystem::file_size(target.Native()):0;
                        const auto size=std::filesystem::file_size(c.artifact.Native());
                        if(size>existing)additional+=size-existing;
                    }
                    if(used>=run->diskBudgetBytes || additional>run->diskBudgetBytes-used)
                        throw std::runtime_error("Campaign disk budget exhausted while linking cached chunks; history retained.");
                    auto cached=*run;cached.chunks=chunks;cached.chunk=chunks.front();cached.summary=candidate->summary;
                    cached.durable=cached.attempted=static_cast<int>(next);cached.reusedPopulationRunId=candidate->id;
                    cached.status=JFMRunStatus::Completed;cached.finishedUtc=JFMCampaignUtcNow();cached.summary.sampleStorageId=runId;
                    auto saved=SaveJFMCampaignRun(store->GetProjectSnapshot(project),cached,directory);if(!saved)throw OperationException(saved.Error());
                    Update([&](auto& r){r=std::move(cached);});context.SetProgress(1,1);return;
                }
            }
            // shortcut: corruption discards the later suffix, use sparse coverage when repair cost warrants it.
            auto recovered=*run;recovered.chunks.clear();recovered.durable=recovered.attempted=recovered.running=0;
            recovered.summary.sampleCount=recovered.summary.acceptedCount=recovered.summary.convergedCount=0;
            recovered.summary.totalMilliseconds=0;recovered.chunk={};
            for(const auto& c:run->chunks) {
                if(c.backend!=expectedBackend || c.firstSampleId!=static_cast<std::uint64_t>(recovered.durable) || c.count>static_cast<std::uint64_t>(run->input->settings.monteCarloSamples-recovered.durable))break;
                auto loaded=ReadJFMCampaignChunk(c);if(!loaded)break;
                recovered.chunks.push_back(c);recovered.durable+=static_cast<int>(c.count);
                for(const auto& sample:loaded->samples){recovered.summary.acceptedCount+=sample.accepted;recovered.summary.convergedCount+=sample.solverConverged;}
            }
            if(recovered.chunks.size()==run->chunks.size())recovered.summary.totalMilliseconds=run->summary.totalMilliseconds;
            recovered.attempted=recovered.durable;recovered.summary.sampleCount=recovered.durable;
            if(recovered.durable)recovered.summary.backend=expectedBackend;
            if(!recovered.chunks.empty() && recovered.input->output==JFMCampaignOutput::ParameterSamples)recovered.chunk=recovered.chunks.front();
            recovered.status=JFMRunStatus::Sampling;
            auto saved=SaveJFMCampaignRun(store->GetProjectSnapshot(project),recovered,directory);if(!saved)throw OperationException(saved.Error());
            Update([&](auto& r){r=std::move(recovered);});
            while(true) {
                run=store->FindAnalysisRun(project,runId);
                if(cancelled())throw JobCancelledException("Campaign cancelled; committed chunks retained.");
                if(run->durable==run->input->settings.monteCarloSamples)break;
                const int first=run->durable,count=std::min(run->chunkSize,run->input->settings.monteCarloSamples-first);
                Stage(context,JFMRunStatus::Sampling);Update([&](auto& r){r.running=count;});
#ifdef SST_GUI_TESTS
                std::function<void(const JFMRunRecord&)> hook;
                {std::scoped_lock lock(testHookMutex);hook=runningTestHook;}
                if(hook)hook(*store->FindAnalysisRun(project,runId));
#endif
                JobContext work([&](float done,float total){
                    const int sampled=total>0?static_cast<int>(count*done/total):0;
                    context.SetProgress(float(first+sampled),float(run->input->settings.monteCarloSamples)+1);
                    Update([&](auto& r){r.attempted=first+sampled;});
                },{}, {},[&](JobLogLevel,const std::string& message){context.LogInfo(message);},cancelled,
                    [&](const Ref<IJob>& job,JobPriority p){return context.SubmitJob(job,p);},
                    [&](JobId id){return context.WaitForJob(id);},context.GetWorkerCount(),context.GetStopToken());
                auto mc=RunJFMMonteCarloChunk(record,prefit,point,run->input->settings,first,count,&work);
                if(!mc)throw OperationException(mc.Error());work.ThrowIfCancellationRequested();
                if(mc->state.backend!=expectedBackend || std::any_of(mc->result.samples.begin(),mc->result.samples.end(),[&](const auto& s){return s.usedGpu!=run->input->settings.preferGpu;}))
                    throw std::runtime_error("Campaign chunk did not complete entirely on its frozen backend; CPU fallback is not a GPU campaign result.");
                Stage(context,JFMRunStatus::Saving);
                std::scoped_lock commitLock(campaignCommitMutex);
                const auto campaignDirectory=directory.parent_path().parent_path();
                if(CampaignDiskBytes(campaignDirectory)>=run->diskBudgetBytes)throw std::runtime_error("Campaign disk budget exhausted; increase the budget in a new plan or purge unreferenced cache.");
                const auto file=directory/Path("mc-"+std::to_string(first)+"-"+std::to_string(count)+".h5");
                saved=SaveJFMMonteCarloHdf5(file,mc->result,[&]{work.ThrowIfCancellationRequested();});if(!saved)throw OperationException(saved.Error());
                if(CampaignDiskBytes(campaignDirectory)>run->diskBudgetBytes) {
                    std::filesystem::remove(file.Native());throw std::runtime_error("Chunk exceeds campaign disk budget; committed chunks retained.");
                }
                auto committed=*store->FindAnalysisRun(project,runId);
                JFMChunkRecord chunk{run->attemptId+"/"+std::to_string(first)+"-"+std::to_string(count),static_cast<std::uint64_t>(first),static_cast<std::uint64_t>(count),file,true,mc->state.backend,JFMCampaignArtifactHash(file)};
                const auto accepted=committed.summary.acceptedCount,converged=committed.summary.convergedCount;
                const auto milliseconds=committed.summary.totalMilliseconds;
                committed.chunks.push_back(chunk);committed.summary=mc->state;
                committed.summary.sampleCount=committed.durable=committed.attempted=first+count;
                committed.summary.acceptedCount+=accepted;committed.summary.convergedCount+=converged;committed.summary.totalMilliseconds+=milliseconds;
                committed.summary.sampleSaveStatus="saved";committed.summary.sampleStorageId=runId;committed.summary.outputPath=directory;
                committed.running=0;committed.workId=chunk.workId;
                if(committed.input->output==JFMCampaignOutput::ParameterSamples)committed.chunk=committed.chunks.front();
                // The manifest is the commit point. Never publish durable progress before this atomic replacement.
                saved=SaveJFMCampaignRun(store->GetProjectSnapshot(project),committed,directory);if(!saved)throw OperationException(saved.Error());
                Update([&](auto& r){r=std::move(committed);});
                context.SetProgress(float(first+count),float(run->input->settings.monteCarloSamples)+1);
            }
            auto completed=*store->FindAnalysisRun(project,runId);completed.status=JFMRunStatus::Completed;completed.finishedUtc=JFMCampaignUtcNow();completed.running=0;
            std::vector<JFMChunkRecord> disposable;
            if(completed.input->output==JFMCampaignOutput::SummaryOnly) {
                completed.summary.sampleSaveStatus="summary_only";disposable=std::move(completed.chunks);
            }
            saved=SaveJFMCampaignRun(store->GetProjectSnapshot(project),completed,directory);if(!saved)throw OperationException(saved.Error());
            Update([&](auto& r){r=std::move(completed);});
            // SummaryOnly discards parameter artifacts only after its completed summary is durable.
            for(const auto& chunk:disposable) {
                std::error_code error;std::filesystem::remove(chunk.artifact.Native(),error);
                if(error)context.LogWarning("Purge unreferenced SummaryOnly chunk: "+error.message());
            }
            context.SetProgress(1,1);
        } catch(const std::exception& e) {
            const bool stopped=cancelled();
            if(auto current=store->FindAnalysisRun(project,runId)) {
                auto failed=*current;failed.status=stopped?(current->cancelRequested?JFMRunStatus::Cancelled:JFMRunStatus::Interrupted):JFMRunStatus::Failed;
                failed.error=e.what();failed.finishedUtc=JFMCampaignUtcNow();failed.running=0;
                failed.summary.sampleSaveError=e.what();failed.summary.sampleSaveStatus=stopped?"cancelled":"failed";
                if(journalReady)(void)SaveJFMCampaignRun(store->GetProjectSnapshot(project),failed,failed.checkpointDirectory);
                Update([&](auto& r){r=std::move(failed);});
            }
            if(stopped)throw JobCancelledException(e.what());throw;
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
                if(const auto stopped=store->FindAnalysisRun(p,id);stopped && stopped->status==JFMRunStatus::Cancelled && !stopped->checkpointDirectory.Empty()) {
                    const auto saved=SaveJFMCampaignRun(store->GetProjectSnapshot(p),*stopped,stopped->checkpointDirectory);
                    if(!saved)return saved.Error();
                }
            }
            return {};
        }
        if(request->operation==JFMCampaignOperation::Resume) {
            auto ids=request->runIds;
            if(ids.empty()) {
                auto recovered=store->GetProjectSnapshot(p);auto recovery=RecoverJFMCampaignHistory(recovered,outputRoot);
                if(!recovery)return recovery.Error();
                for(const auto& run:recovered.analysisRuns) {
                    if(!store->FindAnalysisRun(p,run->id))(void)store->AppendAnalysisRun(p,run);
                    if(run->status==JFMRunStatus::Interrupted && run->input && run->input->solverPolicy==JFMCampaignPointPolicy)ids.push_back(run->id);
                }
            }
            const auto resumeProject=store->GetProjectSnapshot(p);
            for(const auto& id:ids) {
                const auto run=store->FindAnalysisRun(p,id);
                if(!run || !run->input
                    || !std::any_of(resumeProject.campaigns.begin(),resumeProject.campaigns.end(),[&](const auto& c){
                        return c->definition.id==run->campaignId && c->definition.type!=JFMCampaignType::KnownTruthClosure
                            && c->definition.backend==(run->input->settings.preferGpu?JFMCampaignBackend::GpuFp64:JFMCampaignBackend::CpuFp64);}) || run->input->buildIdentity!=JFMCampaignBuildIdentity()
                    || run->input->solverPolicy!=JFMCampaignPointPolicy || run->input->rngContract!=JFMCampaignRngContract
                    || !ValidCampaignBackend(*run->input) || run->input->settings.saveSamples || !run->input->characteristic.data
                    || (run->status!=JFMRunStatus::Interrupted && run->status!=JFMRunStatus::Cancelled && run->status!=JFMRunStatus::Failed))
                    return invalid("Resume requires a stopped FP64 Attempt with matching frozen backend/input/build/RNG/solver identity.");
                if(run->input->settings.preferGpu) {
                    std::string message;
                    if(!JFMGpuAvailable(&message))return invalid("Campaign GPU FP64 is unavailable: "+message);
                }
            }
            for(const auto& id:ids) {
                if(!store->ResumeAnalysisRun(p,id))return invalid("Attempt is already running.");
                const auto job=jobs->Submit(CreateRef<CellJob>(store,p,id,pythonRoot,outputRoot));
                (void)store->UpdateAnalysisRun(p,id,[&](auto& r){r.jobId=job;if(!job){r.status=JFMRunStatus::Failed;r.error="Core JobSystem rejected resume.";}});
                out.runIds.push_back(id);
            }
            return {};
        }
        const auto project=store->GetProjectSnapshot(p);
        const auto found=std::find_if(project.campaigns.begin(),project.campaigns.end(),[&](const auto& c){return c->definition.id==request->campaignId;});
        if(found==project.campaigns.end()) return invalid("Unknown campaign_id.");
        if(request->operation==JFMCampaignOperation::PurgeCache) {
            for(const auto& run:project.analysisRuns)if(run->campaignId==request->campaignId && !JFMRunFinished(run->status))
                return invalid("Stop this campaign before purging its cache.");
            auto purged=PurgeJFMCampaignCacheFiles(project,request->campaignId);if(!purged)return purged.Error();
            if(!store->PurgeCampaignCache(p,request->campaignId))return invalid("Cannot purge campaign cache.");
            out.campaignId=request->campaignId;return {};
        }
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
                || cell.input->settings.preferGpu!=gpu || !ValidCampaignBackend(*cell.input) || cell.input->settings.saveSamples)
                return invalid("Freeze a new FP64 campaign from this curve set with a validated backend to rerun its historical execution recipe.");
            if(cell.input->buildIdentity!=JFMCampaignBuildIdentity()) return invalid("Frozen plan belongs to another executable build. Create a new campaign revision; exact resume cannot cross builds.");
        }
        for(const auto& id:request->cellIds)
            if(std::none_of((*found)->cells.begin(),(*found)->cells.end(),[&](const auto& c){return c.id==id;})) return invalid("Unknown cell_id: "+id);
        for(const auto& cell:(*found)->cells) {
            if(!request->cellIds.empty() && std::find(request->cellIds.begin(),request->cellIds.end(),cell.id)==request->cellIds.end()) continue;
            auto run=CreateRef<JFMRunRecord>();run->id=NewJFMCampaignId("run");run->attemptId=run->id+"/attempt-0001";
            run->workId=run->attemptId+"/0-"+std::to_string(cell.input->settings.monteCarloSamples);
            run->chunkSize=(*found)->definition.chunkSize;run->diskBudgetBytes=(*found)->definition.diskBudgetBytes;
            run->cacheGeneration=(*found)->definition.cacheGeneration;
            run->checkpointDirectory=outputRoot/Path(request->campaignId)/Path(run->id)/Path("attempt-0001");
            run->campaignId=request->campaignId;run->cellId=cell.id;run->input=cell.input;run->createdUtc=JFMCampaignUtcNow();
            const auto journal=SaveJFMCampaignRun(project,*run,run->checkpointDirectory);
            if(!journal){run->status=JFMRunStatus::Failed;run->error=journal.Error().technicalDetails;}
            if(!store->AppendAnalysisRun(p,run)) return invalid("Cannot create Run.");
            out.runIds.push_back(run->id);
            if(run->status==JFMRunStatus::Failed)continue;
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
Result<void> ResumeInterruptedJFMCampaignRuns(CommandRegistry& commands,Ref<JFMWorkspaceStore> store,ProjectHandle project) {
    if(!store || store->GetProjectSnapshot(project).campaigns.empty())return {};
    JFMCampaignRequest request;request.project=project;request.operation=JFMCampaignOperation::Resume;
    CommandContext context;context.Set("request",std::move(request));context.Set("response",CreateRef<JFMCampaignResponse>());
    auto result=commands.Execute(CommandID{JFMCampaignCommandId},std::move(context));
    if(!result)return result.Error();
    return {};
}
}
