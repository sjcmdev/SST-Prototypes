#include <gtest/gtest.h>
#include <yaml-cpp/yaml.h>
#include "Analysis/JFMCampaign.hpp"
#include "Analysis/JFMFitEngine.hpp"
#include "IO/JFMCampaignJobs.hpp"
#include "IO/JFMFitJobs.hpp"
#include <cmath>
#include <bit>
#include "IO/JFMProjectBundleSerializer.hpp"
#include "IO/JFMProjectYamlSerializer.hpp"
#include "IO/JFMProjectJobs.hpp"
#include "IO/JFMMonteCarloStorage.hpp"
#include "IO/JFMPythonBindings.hpp"
#include "Core/Commands/CommandRegistry.hpp"
#include "Core/Diagnostics/OperationOutcome.hpp"
#include "Core/EventSystem/BusEventSystem/EventBus.hpp"
#include "Events/JFMEvents.hpp"
#include "Core/JobSystem/JobSystem.hpp"
#include "Core/JobSystem/JobContext.hpp"
#include <chrono>
#include <thread>
#include <filesystem>
#include <fstream>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "Core/IO/TextFileIO.hpp"
#include <sst/hdf5/storage.hpp>

namespace SST::Prototypes::JFM {
namespace {
struct InvalidGpuChunkPlan {
    std::string previous;
    InvalidGpuChunkPlan() {if(const auto* value=std::getenv("JFM_GPU_MC_CHUNK_SIZE"))previous=value;_putenv_s("JFM_GPU_MC_CHUNK_SIZE","0");}
    ~InvalidGpuChunkPlan() {_putenv_s("JFM_GPU_MC_CHUNK_SIZE",previous.c_str());}
};
JFMCharacteristicRecord Curve() {
    JFMCharacteristicRecord c;c.info.id=1;c.info.name="campaign fixture";c.info.temperatureK=300;
    c.info.columns={{"Voltage","V","voltage"},{"Current","A","current"}};
    JFMPrefitState pre;pre.modelId="SD-RsRsh";pre.status="completed";pre.fitRange={0,24,.02,.65,"manual"};
    std::unordered_map<std::string,double> parameters{{"I0",1e-10},{"A",1.5},{"Rs",2},{"Rsh",1e6}};
    for(const auto& [name,value]:parameters)pre.parameters[name]={value,{},"manual",{}};
    c.info.prefit=pre;auto data=CreateRef<JFMCharacteristicData>();
    for(int i=0;i<24;++i){const double v=.02+.63*i/23;data->voltage.push_back(v);data->current.push_back(EvaluateJFMCurrent(pre.modelId,v,300,parameters));}
    c.data=std::move(data);return c;
}
JFMCampaignDefinition Definition() {
    JFMCampaignDefinition d;d.name="test matrix";d.curves={1};d.models={{"SD-RsRsh",{}}};d.noisePercent={1};d.sampleCounts={8};d.seeds={42,43};
    d.settings.fitMaxIterations=30;d.settings.monteCarloMaxIterations=30;d.settings.objectiveMode="signed_sigma";d.settings.monteCarloStartPerturbationPercent=0;
    return d;
}
struct Harness {
    Ref<JFMWorkspaceStore> store=CreateRef<JFMWorkspaceStore>();
    Ref<CommandRegistry> commands=CreateRef<CommandRegistry>();
    Ref<JobSystem> jobs=CreateRef<JobSystem>(Ref<EventBus>{},2);
    ProjectHandle project=store->CreateTransientProject("campaign tests");
    Path root=Path::FromResolved(std::filesystem::temp_directory_path()/NewJFMCampaignId("jfm-campaign-test"));
    Harness(Path output={}){if(!output.Empty())root=std::move(output);auto ids=store->AddCharacteristicRecords(project,{Curve()});EXPECT_EQ(ids.size(),1);RegisterJFMCampaignCommand(*commands,jobs,store,{},root);}
    Ref<JFMCampaignResponse> Call(JFMCampaignRequest request) {
        request.project=project;auto out=CreateRef<JFMCampaignResponse>();CommandContext context;
        context.Set("request",std::move(request));context.Set("response",out);auto result=commands->Execute(CommandID{JFMCampaignCommandId},std::move(context));
        EXPECT_TRUE(result)<<(result?"":result.Error().technicalDetails);return out;
    }
    Ref<const JFMCampaign> Create(JFMCampaignDefinition d=Definition()){JFMCampaignRequest r;r.definition=std::move(d);return Call(std::move(r))->plan;}
    std::vector<std::string> Submit(const JFMCampaign& c,std::vector<std::string> cells={}){
        JFMCampaignRequest r;r.operation=JFMCampaignOperation::Submit;r.campaignId=c.definition.id;r.cellIds=std::move(cells);return Call(std::move(r))->runIds;
    }
    void Resume(const std::vector<std::string>& ids) {JFMCampaignRequest r;r.operation=JFMCampaignOperation::Resume;r.runIds=ids;Call(std::move(r));}
    bool Wait(const std::string& id) {
        const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(30);
        while(std::chrono::steady_clock::now()<until){if(auto r=store->FindAnalysisRun(project,id);r && JFMRunFinished(r->status))return true;std::this_thread::sleep_for(std::chrono::milliseconds(2));}return false;
    }
    ~Harness(){jobs->Shutdown(true);}
};
}
TEST(JFMCampaignTests, RunContentHashVerifiesExactArtifactAndSharesImmutableSamples) {
    Harness h;std::filesystem::create_directories(h.root.Native());
    const auto text=h.root/Path("hash.txt");{std::ofstream out(text.Native(),std::ios::binary);out<<"abc";}
    EXPECT_EQ(JFMCampaignArtifactHash(text),"sha256:ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    auto campaign=h.Create();ASSERT_TRUE(campaign);auto ids=h.Submit(*campaign);for(const auto& id:ids)ASSERT_TRUE(h.Wait(id));
    const auto a=h.store->FindAnalysisRun(h.project,ids[0]),b=h.store->FindAnalysisRun(h.project,ids[1]);
    ASSERT_TRUE(a->chunk.committed);EXPECT_EQ(a->chunk.contentHash,JFMCampaignArtifactHash(a->chunk.artifact));
    const auto manifest=JFMProjectYamlSerializer::Serialize(h.store->GetProjectSnapshot(h.project));ASSERT_TRUE(manifest);
    const auto restored=JFMProjectYamlSerializer::Deserialize(*manifest);ASSERT_TRUE(restored);
    EXPECT_EQ(restored->analysisRuns.front()->chunk.contentHash,a->chunk.contentHash);
    auto first=ReadJFMCampaignSamples(*a),second=ReadJFMCampaignSamples(*a);ASSERT_TRUE(first);ASSERT_TRUE(second);
    EXPECT_EQ(*first,*second);EXPECT_FALSE(ReadJFMCampaignSamples(*a,b->chunk.artifact));
    const auto located=h.root/Path("located.h5");std::filesystem::copy_file(a->chunk.artifact.Native(),located.Native());
    std::filesystem::remove(a->chunk.artifact.Native());
    EXPECT_FALSE(ReadJFMCampaignSamples(*a));auto recovered=ReadJFMCampaignSamples(*a,located);ASSERT_TRUE(recovered);EXPECT_EQ(*recovered,*first);
    auto unverified=*a;unverified.chunk.contentHash.clear();EXPECT_FALSE(ReadJFMCampaignSamples(unverified,located));
    {std::ofstream out(located.Native(),std::ios::binary|std::ios::app);out<<"changed";}
    EXPECT_FALSE(ReadJFMCampaignSamples(*a,located));
}
TEST(JFMCampaignTests, MatrixFreezesInputsAndRejectsUnsupportedPlans) {
    auto c=Curve();c.info.prefit->manualLowerVoltage=.02;c.info.prefit->manualUpperVoltage=.65;
    auto d=Definition();d.models.push_back({"SD-Rs",{}});d.noisePercent={1,2};d.sampleCounts={4,8};
    auto plan=PlanJFMCampaign(d,{c});ASSERT_TRUE(plan);EXPECT_EQ(plan->cells.size(),16);
    EXPECT_EQ(plan->cells[8].input->characteristic.info.prefit->manualLowerVoltage,.02);
    EXPECT_EQ(plan->cells[8].input->characteristic.info.prefit->manualUpperVoltage,.65);
    EXPECT_EQ(plan->cells[8].input->characteristic.info.prefit->status,"not_started");
    EXPECT_EQ(plan->cells[0].input->characteristic.data,plan->cells[15].input->characteristic.data);
    auto original=std::const_pointer_cast<JFMCharacteristicData>(c.data);original->current[0]=999;
    EXPECT_NE(plan->cells[0].input->characteristic.data->current[0],999);
    d.type=JFMCampaignType::KnownTruthClosure;EXPECT_FALSE(PlanJFMCampaign(d,{c}));d.type=JFMCampaignType::MeasurementBootstrap;
    d.backend=JFMCampaignBackend::GpuFp64;EXPECT_FALSE(PlanJFMCampaign(d,{c}));d.backend=JFMCampaignBackend::CpuFp64;
    d.sampleCounts={INT32_MAX};EXPECT_FALSE(PlanJFMCampaign(d,{c}));d.sampleCounts={1};d.noisePercent={NAN};EXPECT_FALSE(PlanJFMCampaign(d,{c}));
}
TEST(JFMCampaignTests, FullPointKeyIncludesScientificInputsAndExcludesOnlyMcPopulation) {
    auto plan=PlanJFMCampaign(Definition(),{Curve()});ASSERT_TRUE(plan);
    const auto& a=*plan->cells.front().input;auto b=a;
    b.settings.monteCarloSamples*=2;b.settings.monteCarloSeed++;EXPECT_TRUE(JFMSamePointInput(a,b));
    b=a;b.settings.monteCarloNoisePercent=2;EXPECT_FALSE(JFMSamePointInput(a,b));
    b=a;b.settings.parameters["Rs"]={0,10,false};EXPECT_FALSE(JFMSamePointInput(a,b));
    b=a;b.settings.objectiveMode="auto";EXPECT_FALSE(JFMSamePointInput(a,b));
    b=a;b.settings.fitMaxIterations++;EXPECT_FALSE(JFMSamePointInput(a,b));
    b=a;b.characteristic.info.temperatureK=301;EXPECT_FALSE(JFMSamePointInput(a,b));
    b=a;b.characteristic.info.prefit->fitRange.upperVoltage=.5;EXPECT_FALSE(JFMSamePointInput(a,b));
    b=a;b.characteristic.info.prefit->parameters["A"].value=2;EXPECT_FALSE(JFMSamePointInput(a,b));
    b=a;b.characteristic.info.columns.back().unit="mA";EXPECT_FALSE(JFMSamePointInput(a,b));
    b=a;b.rngContract="old";EXPECT_FALSE(JFMSamePointInput(a,b));
    b=a;b.buildIdentity="other";EXPECT_FALSE(JFMSamePointInput(a,b));
    b=a;b.modelRevision="other";EXPECT_FALSE(JFMSamePointInput(a,b));
    b=a;auto data=CreateRef<JFMCharacteristicData>(*a.characteristic.data);data->current[0]*=2;b.characteristic.data=data;EXPECT_FALSE(JFMSamePointInput(a,b));
}
TEST(JFMCampaignTests, SameCurveCellsNeverMergeAndCompletedRunIsImmutable) {
    Harness h;auto d=Definition();d.noisePercent={1,2};d.seeds={42};auto c=h.Create(d);ASSERT_TRUE(c);
    const auto ids=h.Submit(*c);ASSERT_EQ(ids.size(),2);EXPECT_NE(ids[0],ids[1]);
    for(const auto& id:ids){ASSERT_TRUE(h.Wait(id));auto r=h.store->FindAnalysisRun(h.project,id);ASSERT_TRUE(r);EXPECT_EQ(r->status,JFMRunStatus::Completed)<<r->error;EXPECT_EQ(r->durable,8);EXPECT_TRUE(r->chunk.committed);EXPECT_TRUE(r->reusedPointRunId.empty());}
    const auto before=h.store->FindAnalysisRun(h.project,ids[0]);
    EXPECT_FALSE(h.store->UpdateAnalysisRun(h.project,ids[0],[](auto& r){r.error="overwrite";}));
    const auto more=h.Submit(*c,{c->cells[0].id});ASSERT_EQ(more.size(),1);ASSERT_TRUE(h.Wait(more[0]));
    EXPECT_EQ(h.store->FindAnalysisRun(h.project,ids[0]),before);EXPECT_NE(more[0],ids[0]);
    EXPECT_EQ(h.store->GetProjectSnapshot(h.project).analysisRuns.size(),3);
}
TEST(JFMCampaignTests, UndoWorkingEditsCannotEraseComputationHistory) {
    Harness h;auto before=h.store->CaptureProjectState(h.project);ASSERT_TRUE(before);
    auto campaign=h.Create();ASSERT_TRUE(campaign);auto ids=h.Submit(*campaign);for(const auto& id:ids)ASSERT_TRUE(h.Wait(id));
    const auto run=h.store->FindAnalysisRun(h.project,ids[0]);
    ASSERT_TRUE(h.store->RestoreProjectState(h.project,std::move(*before)));
    EXPECT_EQ(h.store->FindAnalysisRun(h.project,ids[0]),run);EXPECT_EQ(h.store->GetProjectSnapshot(h.project).campaigns.size(),1);
    EXPECT_TRUE(h.store->IsDirty(h.project));
}
TEST(JFMCampaignTests, SummaryOnlyIsExplicitAndRetainsNoPopulation) {
    Harness h;auto d=Definition();d.output=JFMCampaignOutput::SummaryOnly;d.seeds={42};auto c=h.Create(d);ASSERT_TRUE(c);
    auto ids=h.Submit(*c);ASSERT_TRUE(h.Wait(ids[0]));auto run=h.store->FindAnalysisRun(h.project,ids[0]);
    ASSERT_EQ(run->status,JFMRunStatus::Completed)<<run->error;EXPECT_FALSE(run->result);EXPECT_FALSE(run->chunk.committed);
    EXPECT_EQ(run->summary.sampleCount,8);EXPECT_EQ(run->summary.sampleSaveStatus,"summary_only");EXPECT_TRUE(run->chunks.empty());
    EXPECT_TRUE(std::filesystem::is_regular_file((run->checkpointDirectory/Path("manifest.yaml")).Native()));
}
TEST(JFMCampaignTests, InteractiveLatestKeepsPreviousRunAndSharedSamples) {
    Harness h;auto bus=CreateRef<EventBus>();
    const JFMCharacteristicRef ref{h.project,1};
    auto applied=bus->Subscribe<MonteCarloCompleted>([&](const auto& event){(void)h.store->ApplyMonteCarloResult(event.ref,event.generation,event.state,event.result);});
    auto saved=bus->Subscribe<MonteCarloSamplesSaved>([&](const auto& event){(void)h.store->FinishMonteCarloSave(event.ref,event.generation,event.path,event.status,event.error);});
    const auto record=*h.store->FindCharacteristicRecord(ref);auto settings=Definition().settings;
    settings.preferGpu=false;settings.useCpuWithGpu=false;settings.monteCarloSamples=8;settings.saveSamples=true;
    auto fit=RunJFMSimplexFit(record,settings);ASSERT_TRUE(fit);
    ASSERT_TRUE(h.store->ApplyFitResult(ref,h.store->BeginFit(ref),fit->state,fit->curve));
    Ref<const JFMRunRecord> previous;
    for(int repeat=0;repeat<2;++repeat) {
        settings.saveSamples=repeat==0;
        auto queue=CreateRef<JFMMonteCarloWorkQueue>();
        const auto generation=h.store->BeginMonteCarlo(ref);ASSERT_NE(generation,0);
        ASSERT_TRUE(queue->Enqueue({{ref,generation,record,*record.info.prefit,fit->state,settings,h.root}}));
        auto job=h.jobs->Submit(CreateRef<JFMMonteCarloJob>(bus,h.store,queue));ASSERT_NE(job,0);
        const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(30);Ref<const JFMRunRecord> archived;
        do {bus->ProcessQueue();const auto p=h.store->GetProjectSnapshot(h.project);
            if(p.analysisRuns.size()==static_cast<std::size_t>(repeat+1)){archived=p.analysisRuns.back();if(JFMRunFinished(archived->status))break;}
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }while(std::chrono::steady_clock::now()<until);
        ASSERT_TRUE(archived);ASSERT_EQ(archived->status,JFMRunStatus::Completed)<<archived->error;
        EXPECT_EQ(archived->durable,8);EXPECT_FALSE(archived->result);EXPECT_TRUE(h.store->GetMonteCarloResult(ref));
        EXPECT_EQ(archived->input->output,JFMCampaignOutput::ParameterSamples);
        EXPECT_EQ(h.store->GetMonteCarloState(ref)->sampleSaveStatus,settings.saveSamples?"saved":"not_requested");
        if(previous)EXPECT_EQ(h.store->FindAnalysisRun(h.project,previous->id),previous);
        previous=archived;
    }
    EXPECT_EQ(h.store->GetProjectSnapshot(h.project).analysisRuns.size(),2);
    auto oldSamples=ReadJFMMonteCarloHdf5(previous->chunk.artifact);ASSERT_TRUE(oldSamples);
    JFMMonteCarloSaveJob overwrite(bus,ref,0,previous->summary.outputPath,CreateRef<const JFMMonteCarloResult>(std::move(*oldSamples)),false,0,h.store,previous->id);
    JobContext overwriteContext({}, {}, {}, {}, []{return false;});
    EXPECT_THROW(overwrite.Execute(overwriteContext),OperationException);
    JFMCampaignRequest historical;historical.operation=JFMCampaignOperation::Submit;historical.project=h.project;
    historical.campaignId=previous->campaignId;
    CommandContext historicalContext;historicalContext.Set("request",historical);
    historicalContext.Set("response",CreateRef<JFMCampaignResponse>());
    EXPECT_FALSE(h.commands->Execute(CommandID{JFMCampaignCommandId},std::move(historicalContext)));
    auto definition=Definition();definition.seeds={42};auto campaign=h.Create(definition);ASSERT_TRUE(campaign);
    auto ids=h.Submit(*campaign);ASSERT_TRUE(h.Wait(ids[0]));
    auto fresh=h.store->FindAnalysisRun(h.project,ids[0]);ASSERT_EQ(fresh->status,JFMRunStatus::Completed)<<fresh->error;
    EXPECT_TRUE(fresh->reusedPointRunId.empty());
}
TEST(JFMCampaignTests, MatchingKeyReusesPointFitWithProducerLink) {
    Harness h;const auto c=h.Create();ASSERT_TRUE(c);
    const auto first=h.Submit(*c,{c->cells[0].id});ASSERT_EQ(first.size(),1);ASSERT_TRUE(h.Wait(first[0]));
    const auto second=h.Submit(*c,{c->cells[1].id});ASSERT_EQ(second.size(),1);ASSERT_TRUE(h.Wait(second[0]));
    const auto r=h.store->FindAnalysisRun(h.project,second[0]);ASSERT_EQ(r->status,JFMRunStatus::Completed)<<r->error;
    EXPECT_EQ(r->reusedPointRunId,first[0]);EXPECT_EQ(r->pointFit,h.store->FindAnalysisRun(h.project,first[0])->pointFit);
}
TEST(JFMCampaignTests, CancelQueuedCellLeavesSiblingAndHistory) {
    Harness h;ASSERT_TRUE(h.jobs->PauseAllJobs());const auto c=h.Create();ASSERT_TRUE(c);
    const auto ids=h.Submit(*c);ASSERT_EQ(ids.size(),2);
    JFMCampaignRequest cancel;cancel.operation=JFMCampaignOperation::Cancel;cancel.runIds={ids[0]};h.Call(cancel);
    auto stopped=h.store->FindAnalysisRun(h.project,ids[0]);EXPECT_EQ(stopped->status,JFMRunStatus::Cancelled);EXPECT_EQ(stopped->attempted,0);
    ASSERT_TRUE(h.jobs->Resume(stopped->jobId));
    ASSERT_TRUE(h.jobs->ResumeAllJobs());ASSERT_TRUE(h.Wait(ids[1]));
    EXPECT_EQ(h.store->FindAnalysisRun(h.project,ids[1])->status,JFMRunStatus::Completed);
    EXPECT_EQ(h.store->FindAnalysisRun(h.project,ids[0]),stopped);
}
TEST(JFMCampaignTests, CancelActiveCellKeepsItsOwnIdentityAndPartialCount) {
    Harness h;auto d=Definition();d.seeds={42};d.sampleCounts={16384};auto campaign=h.Create(d);ASSERT_TRUE(campaign);
    const auto ids=h.Submit(*campaign);ASSERT_EQ(ids.size(),1);
    const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(30);Ref<const JFMRunRecord> live;
    do {live=h.store->FindAnalysisRun(h.project,ids[0]);if(live && live->status==JFMRunStatus::Sampling)break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));}while(std::chrono::steady_clock::now()<until);
    ASSERT_TRUE(live);ASSERT_EQ(live->status,JFMRunStatus::Sampling)<<live->error;
    JFMCampaignRequest request;request.operation=JFMCampaignOperation::Cancel;request.runIds=ids;h.Call(request);
    ASSERT_TRUE(h.Wait(ids[0]));auto stopped=h.store->FindAnalysisRun(h.project,ids[0]);EXPECT_EQ(stopped->status,JFMRunStatus::Cancelled);
    EXPECT_EQ(stopped->attemptId,live->attemptId);EXPECT_LT(stopped->attempted,16384);EXPECT_EQ(stopped->running,0);EXPECT_LE(stopped->durable,stopped->attempted);
}
TEST(JFMCampaignTests, DiskFailureIsNotCompletedAndKeepsError) {
    Harness h;std::filesystem::create_directories(h.root.Native().parent_path());
    {std::ofstream file(h.root.Native());file<<"file blocks output directory";}
    auto campaign=h.Create();ASSERT_TRUE(campaign);auto ids=h.Submit(*campaign,{campaign->cells[0].id});ASSERT_TRUE(h.Wait(ids[0]));
    auto failed=h.store->FindAnalysisRun(h.project,ids[0]);EXPECT_EQ(failed->status,JFMRunStatus::Failed);EXPECT_FALSE(failed->error.empty());
    EXPECT_EQ(failed->durable,0);EXPECT_FALSE(failed->chunk.committed);
}
TEST(JFMCampaignTests, PortableBundleRoundTripKeepsRunsFrozenAndSamplesOnDemand) {
    Harness h;auto c=h.Create();ASSERT_TRUE(c);const auto ids=h.Submit(*c);for(const auto& id:ids)ASSERT_TRUE(h.Wait(id));
    const auto directory=h.root/Path("bundle.jfm");auto snapshot=h.store->CaptureProjectBundle(h.project);ASSERT_TRUE(snapshot);
    auto saved=JFMProjectBundleSerializer::Save(directory,*snapshot);ASSERT_TRUE(saved)<<saved.Error().technicalDetails;
    const auto moved=h.root/Path("moved.jfm");std::filesystem::copy(directory.Native(),moved.Native(),std::filesystem::copy_options::recursive);
    auto loaded=JFMProjectBundleSerializer::Load(moved);ASSERT_TRUE(loaded)<<loaded.Error().technicalDetails;
    ASSERT_EQ(loaded->snapshot.project.analysisRuns.size(),2);
    for(const auto& r:loaded->snapshot.project.analysisRuns) {
        EXPECT_EQ(r->status,JFMRunStatus::Completed);EXPECT_FALSE(r->result);ASSERT_TRUE(r->input->characteristic.data);
        EXPECT_EQ(*r->input->characteristic.data,*c->cells[0].input->characteristic.data);
        EXPECT_NE(r->chunk.artifact.Utf8().find("moved.jfm"),std::string::npos);
        auto samples=ReadJFMMonteCarloHdf5(r->chunk.artifact);ASSERT_TRUE(samples);EXPECT_EQ(samples->samples.size(),8);EXPECT_EQ(samples->noiseRecipeVersion,2);
    }
    auto yaml=JFMProjectYamlSerializer::Serialize(loaded->snapshot.project);ASSERT_TRUE(yaml);
    EXPECT_EQ(yaml->find("voltage_V:"),std::string::npos);
}
TEST(JFMCampaignTests, ReloadMarksInFlightRunInterrupted) {
    Harness h;ASSERT_TRUE(h.jobs->PauseAllJobs());auto c=h.Create();ASSERT_TRUE(c);auto ids=h.Submit(*c);
    auto yaml=JFMProjectYamlSerializer::Serialize(h.store->GetProjectSnapshot(h.project));ASSERT_TRUE(yaml);
    auto loaded=JFMProjectYamlSerializer::Deserialize(*yaml);ASSERT_TRUE(loaded);
    ASSERT_EQ(loaded->analysisRuns.size(),2);EXPECT_EQ(loaded->analysisRuns[0]->status,JFMRunStatus::Interrupted);
}
TEST(JFMCampaignTests, DensityUnitsSurviveFrozenSidecarAndCannotMixWithAmperes) {
    auto current=Curve(),density=Curve();density.info.id=2;density.info.columns.back()={"Current density","A/m2","current_density"};
    auto data=CreateRef<JFMCharacteristicData>(*density.data);data->currentDensity=std::move(data->current);density.data=data;
    auto definition=Definition();definition.curves={1,2};EXPECT_FALSE(PlanJFMCampaign(definition,{current,density}));
    definition.curves={2};auto plan=PlanJFMCampaign(definition,{density});ASSERT_TRUE(plan);
    EXPECT_EQ(JFMCampaignCurrentUnit(plan->cells[0].input->characteristic),"A/m2");
    JFMProject project;project.campaigns.push_back(CreateRef<const JFMCampaign>(std::move(*plan)));
    auto root=Path::FromResolved(std::filesystem::temp_directory_path()/NewJFMCampaignId("density"));
    ASSERT_TRUE(SaveJFMCampaignFiles(project,root,Path("data")));
    auto yaml=JFMProjectYamlSerializer::Serialize(project);ASSERT_TRUE(yaml);auto loaded=JFMProjectYamlSerializer::Deserialize(*yaml);ASSERT_TRUE(loaded);
    ASSERT_TRUE(LoadJFMCampaignFiles(*loaded,root));const auto& restored=loaded->campaigns[0]->cells[0].input->characteristic;
    ASSERT_TRUE(restored.data);EXPECT_EQ(*restored.data,*density.data);EXPECT_EQ(JFMCampaignCurrentUnit(restored),"A/m2");
}
TEST(JFMCampaignTests, ProjectFileJobsRoundTripHistoryAndRelativeSidecar) {
    Harness h;auto campaign=h.Create();ASSERT_TRUE(campaign);auto ids=h.Submit(*campaign);for(const auto& id:ids)ASSERT_TRUE(h.Wait(id));
    auto bus=CreateRef<EventBus>();bool saved=false;std::optional<JFMProject> loaded;
    auto save=bus->Subscribe<ProjectSaveCompleted>([&](const auto&){saved=true;});
    auto load=bus->Subscribe<ProjectLoadCompleted>([&](const auto& event){loaded=event.project;});
    JobContext context({}, {}, {}, {}, []{return false;});
    const auto file=h.root/Path("study.jfm.yaml");
    SaveProjectJob saveJob(bus,file,h.store->GetProjectSnapshot(h.project),h.project);saveJob.Execute(context);bus->ProcessQueue();ASSERT_TRUE(saved);
    LoadProjectJob loadJob(bus,file);loadJob.Execute(context);bus->ProcessQueue();ASSERT_TRUE(loaded);
    ASSERT_EQ(loaded->analysisRuns.size(),ids.size());ASSERT_EQ(loaded->campaigns.size(),1);
    for(const auto& run:loaded->analysisRuns){EXPECT_EQ(run->status,JFMRunStatus::Completed);ASSERT_TRUE(run->input->characteristic.data);
        EXPECT_EQ(*run->input->characteristic.data,*campaign->cells[0].input->characteristic.data);
        EXPECT_TRUE(std::filesystem::is_regular_file(run->chunk.artifact.Native()));}
    auto invalid=JFMProjectYamlSerializer::ToNode(*loaded);
    invalid["campaigns"][0]["cells"][0]["input"]["characteristic"].remove("prefit");
    EXPECT_FALSE(JFMProjectYamlSerializer::FromNode(invalid));
}
TEST(JFMX_CMP_C2, PythonBoundaryUsesCoreQueueAndMatchesTypedCpuSamples) {
    const auto c=Curve();const auto d=Definition();
    ConfigureJFMFitServices({},{});
    ConfigureJFMCampaignServices(CreateRef<JFMWorkspaceStore>(),{},Path::FromResolved(std::filesystem::temp_directory_path()/NewJFMCampaignId("python-campaign")));
    nlohmann::json initial=nlohmann::json::object();for(const auto& [name,p]:c.info.prefit->parameters)initial[name]=p.value;
    nlohmann::json request={{"operation","create"},{"curves",{{{"voltage_V",c.data->voltage},{"current_A",c.data->current},{"temperature_K",300},
        {"initial_parameters",initial},{"fit_range_V",{.02,.65}}}}},{"chunk_size",7},{"models",{"SD-RsRsh"}},{"noise_percent",{1}},{"sample_counts",{8}},{"seeds",{42}},
        {"objective_mode","signed_sigma"},{"fit_max_iterations",30},{"mc_max_iterations",30},{"start_perturbation_percent",0}};
    for(const auto& seed:nlohmann::json::array({-1,std::uint64_t{4294967296},1.5})) {
        auto invalid=request;invalid["seeds"]=nlohmann::json::array({seed});EXPECT_FALSE(RunJFMCampaignRequest(invalid).at("ok"));
    }
    {auto invalid=request;invalid["sample_counts"]={std::uint64_t{4294967304}};EXPECT_FALSE(RunJFMCampaignRequest(invalid).at("ok"));}
    for(const char* field:{"project_id","fit_max_iterations","mc_max_iterations"}) {
        auto invalid=request;invalid[field]=1.5;EXPECT_FALSE(RunJFMCampaignRequest(invalid).at("ok"));
    }
    {auto invalid=request;invalid["curve_ids"]={1.5};EXPECT_FALSE(RunJFMCampaignRequest(invalid).at("ok"));}
    const auto created=RunJFMCampaignRequest(request);ASSERT_TRUE(created.at("ok"))<<created.dump();
    auto gpuRequest=request;gpuRequest["backend"]="gpu_fp64";
    EXPECT_TRUE(RunJFMCampaignRequest(gpuRequest).at("ok"));
    const auto project=created.at("project_id");const auto campaign=created.at("campaign_id");
    const auto queued=RunJFMCampaignRequest({{"operation","submit"},{"project_id",project},{"campaign_id",campaign}});ASSERT_TRUE(queued.at("ok"))<<queued.dump();
    const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(30);nlohmann::json status;
    do {status=RunJFMCampaignRequest({{"operation","status"},{"project_id",project},{"campaign_id",campaign}});
        if(status.at("runs")[0].at("status")=="completed" || status.at("runs")[0].at("status")=="failed")break;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }while(std::chrono::steady_clock::now()<until);
    ASSERT_EQ(status.at("runs")[0].at("status"),"completed")<<status.dump();
    const auto result=RunJFMCampaignRequest({{"operation","results"},{"project_id",project},{"run_id",queued.at("run_ids")[0]},{"include_samples",true}});
    ASSERT_TRUE(result.at("ok"))<<result.dump();
    auto settings=d.settings;settings.preferGpu=false;settings.useCpuWithGpu=false;settings.saveSamples=false;settings.monteCarloSamples=8;
    auto point=RunJFMSimplexFit(c,settings);ASSERT_TRUE(point);auto mc=RunJFMMonteCarlo(c,*c.info.prefit,point->state,settings);ASSERT_TRUE(mc);
    ASSERT_EQ(result.at("samples").size(),mc->result.samples.size());
    for(std::size_t i=0;i<mc->result.samples.size();++i)EXPECT_EQ(result.at("samples")[i].at("parameters").get<std::vector<double>>(),mc->result.samples[i].parameters);
    auto invalid=RunJFMCampaignRequest({{"operation","cancel"},{"project_id",project},{"run_ids",{"absent"}}});EXPECT_FALSE(invalid.at("ok"));
}

namespace {
void SameSamples(const JFMMonteCarloResult& a,const JFMMonteCarloResult& b) {
    ASSERT_EQ(a.samples.size(),b.samples.size());
    EXPECT_EQ(a.voltage,b.voltage);EXPECT_EQ(a.noiseAmplitude,b.noiseAmplitude);
    for(std::size_t i=0;i<a.samples.size();++i) {
        const auto& x=a.samples[i];const auto& y=b.samples[i];
        ASSERT_EQ(x.parameters.size(),y.parameters.size());
        for(std::size_t p=0;p<x.parameters.size();++p)EXPECT_EQ(std::bit_cast<std::uint64_t>(x.parameters[p]),std::bit_cast<std::uint64_t>(y.parameters[p]))<<i;
        EXPECT_EQ(std::bit_cast<std::uint64_t>(x.chiSquared),std::bit_cast<std::uint64_t>(y.chiSquared))<<i;
        EXPECT_EQ(std::bit_cast<std::uint64_t>(x.objectiveChiSquared),std::bit_cast<std::uint64_t>(y.objectiveChiSquared))<<i;EXPECT_EQ(std::bit_cast<std::uint64_t>(x.reducedChiSquared),std::bit_cast<std::uint64_t>(y.reducedChiSquared))<<i;
        EXPECT_EQ(x.iterations,y.iterations);EXPECT_EQ(x.accepted,y.accepted);EXPECT_EQ(x.solverConverged,y.solverConverged);
        EXPECT_EQ(x.converged,y.converged);EXPECT_EQ(x.usedGpu,y.usedGpu);EXPECT_EQ(x.flatDirections,y.flatDirections);EXPECT_EQ(x.lmStatus,y.lmStatus);EXPECT_EQ(x.stopReason,y.stopReason);
        EXPECT_EQ(x.linearPoints,y.linearPoints);EXPECT_EQ(x.logPoints,y.logPoints);EXPECT_EQ(x.fitMethod,y.fitMethod);
        auto noisyA=JFMMonteCarloNoisyCurve(a,i),noisyB=JFMMonteCarloNoisyCurve(b,i);ASSERT_EQ(noisyA.size(),noisyB.size());
        for(std::size_t p=0;p<noisyA.size();++p)EXPECT_EQ(std::bit_cast<std::uint64_t>(noisyA[p]),std::bit_cast<std::uint64_t>(noisyB[p]));
    }
}
}
TEST(JFMX_CMP_C2, ChunkSizesOneSevenAllAreBitIdenticalIncludingStartAndDiagnostics) {
    for(bool gpu:{false,true}) {
    ASSERT_TRUE(!gpu || JFMGpuAvailable());
    for(const auto* model:{"SD-RsRsh","SD-RsRsh-alpha-Rsh2"}) {
    auto c=Curve();auto settings=Definition().settings;settings.preferGpu=false;settings.useCpuWithGpu=false;
    c.info.prefit->modelId=model;c.info.prefit->parameters["alpha"]={1.2,{},"manual",{}};c.info.prefit->parameters["Rsh2"]={1e7,{},"manual",{}};
    std::unordered_map<std::string,double> values;for(const auto& [name,p]:c.info.prefit->parameters)values[name]=p.value;
    auto data=CreateRef<JFMCharacteristicData>(*c.data);
    for(std::size_t i=0;i<data->voltage.size();++i)data->current[i]=EvaluateJFMCurrent(model,data->voltage[i],300,values);
    c.data=data;
    settings.preferGpu=gpu;
    settings.saveSamples=false;settings.monteCarloSamples=23;settings.monteCarloStartPerturbationPercent=5;
    auto point=RunJFMSimplexFit(c,settings);ASSERT_TRUE(point);
    auto all=RunJFMMonteCarlo(c,*c.info.prefit,point->state,settings);ASSERT_TRUE(all);
    for(int count:{1,7,23}) {
        JFMMonteCarloResult combined;
        for(int first=0;first<23;first+=count) {
            auto part=RunJFMMonteCarloChunk(c,*c.info.prefit,point->state,settings,first,std::min(count,23-first));ASSERT_TRUE(part);
            EXPECT_EQ(part->result.firstSampleId,first);
            for(int i=0;i<part->result.samples.size();++i)
                EXPECT_EQ(JFMMonteCarloNoisyCurve(part->result,i),JFMMonteCarloNoisyCurve(all->result,first+i));
            if(combined.samples.empty())combined=std::move(part->result);
            else combined.samples.insert(combined.samples.end(),std::make_move_iterator(part->result.samples.begin()),std::make_move_iterator(part->result.samples.end()));
        }
        SameSamples(combined,all->result);
    }
    EXPECT_FALSE(RunJFMMonteCarloChunk(c,*c.info.prefit,point->state,settings,22,2));
    EXPECT_FALSE(RunJFMMonteCarloChunk(c,*c.info.prefit,point->state,settings,UINT64_MAX,1));
    }
    }
}
TEST(JFMX_CMP_C2, FullPopulationKeyMissesEveryScientificOrExecutionChange) {
    auto planned=PlanJFMCampaign(Definition(),{Curve()});ASSERT_TRUE(planned);const auto& a=*planned->cells[0].input;
    EXPECT_TRUE(JFMSamePopulationInput(a,a));
    for(const auto& change:std::vector<std::function<void(JFMRunInput&)>>{
        [](auto& b){b.settings.monteCarloSamples++;},[](auto& b){b.settings.monteCarloSeed++;},
        [](auto& b){b.settings.monteCarloMaxIterations++;},[](auto& b){b.settings.monteCarloStartPerturbationPercent++;},
        [](auto& b){b.settings.monteCarloNoisePercent++;},[](auto& b){b.settings.sigmaAbsolute=1e-12;},
        [](auto& b){b.buildIdentity+="other";},[](auto& b){b.modelRevision+="other";},[](auto& b){b.rngContract+="other";},
        [](auto& b){b.solverPolicy+="other";},[](auto& b){b.settings.preferGpu=true;},[](auto& b){b.settings.useCpuWithGpu=true;},
        [](auto& b){b.characteristic.info.temperatureK=301;},[](auto& b){b.settings.parameters["Rs"]={0,10,false};},
        [](auto& b){auto d=CreateRef<JFMCharacteristicData>(*b.characteristic.data);d->current[0]+=1;b.characteristic.data=d;},
        [](auto& b){b.characteristic.info.prefit->fitRange.upperVoltage=.5;},[](auto& b){b.characteristic.info.columns.back().unit="A/cm2";}}) {
        auto b=a;change(b);EXPECT_FALSE(JFMSamePopulationInput(a,b));EXPECT_FALSE(JFMSamePopulationInput(b,a));
    }
}
TEST(JFMX_CMP_C2, ExactCacheReusesProducerAndPurgePreservesHistory) {
    for(bool gpu:{false,true}) {
    ASSERT_TRUE(!gpu || JFMGpuAvailable());
    Harness h;auto d=Definition();d.backend=gpu?JFMCampaignBackend::GpuFp64:JFMCampaignBackend::CpuFp64;d.seeds={42};d.chunkSize=7;d.sampleCounts={23};auto c=h.Create(d);ASSERT_TRUE(c);
    const auto first=h.Submit(*c);ASSERT_TRUE(h.Wait(first[0]));auto producer=h.store->FindAnalysisRun(h.project,first[0]);
    ASSERT_EQ(producer->status,JFMRunStatus::Completed)<<producer->error;ASSERT_EQ(producer->chunks.size(),4);
    const auto second=h.Submit(*c);ASSERT_TRUE(h.Wait(second[0]));auto cached=h.store->FindAnalysisRun(h.project,second[0]);
    EXPECT_EQ(cached->reusedPopulationRunId,producer->id);EXPECT_EQ(cached->durable,23);
    auto a=ReadJFMCampaignSamples(*producer),b=ReadJFMCampaignSamples(*cached);ASSERT_TRUE(a);ASSERT_TRUE(b);SameSamples(**a,**b);
    JFMCampaignRequest purge;purge.operation=JFMCampaignOperation::PurgeCache;purge.campaignId=c->definition.id;h.Call(purge);
    EXPECT_TRUE(ReadJFMCampaignSamples(*producer));
    const auto third=h.Submit(*c);ASSERT_TRUE(h.Wait(third[0]));EXPECT_TRUE(h.store->FindAnalysisRun(h.project,third[0])->reusedPopulationRunId.empty());
    EXPECT_EQ(producer->summary.backend,gpu?"cuda":"cpu");
    for(const auto& chunk:producer->chunks)EXPECT_EQ(chunk.backend,gpu?"cuda":"cpu");
    auto wrongChunk=producer->chunks.front();wrongChunk.backend=gpu?"cpu":"cuda";EXPECT_FALSE(ReadJFMCampaignChunk(wrongChunk));
    wrongChunk.backend.clear();EXPECT_FALSE(ReadJFMCampaignChunk(wrongChunk));
    auto wrongBackend=*producer;auto input=CreateRef<JFMRunInput>(*producer->input);input->settings.preferGpu=!gpu;wrongBackend.input=input;
    EXPECT_FALSE(ReadJFMCampaignSamples(wrongBackend));
    }
}
TEST(JFMX_CMP_C2, OppositeBackendCannotReusePointOrPopulationInEitherDirection) {
    ASSERT_TRUE(JFMGpuAvailable());
    for(bool gpu:{false,true}) {
        Harness h;auto d=Definition();d.seeds={42};d.chunkSize=7;
        d.backend=gpu?JFMCampaignBackend::CpuFp64:JFMCampaignBackend::GpuFp64;
        auto source=h.Create(d);ASSERT_TRUE(source);auto ids=h.Submit(*source);ASSERT_TRUE(h.Wait(ids[0]));
        auto producer=h.store->FindAnalysisRun(h.project,ids[0]);ASSERT_EQ(producer->status,JFMRunStatus::Completed)<<producer->error;
        d.backend=gpu?JFMCampaignBackend::GpuFp64:JFMCampaignBackend::CpuFp64;
        auto target=h.Create(d);ASSERT_TRUE(target);
        // Put a real opposite-backend producer in the target cache scope to exercise its key.
        auto snapshot=h.store->GetProjectSnapshot(h.project);auto candidate=CreateRef<JFMRunRecord>(*producer);
        candidate->campaignId=target->definition.id;snapshot.analysisRuns={candidate};
        h.store->ReplaceProject(std::move(snapshot),{});h.project=h.store->GetActiveProjectHandle();
        ids=h.Submit(*target);ASSERT_TRUE(h.Wait(ids[0]));auto run=h.store->FindAnalysisRun(h.project,ids[0]);
        ASSERT_EQ(run->status,JFMRunStatus::Completed)<<run->error;
        EXPECT_TRUE(run->reusedPointRunId.empty());EXPECT_TRUE(run->reusedPopulationRunId.empty());
        EXPECT_EQ(run->summary.backend,gpu?"cuda":"cpu");
    }
}
TEST(JFMX_CMP_C2, GpuFallbackFailsBeforeCommittingAnyChunk) {
    ASSERT_TRUE(JFMGpuAvailable());InvalidGpuChunkPlan invalidPlan;
    Harness h;auto d=Definition();d.backend=JFMCampaignBackend::GpuFp64;d.seeds={42};d.chunkSize=7;
    auto c=h.Create(d);ASSERT_TRUE(c);auto ids=h.Submit(*c);ASSERT_TRUE(h.Wait(ids[0]));auto run=h.store->FindAnalysisRun(h.project,ids[0]);
    ASSERT_EQ(run->status,JFMRunStatus::Failed);EXPECT_EQ(run->durable,0);EXPECT_TRUE(run->chunks.empty());
    ASSERT_TRUE(run->pointFit);EXPECT_EQ(run->pointFit->backend,"cuda");EXPECT_NE(run->error.find("CPU fallback"),std::string::npos);
}
TEST(JFMX_CMP_C2, CacheCannotBypassCampaignDiskBudget) {
    Harness h;auto d=Definition();d.seeds={42};auto c=h.Create(d);ASSERT_TRUE(c);auto ids=h.Submit(*c);ASSERT_TRUE(h.Wait(ids[0]));
    auto project=h.store->GetProjectSnapshot(h.project);auto limited=CreateRef<JFMCampaign>(*project.campaigns[0]);limited->definition.diskBudgetBytes=1;project.campaigns[0]=limited;
    h.store->ReplaceProject(project,{});h.project=h.store->GetActiveProjectHandle();
    auto next=h.Submit(*limited);ASSERT_TRUE(h.Wait(next[0]));auto run=h.store->FindAnalysisRun(h.project,next[0]);
    EXPECT_EQ(run->status,JFMRunStatus::Failed);EXPECT_NE(run->error.find("budget"),std::string::npos);EXPECT_TRUE(run->reusedPopulationRunId.empty());
    EXPECT_TRUE(ReadJFMCampaignSamples(*h.store->FindAnalysisRun(h.project,ids[0])));
}
TEST(JFMX_CMP_C2, CorruptChunkIsDetectedRecomputedAndNotUsedByCache) {
    Harness h;auto d=Definition();d.seeds={42};d.chunkSize=7;d.sampleCounts={23};auto c=h.Create(d);ASSERT_TRUE(c);
    auto ids=h.Submit(*c);ASSERT_TRUE(h.Wait(ids[0]));auto run=h.store->FindAnalysisRun(h.project,ids[0]);
    auto baseline=ReadJFMCampaignSamples(*run);ASSERT_TRUE(baseline);ASSERT_EQ(run->chunks.size(),4);
    {std::ofstream corrupt(run->chunks[1].artifact.Native(),std::ios::trunc);corrupt<<"partial";}
    EXPECT_FALSE(ReadJFMCampaignSamples(*run));
    const auto freshIds=h.Submit(*c);ASSERT_TRUE(h.Wait(freshIds[0]));auto fresh=h.store->FindAnalysisRun(h.project,freshIds[0]);
    ASSERT_EQ(fresh->status,JFMRunStatus::Completed)<<fresh->error;EXPECT_TRUE(fresh->reusedPopulationRunId.empty());
    auto freshSamples=ReadJFMCampaignSamples(*fresh);ASSERT_TRUE(freshSamples);SameSamples(**baseline,**freshSamples);
    auto interrupted=CreateRef<JFMRunRecord>(*run);interrupted->status=JFMRunStatus::Interrupted;
    interrupted->checkpointDirectory={}; // Force recovery from the project's chunk map, including the corrupt range.
    auto project=h.store->GetProjectSnapshot(h.project);project.analysisRuns={interrupted};
    h.store->ReplaceProject(project,{});h.project=h.store->GetActiveProjectHandle();
    h.Resume(ids);ASSERT_TRUE(h.Wait(ids[0]));auto resumed=h.store->FindAnalysisRun(h.project,ids[0]);
    ASSERT_EQ(resumed->status,JFMRunStatus::Completed)<<resumed->error;auto loaded=ReadJFMCampaignSamples(*resumed);ASSERT_TRUE(loaded);SameSamples(**baseline,**loaded);
    EXPECT_EQ(resumed->chunks[0].contentHash,run->chunks[0].contentHash);EXPECT_EQ(resumed->attemptId,run->attemptId);
}
TEST(JFMX_CMP_C2, CancelKeepsCommitsAndResumeUsesSameAttempt) {
    for(bool gpu:{false,true}) {
    ASSERT_TRUE(!gpu || JFMGpuAvailable());
    for(bool explicitCancel:{true,false}) {
    Harness h;auto d=Definition();d.backend=gpu?JFMCampaignBackend::GpuFp64:JFMCampaignBackend::CpuFp64;d.seeds={42};d.sampleCounts={512};d.chunkSize=7;auto c=h.Create(d);ASSERT_TRUE(c);
    auto ids=h.Submit(*c);Ref<const JFMRunRecord> live;const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(30);
    do {live=h.store->FindAnalysisRun(h.project,ids[0]);if(live->durable>=7)break;std::this_thread::sleep_for(std::chrono::milliseconds(1));}while(std::chrono::steady_clock::now()<until);
    ASSERT_GE(live->durable,7);ASSERT_LT(live->durable,512);
    if(explicitCancel){JFMCampaignRequest cancel;cancel.operation=JFMCampaignOperation::Cancel;cancel.runIds=ids;h.Call(cancel);}
    else ASSERT_TRUE(h.jobs->RequestCancel(live->jobId));
    ASSERT_TRUE(h.Wait(ids[0]));
    auto stopped=h.store->FindAnalysisRun(h.project,ids[0]);ASSERT_EQ(stopped->status,explicitCancel?JFMRunStatus::Cancelled:JFMRunStatus::Interrupted);EXPECT_GE(stopped->durable,7);
    const auto hash=stopped->chunks[0].contentHash;
    if(gpu && explicitCancel) {
        InvalidGpuChunkPlan invalidPlan;h.Resume(ids);ASSERT_TRUE(h.Wait(ids[0]));auto failed=h.store->FindAnalysisRun(h.project,ids[0]);
        EXPECT_EQ(failed->status,JFMRunStatus::Failed);EXPECT_EQ(failed->durable,stopped->durable);EXPECT_EQ(failed->chunks.size(),stopped->chunks.size());
        EXPECT_EQ(failed->chunks[0].contentHash,hash);EXPECT_NE(failed->error.find("CPU fallback"),std::string::npos);
    }
    h.Resume(ids);ASSERT_TRUE(h.Wait(ids[0]));auto resumed=h.store->FindAnalysisRun(h.project,ids[0]);
    ASSERT_EQ(resumed->status,JFMRunStatus::Completed)<<resumed->error;EXPECT_EQ(resumed->attemptId,stopped->attemptId);EXPECT_EQ(resumed->chunks[0].contentHash,hash);
    auto samples=ReadJFMCampaignSamples(*resumed);ASSERT_TRUE(samples);
    auto settings=resumed->input->settings;auto uninterrupted=RunJFMMonteCarlo(resumed->input->characteristic,*resumed->prefit,*resumed->pointFit,settings);ASSERT_TRUE(uninterrupted);SameSamples(**samples,uninterrupted->result);
    EXPECT_EQ(resumed->summary.backend,gpu?"cuda":"cpu");
    for(const auto& chunk:resumed->chunks)EXPECT_EQ(chunk.backend,gpu?"cuda":"cpu");
    }
    }
}
TEST(JFMX_CMP_C2, ReopenDiscoversCommittedRunsMissingFromSavedProjectIndex) {
    Harness h;auto d=Definition();d.seeds={42};d.chunkSize=7;d.sampleCounts={23};auto c=h.Create(d);ASSERT_TRUE(c);
    auto project=h.store->GetProjectSnapshot(h.project);ASSERT_TRUE(project.analysisRuns.empty());
    const auto ids=h.Submit(*c);ASSERT_TRUE(h.Wait(ids[0]));auto run=h.store->FindAnalysisRun(h.project,ids[0]);
    ASSERT_EQ(run->status,JFMRunStatus::Completed)<<run->error;
    ASSERT_TRUE(RecoverJFMCampaignHistory(project,h.root));ASSERT_EQ(project.analysisRuns.size(),1);
    EXPECT_EQ(project.analysisRuns[0]->id,ids[0]);EXPECT_EQ(project.analysisRuns[0]->durable,23);
    ASSERT_TRUE(RecoverJFMCampaignHistory(project,h.root));EXPECT_EQ(project.analysisRuns.size(),1);
    auto samples=ReadJFMCampaignSamples(*project.analysisRuns[0]);ASSERT_TRUE(samples);EXPECT_EQ((*samples)->samples.size(),23);
    auto alien=project;alien.id+="alien";alien.analysisRuns.clear();ASSERT_TRUE(RecoverJFMCampaignHistory(alien,h.root));EXPECT_TRUE(alien.analysisRuns.empty());
}
TEST(JFMX_CMP_C2, MixedLegacyAndClassifiedChunksKeepDrawsWithoutInventingIntervals) {
    Harness h;auto d=Definition();d.seeds={42};d.chunkSize=7;d.sampleCounts={23};auto plan=h.Create(d);ASSERT_TRUE(plan);
    const auto ids=h.Submit(*plan);ASSERT_TRUE(h.Wait(ids[0]));auto run=*h.store->FindAnalysisRun(h.project,ids[0]);run.result.reset();
    auto before=ReadJFMCampaignSamples(run);ASSERT_TRUE(before);ASSERT_EQ(run.chunks.size(),4);
    auto first=ReadJFMCampaignChunk(run.chunks.front());ASSERT_TRUE(first);first->determinability.clear();
    ASSERT_TRUE(SaveJFMMonteCarloHdf5(run.chunks.front().artifact,*first));
    run.chunks.front().contentHash=JFMCampaignArtifactHash(run.chunks.front().artifact);run.chunk=run.chunks.front();
    auto combined=ReadJFMCampaignSamples(run);ASSERT_TRUE(combined)<<combined.Error().technicalDetails;
    SameSamples(**before,**combined);EXPECT_EQ((*combined)->samples.size(),23);
    ASSERT_EQ((*combined)->determinability.size(),(*combined)->parameterNames.size());
    for(const auto& p:(*combined)->determinability)EXPECT_EQ(p.classification,JFMParameterClass::FitUnreliable);
    for(const auto& q:(*combined)->uncertainty){EXPECT_FALSE(q.interval68);EXPECT_FALSE(q.interval95);}
}
TEST(JFMX_CMP_C2, MultiChunkProjectAndPortableBundleKeepExactSamples) {
    Harness h;auto d=Definition();d.seeds={42};d.chunkSize=7;d.sampleCounts={23};auto c=h.Create(d);ASSERT_TRUE(c);
    auto ids=h.Submit(*c);ASSERT_TRUE(h.Wait(ids[0]));auto run=h.store->FindAnalysisRun(h.project,ids[0]);
    auto before=ReadJFMCampaignSamples(*run);ASSERT_TRUE(before);
    const auto directory=h.root/Path("multi-bundle");auto snapshot=h.store->CaptureProjectBundle(h.project);ASSERT_TRUE(snapshot);
    auto saved=JFMProjectBundleSerializer::Save(directory,*snapshot);ASSERT_TRUE(saved)<<saved.Error().technicalDetails;
    auto moved=h.root/Path("moved-multi-bundle");std::filesystem::copy(directory.Native(),moved.Native(),std::filesystem::copy_options::recursive);
    auto loaded=JFMProjectBundleSerializer::Load(moved);ASSERT_TRUE(loaded)<<loaded.Error().technicalDetails;
    auto restored=loaded->snapshot.project.analysisRuns[0];ASSERT_EQ(restored->chunks.size(),4);EXPECT_EQ(restored->chunkSize,7);
    EXPECT_EQ(restored->durable,23);EXPECT_EQ(restored->status,JFMRunStatus::Completed);auto after=ReadJFMCampaignSamples(*restored);ASSERT_TRUE(after);SameSamples(**before,**after);
    for(const auto& chunk:restored->chunks) {
        EXPECT_NE(chunk.artifact.Utf8().find("moved-multi-bundle"),std::string::npos);
        auto ids=sst::hdf5::readIntegers(chunk.artifact.Native(),"/sample_ids");
        EXPECT_EQ(ids.values.front(),chunk.firstSampleId);EXPECT_EQ(ids.values.size(),chunk.count);
    }
}
TEST(JFMX_CMP_C2, UntrustedJournalCannotOverwriteAnUnrelatedDirectory) {
    Harness h;auto d=Definition();d.seeds={42};auto c=h.Create(d);ASSERT_TRUE(c);
    auto run=CreateRef<JFMRunRecord>();run->id=NewJFMCampaignId("run");run->attemptId=run->id+"/attempt-0001";
    run->campaignId=c->definition.id;run->cellId=c->cells[0].id;run->input=c->cells[0].input;run->status=JFMRunStatus::Interrupted;
    run->checkpointDirectory=h.root/Path("unrelated");std::string error;const std::string sentinel="owner manifest stays unchanged";
    ASSERT_TRUE(TextFileIO::Save(run->checkpointDirectory/Path("manifest.yaml"),sentinel,error));
    ASSERT_TRUE(h.store->AppendAnalysisRun(h.project,run));h.Resume({run->id});ASSERT_TRUE(h.Wait(run->id));
    EXPECT_EQ(h.store->FindAnalysisRun(h.project,run->id)->status,JFMRunStatus::Failed);
    std::string actual;ASSERT_TRUE(TextFileIO::Load(run->checkpointDirectory/Path("manifest.yaml"),actual,error));EXPECT_EQ(actual,sentinel);
}
TEST(JFMX_CMP_C2, InvalidArtifactIdsAreRejectedAtTheProjectFileEdge) {
    Harness h;auto c=h.Create();ASSERT_TRUE(c);auto project=h.store->GetProjectSnapshot(h.project);
    ASSERT_TRUE(SaveJFMCampaignFiles(project,h.root,Path("safe-data")));
    auto run=CreateRef<JFMRunRecord>();run->id="../outside";run->campaignId=c->definition.id;run->cellId=c->cells[0].id;
    run->input=project.campaigns[0]->cells[0].input;run->status=JFMRunStatus::Interrupted;project.analysisRuns.push_back(run);
    EXPECT_FALSE(LoadJFMCampaignFiles(project,h.root));
}
TEST(JFMX_CMP_C2, ProjectSaveRepairsPartialSidecarCopyAtomically) {
    Harness h;auto d=Definition();d.seeds={42};d.chunkSize=7;auto c=h.Create(d);ASSERT_TRUE(c);
    auto ids=h.Submit(*c);ASSERT_TRUE(h.Wait(ids[0]));auto snapshot=h.store->GetProjectSnapshot(h.project);
    ASSERT_TRUE(SaveJFMCampaignFiles(snapshot,h.root,Path("repair-data")));
    const auto target=h.root/snapshot.analysisRuns[0]->chunks[0].artifact;
    std::filesystem::remove(target.Native());{std::ofstream partial(target.Native());partial<<"incomplete copy";}
    auto retry=h.store->GetProjectSnapshot(h.project);ASSERT_TRUE(SaveJFMCampaignFiles(retry,h.root,Path("repair-data")));
    EXPECT_EQ(JFMCampaignArtifactHash(target),retry.analysisRuns[0]->chunks[0].contentHash);
    auto yaml=JFMProjectYamlSerializer::Serialize(retry);ASSERT_TRUE(yaml);auto restored=JFMProjectYamlSerializer::Deserialize(*yaml);ASSERT_TRUE(restored);
    ASSERT_TRUE(LoadJFMCampaignFiles(*restored,h.root));auto samples=ReadJFMCampaignSamples(*restored->analysisRuns[0]);ASSERT_TRUE(samples);EXPECT_EQ((*samples)->samples.size(),8);
}
TEST(JFMX_CMP_C2, DiskBudgetStopsBeforeLosingCommittedPrefix) {
    Harness h;auto d=Definition();d.seeds={42};d.diskBudgetBytes=1;d.chunkSize=1;auto c=h.Create(d);ASSERT_TRUE(c);
    auto ids=h.Submit(*c);ASSERT_TRUE(h.Wait(ids[0]));auto run=h.store->FindAnalysisRun(h.project,ids[0]);
    EXPECT_EQ(run->status,JFMRunStatus::Failed);EXPECT_EQ(run->durable,0);EXPECT_NE(run->error.find("budget"),std::string::npos);
}
TEST(JFMCampaignC2CrashWorker, Worker) {
    const auto env=std::getenv("SST_JFM_C2_CRASH_ROOT");if(!env)return;
    Harness h(Path(env)/Path("work"));ASSERT_TRUE(h.jobs->PauseAllJobs());auto d=Definition();d.seeds={42};d.chunkSize=7;d.sampleCounts={4096};
    auto c=h.Create(d);ASSERT_TRUE(c);auto ids=h.Submit(*c);
    auto project=h.store->GetProjectSnapshot(h.project);auto saved=SaveJFMCampaignFiles(project,Path(env),Path("saved-data"));ASSERT_TRUE(saved);
    auto yaml=JFMProjectYamlSerializer::Serialize(project);ASSERT_TRUE(yaml);std::string error;
    ASSERT_TRUE(TextFileIO::Save(Path(env)/Path("project.yaml"),*yaml,error));ASSERT_TRUE(h.jobs->ResumeAllJobs());
    ASSERT_TRUE(h.Wait(ids[0]));
    const auto run=h.store->FindAnalysisRun(h.project,ids[0]);
    EXPECT_EQ(run->status,JFMRunStatus::Completed)<<run->error;
}
TEST(JFMX_CMP_C2, KillMidCellReloadStaleProjectAndResumeBitIdentically) {
    const auto root=Path::FromResolved(std::filesystem::temp_directory_path()/NewJFMCampaignId("jfm-c2-kill"));
    RecordProperty("checkpoint_root",root.Utf8());
    std::filesystem::create_directories(root.Native());wchar_t exe[32768]{};ASSERT_GT(GetModuleFileNameW(nullptr,exe,32768),0);
    std::wstring command=L"\""+std::wstring(exe)+L"\" --gtest_filter=JFMCampaignC2CrashWorker.Worker --gtest_output=xml:\""+
        (root/Path("worker.xml")).Native().wstring()+L"\"";
    STARTUPINFOW startup{};startup.cb=sizeof(startup);PROCESS_INFORMATION process{};
    ASSERT_TRUE(SetEnvironmentVariableW(L"SST_JFM_C2_CRASH_ROOT",root.Native().c_str()));
    const bool started=CreateProcessW(nullptr,command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&startup,&process);
    SetEnvironmentVariableW(L"SST_JFM_C2_CRASH_ROOT",nullptr);ASSERT_TRUE(started);
    struct Cleanup {PROCESS_INFORMATION p;~Cleanup(){TerminateProcess(p.hProcess,9);WaitForSingleObject(p.hProcess,30000);CloseHandle(p.hProcess);CloseHandle(p.hThread);}} cleanup{process};
    std::optional<JFMProject> snapshot;Ref<const JFMRunRecord> live;
    const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(60);
    do {
        DWORD childExit=STILL_ACTIVE;ASSERT_TRUE(GetExitCodeProcess(process.hProcess,&childExit));
        ASSERT_EQ(childExit,STILL_ACTIVE)<<"Worker exited before a partial checkpoint; root="<<root.Utf8();
        std::string text,error;
        if(TextFileIO::Load(root/Path("project.yaml"),text,error)) {
            auto read=JFMProjectYamlSerializer::Deserialize(text);
            if(read && LoadJFMCampaignFiles(*read,root) && !read->analysisRuns.empty()) {
                live=read->analysisRuns.front();if(live->durable>=7 && live->durable<4096){snapshot=std::move(*read);break;}
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }while(std::chrono::steady_clock::now()<until);
    ASSERT_TRUE(snapshot)<<"No partial checkpoint; root="<<root.Utf8();
    const bool terminated=TerminateProcess(process.hProcess,9);const auto terminateError=GetLastError();
    ASSERT_TRUE(terminated)<<"TerminateProcess error="<<terminateError<<"; root="<<root.Utf8();
    ASSERT_EQ(WaitForSingleObject(process.hProcess,30000),WAIT_OBJECT_0);
    ASSERT_TRUE(LoadJFMCampaignFiles(*snapshot,root));
    Harness h;h.store->ReplaceProject(std::move(*snapshot),{});h.project=h.store->GetActiveProjectHandle();
    auto interrupted=h.store->GetProjectSnapshot(h.project).analysisRuns[0];ASSERT_EQ(interrupted->status,JFMRunStatus::Interrupted);
    ASSERT_GE(interrupted->durable,7);const auto firstHash=interrupted->chunks[0].contentHash;
    ASSERT_TRUE(ResumeInterruptedJFMCampaignRuns(*h.commands,h.store,h.project));ASSERT_TRUE(h.Wait(interrupted->id));auto resumed=h.store->FindAnalysisRun(h.project,interrupted->id);
    ASSERT_EQ(resumed->status,JFMRunStatus::Completed)<<resumed->error;EXPECT_EQ(resumed->chunks[0].contentHash,firstHash);
    EXPECT_EQ(resumed->attemptId,interrupted->attemptId);
    auto loaded=ReadJFMCampaignSamples(*resumed);ASSERT_TRUE(loaded);
    auto all=RunJFMMonteCarlo(resumed->input->characteristic,*resumed->prefit,*resumed->pointFit,resumed->input->settings);ASSERT_TRUE(all);SameSamples(**loaded,all->result);
}
}

namespace SST::Prototypes::JFM {
TEST(JFMCampaignTests, GpuFp64ValidationIsFrozenAndSurvivesManifestRoundtrip) {
    auto curve=Curve();curve.info.metadata[JFMCampaignGpuValidationKey]="untrusted imported annotation";
    auto d=Definition();d.backend=JFMCampaignBackend::GpuFp64;
    auto plan=PlanJFMCampaign(d,{curve});ASSERT_TRUE(plan);
    const auto& input=*plan->cells.front().input;
    EXPECT_TRUE(input.settings.preferGpu);EXPECT_FALSE(input.settings.useCpuWithGpu);
    EXPECT_EQ(input.characteristic.info.metadata.at(JFMCampaignGpuValidationKey),JFMCampaignGpuValidationRecord);
    auto store=CreateRef<JFMWorkspaceStore>();const auto p=store->CreateTransientProject("GPU validation record");
    ASSERT_TRUE(store->AddCampaign(p,CreateRef<const JFMCampaign>(*plan)));
    auto run=CreateRef<JFMRunRecord>();run->id="gpu-validation-run";run->cellId=plan->cells.front().id;
    run->campaignId=plan->definition.id;run->input=plan->cells.front().input;
    ASSERT_TRUE(store->AppendAnalysisRun(p,run));
    const auto yaml=JFMProjectYamlSerializer::Serialize(store->GetProjectSnapshot(p));ASSERT_TRUE(yaml);
    const auto restored=JFMProjectYamlSerializer::Deserialize(*yaml);ASSERT_TRUE(restored);
    ASSERT_EQ(restored->analysisRuns.size(),1);
    EXPECT_EQ(restored->analysisRuns.front()->input->characteristic.info.metadata.at(JFMCampaignGpuValidationKey),JFMCampaignGpuValidationRecord);
    d.backend=JFMCampaignBackend::CpuFp64;plan=PlanJFMCampaign(d,{curve});ASSERT_TRUE(plan);
    EXPECT_FALSE(plan->cells.front().input->settings.preferGpu);
    EXPECT_FALSE(plan->cells.front().input->characteristic.info.metadata.contains(JFMCampaignGpuValidationKey));
    d.backend=JFMCampaignBackend::GpuFp64;d.models={{"SD-RsRsh-alpha-Rsh2",{}}};EXPECT_TRUE(PlanJFMCampaign(d,{curve}));
    d.models={{"SD-RsRsh-alpha-Rsh2-I_ph",{}}};EXPECT_FALSE(PlanJFMCampaign(d,{curve}));
    d.models={{"SD-Rs",{}}};EXPECT_FALSE(PlanJFMCampaign(d,{curve}));
    d.models={{"SD-RsRsh",{}}};d.settings.fitMethod="nm";EXPECT_FALSE(PlanJFMCampaign(d,{curve}));
}
}
