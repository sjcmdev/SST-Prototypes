#include <gtest/gtest.h>
#include <yaml-cpp/yaml.h>
#include "Analysis/JFMCampaign.hpp"
#include "Analysis/JFMFitEngine.hpp"
#include "IO/JFMCampaignJobs.hpp"
#include "IO/JFMFitJobs.hpp"
#include <cmath>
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

namespace SST::Prototypes::JFM {
namespace {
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
    Harness(){auto ids=store->AddCharacteristicRecords(project,{Curve()});EXPECT_EQ(ids.size(),1);RegisterJFMCampaignCommand(*commands,jobs,store,{},root);}
    Ref<JFMCampaignResponse> Call(JFMCampaignRequest request) {
        request.project=project;auto out=CreateRef<JFMCampaignResponse>();CommandContext context;
        context.Set("request",std::move(request));context.Set("response",out);auto result=commands->Execute(CommandID{JFMCampaignCommandId},std::move(context));
        EXPECT_TRUE(result)<<(result?"":result.Error().technicalDetails);return out;
    }
    Ref<const JFMCampaign> Create(JFMCampaignDefinition d=Definition()){JFMCampaignRequest r;r.definition=std::move(d);return Call(std::move(r))->plan;}
    std::vector<std::string> Submit(const JFMCampaign& c,std::vector<std::string> cells={}){
        JFMCampaignRequest r;r.operation=JFMCampaignOperation::Submit;r.campaignId=c.definition.id;r.cellIds=std::move(cells);return Call(std::move(r))->runIds;
    }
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
    EXPECT_EQ(run->summary.sampleCount,8);EXPECT_EQ(run->summary.sampleSaveStatus,"summary_only");
    EXPECT_TRUE(std::filesystem::is_regular_file((h.root/Path(run->id)/Path("attempt-0001/manifest.yaml")).Native()));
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
    EXPECT_EQ(stopped->attemptId,live->attemptId);EXPECT_LT(stopped->attempted,16384);EXPECT_FALSE(stopped->chunk.committed);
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
TEST(JFMCampaignTests, PythonBoundaryUsesCoreQueueAndMatchesTypedCpuSamples) {
    const auto c=Curve();const auto d=Definition();
    ConfigureJFMFitServices({},{});
    ConfigureJFMCampaignServices(CreateRef<JFMWorkspaceStore>(),{},Path::FromResolved(std::filesystem::temp_directory_path()/NewJFMCampaignId("python-campaign")));
    nlohmann::json initial=nlohmann::json::object();for(const auto& [name,p]:c.info.prefit->parameters)initial[name]=p.value;
    nlohmann::json request={{"operation","create"},{"curves",{{{"voltage_V",c.data->voltage},{"current_A",c.data->current},{"temperature_K",300},
        {"initial_parameters",initial},{"fit_range_V",{.02,.65}}}}},{"models",{"SD-RsRsh"}},{"noise_percent",{1}},{"sample_counts",{8}},{"seeds",{42}},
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
