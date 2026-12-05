#include <sst/plotlab/edges/ImportRecipeJson.hpp>
#include "Core/dspch.hpp"
#include "Core/ScientificRuntime/Python/OperationErrorJson.hpp"

#include "IO/JFMPythonBindings.hpp"
#include "Analysis/JFMMonteCarloStatistics.hpp"
#include <sst/plotlab/host/PlotColours.hpp>
#include "IO/JFMNativeDat.hpp"
#include "IO/JFMImportJob.hpp"
#include "IO/JFMImportOptionsJson.hpp"
#include "IO/JFMImportScript.hpp"
#include "IO/JFMReimport.hpp"
#include "Core/ScientificRuntime/Python/PythonSource.hpp"
#include "Core/Input/KeymapResolver.hpp"

#include "Core/Logging/Logger.hpp"
#include "Domain/JFMTypes.hpp"
#include "IO/JFMPlotExport.hpp"
#include <sst/plotlab/SnapshotJson.hpp>
#include <cmath>
#include "IO/JFMFitJobs.hpp"
#include "IO/JFMCampaignJobs.hpp"
#include "IO/JFMMonteCarloStorage.hpp"
#include "IO/JFMImportPaths.hpp"
#include "Analysis/JFMFitEngine.hpp"
#include "Analysis/JFMArrheniusAnalysis.hpp"
#include "App/JFMCommands.hpp"
#include "Events/JFMEvents.hpp"
#include "Core/Commands/CommandRegistry.hpp"
#include "Core/Commands/SystemCommands.hpp"
#include "Core/Undo/UndoStack.hpp"
#include "Core/JobSystem/JobSystem.hpp"
#include "sst/plotlab/host/PlotExport.hpp"
#include "ScientificRuntime/Python/PythonApi.hpp"
#include "ScientificRuntime/Python/PythonBridgeBuildConfig.hpp"


namespace SST::Prototypes::JFM {
namespace {
WeakRef<CommandRegistry> fitCommands;
WeakRef<JobSystem> fitJobs;
Ref<JobSystem> FitJobs() {
    if (auto jobs=fitJobs.lock()) return jobs;
    static auto headless=CreateRef<JobSystem>(Ref<EventBus>{},std::max(2u,std::thread::hardware_concurrency())-1);
    return headless;
}
Ref<CommandRegistry> FitCommands() {
    if (auto commands=fitCommands.lock()) return commands;
    static auto history=CreateRef<UndoStack>();
    static auto headless=[] {
        auto commands=CreateRef<CommandRegistry>();commands->SetUndoStack(history);history->SetLimits(50,128*1024*1024);
        (void)commands->Register({CommandID{"edit.undo"},"Undo","Edit"},[](CommandContext&)->Unique<ICommand>{return CreateUnique<UndoCommand>(history);});
        (void)commands->Register({CommandID{"edit.redo"},"Redo","Edit"},[](CommandContext&)->Unique<ICommand>{return CreateUnique<RedoCommand>(history);});
        return commands;
    }();
    return headless;
}
std::string ParameterField(const std::string& name,bool density,bool incoming,const std::string& area="cm2") {
    const std::pair<std::string,std::string> fields[] = {
        {"I0",density?"I0_A_per_"+area:"I0_A"},{"A","ideality_factor"},
        {"Rs",density?"Rs_ohm_"+area:"Rs_ohm"},{"Rsh",density?"Rsh_ohm_"+area:"Rsh_ohm"},
        {"alpha","alpha"},{"Rsh2",density?"Rsh2_V_pow_alpha_"+area+"_per_A":"Rsh2_V_pow_alpha_per_A"},
        {"I_ph",density?"Iph_A_per_"+area:"Iph_A"}};
    for(const auto& [id,unit]:fields)if(name==(incoming?unit:id))return incoming?id:unit;
    throw std::invalid_argument("Unknown parameter field: "+name);
}
class SubmitFitCommand final : public ICommand {
    JobSystem &jobs;
    Ref<IJob> job;
    Ref<JobId> id;
public:
    SubmitFitCommand(JobSystem &j, Ref<IJob> work, Ref<JobId> result) : jobs(j), job(std::move(work)), id(std::move(result)) {}
    Result<void> Execute(CommandContext &) override { *id = jobs.Submit(job); return {}; }
    std::string Description() const override { return "Fit JFM characteristic"; }
};
void RunImportJob(const Ref<IJob>& job,const Ref<JobSystem>& jobs,const Ref<CommandRegistry>& commands) {
    const CommandID command{"jfm.import.headless"};
    if(!commands->HasCommand(command)) {
        auto registered=commands->Register({command,"Import JFM data","JFM","Run the shared import job.",{},CommandFlags::HiddenFromPalette | CommandFlags::AsyncCapable},
            [](CommandContext& context)->Unique<ICommand>{return CreateUnique<SubmitFitCommand>(**context.TryGet<JobSystem*>("jobs"),*context.TryGet<Ref<IJob>>("job"),*context.TryGet<Ref<JobId>>("job_id"));});
        if(!registered)throw std::runtime_error(registered.Error().technicalDetails);
    }
    auto id=CreateRef<JobId>(0);CommandContext context;context.Set("jobs",jobs.get());context.Set("job_id",id);context.Set("job",job);
    auto submitted=commands->Execute(command,std::move(context));if(!submitted)throw std::runtime_error(submitted.Error().technicalDetails);
    while(true) {
        const auto status=jobs->GetJob(*id);if(!status)throw std::runtime_error("Import job disappeared.");
        if(status->status==JobStatus::Completed)return;
        if(status->status==JobStatus::Failed || status->status==JobStatus::Cancelled)throw std::runtime_error(status->errorMessage.empty()?"Import job failed or was cancelled.":status->errorMessage);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}
}
void ConfigureJFMFitServices(WeakRef<CommandRegistry> commands, WeakRef<JobSystem> jobs) {
    fitCommands=std::move(commands); fitJobs=std::move(jobs);
}

namespace {
WeakRef<JFMWorkspaceStore> campaignWorkspace;
Path campaignPythonRoot, campaignOutputRoot;
std::uint64_t CampaignInteger(const nlohmann::json& value,std::uint64_t minimum,std::uint64_t maximum,const char* field) {
    if(!value.is_number_integer() || (!value.is_number_unsigned() && value.get<std::int64_t>()<0)
        || value<minimum || value>maximum)throw std::invalid_argument(std::string(field)+" requires integers in the declared ID/counter range.");
    return value.get<std::uint64_t>();
}
Ref<JFMWorkspaceStore> CampaignWorkspace() {
    if(auto store=campaignWorkspace.lock())return store;
    static auto store=CreateRef<JFMWorkspaceStore>();return store;
}
}
void ConfigureJFMCampaignServices(Ref<JFMWorkspaceStore> store,Path pythonRoot,Path outputRoot) {
    campaignWorkspace=store;campaignPythonRoot=pythonRoot.Empty()?ResolveJFMPythonRoot(ApplicationConfig{}):std::move(pythonRoot);campaignOutputRoot=std::move(outputRoot);
    RegisterJFMCampaignCommand(*FitCommands(),FitJobs(),std::move(store),campaignPythonRoot,campaignOutputRoot);
}
nlohmann::json RunJFMCampaignRequest(const nlohmann::json& request) {
    using Json=nlohmann::json;
    try {
        auto store=CampaignWorkspace();auto commands=FitCommands();auto jobs=FitJobs();
        if(campaignOutputRoot.Empty())campaignOutputRoot=Path::FromResolved(std::filesystem::temp_directory_path()/"sst-jfm-campaigns");
        if(campaignPythonRoot.Empty())campaignPythonRoot=ResolveJFMPythonRoot(ApplicationConfig{});
        RegisterJFMCampaignCommand(*commands,jobs,store,campaignPythonRoot,campaignOutputRoot);
        const auto operation=request.value("operation",std::string("status"));
        auto project=request.contains("project_id")?CampaignInteger(request.at("project_id"),1,UINT64_MAX,"project_id"):store->GetActiveProjectHandle();
        if(operation=="create" || operation=="preview") {
            for(const char* key:{"models","noise_percent","sample_counts","seeds"})
                if(!request.at(key).is_array())throw std::invalid_argument(std::string(key)+" requires an array.");
            for(const char* key:{"curves","curve_ids"})if(request.contains(key) && !request.at(key).is_array())
                throw std::invalid_argument(std::string(key)+" requires an array.");
            if(request.contains("curves")) {
                project=store->CreateTransientProject(request.value("name",std::string("Python campaign")));
                std::vector<JFMCharacteristicRecord> records;
                for(const auto& c:request.at("curves")) {
                    JFMCharacteristicRecord record;auto data=CreateRef<JFMCharacteristicData>();
                    data->voltage=c.at("voltage_V").get<std::vector<double>>();
                    if(c.contains("current_A"))data->current=c.at("current_A").get<std::vector<double>>();
                    if(c.contains("current_density_A_per_cm2"))data->currentDensity=c.at("current_density_A_per_cm2").get<std::vector<double>>();
                    if(!data->current.empty() && !data->currentDensity.empty())throw std::invalid_argument("Choose current_A or current_density_A_per_cm2.");
                    record.info.temperatureK=c.at("temperature_K").get<double>();record.info.name=c.value("name",std::string("Curve"));
                    record.info.columns={{"Voltage","V","voltage"},{"Current",data->current.empty()?"A/cm2":"A",data->current.empty()?"current_density":"current"}};
                    if(c.contains("initial_parameters")) {
                        JFMPrefitState pre;pre.modelId=c.value("model_id",std::string("SD-RsRsh"));pre.status="completed";
                        const auto range=c.at("fit_range_V").get<std::vector<double>>();
                        if(range.size()!=2 || !std::isfinite(range[0]) || !std::isfinite(range[1]) || range[0]>=range[1])throw std::invalid_argument("fit_range_V requires increasing bounds.");
                        pre.fitRange={0,data->voltage.size(),range[0],range[1],"manual"};
                        pre.manualLowerVoltage=range[0];pre.manualUpperVoltage=range[1];
                        for(const auto& [name,value]:c.at("initial_parameters").items()) {
                            const double v=value.get<double>();if(!std::isfinite(v))throw std::invalid_argument("Non-finite initial parameter.");
                            pre.parameters[name]={v,{},"manual",{}};
                        }
                        record.info.prefit=std::move(pre);
                    }
                    record.data=std::move(data);records.push_back(std::move(record));
                }
                const auto ids=store->AddCharacteristicRecords(project,std::move(records));
                store->SetSelectedCharacteristics(project,ids,ids.empty()?InvalidCharacteristicId:ids.front());
            }
        }
        if(!store->CaptureProjectState(project))throw std::invalid_argument("Unknown project_id.");
        if(operation=="create" || operation=="preview" || operation=="submit" || operation=="cancel" || operation=="resume" || operation=="purge_cache") {
            JFMCampaignRequest typed;typed.project=project;
            if(operation=="create" || operation=="preview") {
                typed.operation=operation=="create"?JFMCampaignOperation::Create:JFMCampaignOperation::Preview;
                auto& d=typed.definition;
                if(request.contains("chunk_size"))d.chunkSize=static_cast<int>(CampaignInteger(request.at("chunk_size"),1,1048576,"chunk_size"));
                if(request.contains("disk_budget_bytes"))d.diskBudgetBytes=CampaignInteger(request.at("disk_budget_bytes"),1,UINT64_MAX,"disk_budget_bytes");
                d.name=request.value("name",std::string("Campaign"));
                const auto type=request.value("type",std::string("measurement_bootstrap"));
                if(type=="measurement_bootstrap")d.type=JFMCampaignType::MeasurementBootstrap;
                else if(type=="noise_sensitivity")d.type=JFMCampaignType::NoiseSensitivity;
                else if(type=="known_truth_closure")d.type=JFMCampaignType::KnownTruthClosure;
                else throw std::invalid_argument("Unknown campaign type.");
                if(request.contains("curve_ids"))for(const auto& id:request.at("curve_ids"))d.curves.push_back(CampaignInteger(id,1,UINT64_MAX,"curve_ids"));
                else d.curves=store->CaptureProjectState(project)->selectedCharacteristicIds;
                for(const auto& model:request.at("models"))d.models.push_back({model.get<std::string>(),{}});
                d.noisePercent=request.at("noise_percent").get<std::vector<double>>();
                for(const auto& n:request.at("sample_counts")) {
                    d.sampleCounts.push_back(static_cast<int>(CampaignInteger(n,1,INT32_MAX,"sample_counts")));
                }
                for(const auto& seed:request.at("seeds")) {
                    d.seeds.push_back(static_cast<std::uint32_t>(CampaignInteger(seed,0,UINT32_MAX,"seeds")));
                }
                const auto backend=request.value("backend",std::string("cpu_fp64"));
                if(backend!="cpu_fp64" && backend!="gpu_fp64")throw std::invalid_argument("Backend must be cpu_fp64 or gpu_fp64; FP32 is experimental.");
                d.backend=backend=="gpu_fp64"?JFMCampaignBackend::GpuFp64:JFMCampaignBackend::CpuFp64;
                const auto output=request.value("output",std::string("parameter_samples"));
                if(output!="parameter_samples" && output!="summary_only")throw std::invalid_argument("Unknown output preset.");
                d.output=output=="summary_only"?JFMCampaignOutput::SummaryOnly:JFMCampaignOutput::ParameterSamples;
                auto& s=d.settings;s.recoveryStrategy=request.value("recovery_strategy",std::string("single_start"));s.fitMethod=request.value("method",std::string("lm"));s.objectiveMode=request.value("objective_mode",std::string("auto"));
                for(const char* key:{"fit_max_iterations","mc_max_iterations"})if(request.contains(key))(void)CampaignInteger(request.at(key),1,INT32_MAX,key);
                s.fitMaxIterations=request.value("fit_max_iterations",2500);s.monteCarloMaxIterations=request.value("mc_max_iterations",1500);
                std::string unit="A";
                if(!d.curves.empty())if(auto curve=store->FindCharacteristicRecord({project,d.curves.front()}))unit=JFMCampaignCurrentUnit(*curve);
                const std::string sigmaKey=unit=="A/cm2"?"sigma_absolute_A_per_cm2":unit=="A/m2"?"sigma_absolute_A_per_m2":"sigma_absolute_A";
                for(const char* key:{"sigma_absolute_A","sigma_absolute_A_per_cm2","sigma_absolute_A_per_m2"})
                    if(request.contains(key) && sigmaKey!=key)throw std::invalid_argument("Absolute noise floor units must match the curve current unit.");
                s.sigmaAbsolute=request.value(sigmaKey,0.0);s.objectiveSwitchK=request.value("objective_switch_k",3.0);
                s.monteCarloStartPerturbationPercent=request.value("start_perturbation_percent",5.0);
                if(request.contains("parameters"))for(const auto& [name,b]:request.at("parameters").items())
                    s.parameters[name]={b.at("minimum").get<double>(),b.at("maximum").get<double>(),b.value("free",true)};
            } else if(operation=="submit") {
                typed.operation=JFMCampaignOperation::Submit;typed.campaignId=request.at("campaign_id");typed.cellIds=request.value("cell_ids",std::vector<std::string>{});
            } else if(operation=="purge_cache") {
                typed.operation=JFMCampaignOperation::PurgeCache;typed.campaignId=request.at("campaign_id");
            } else {typed.operation=operation=="resume"?JFMCampaignOperation::Resume:JFMCampaignOperation::Cancel;typed.runIds=operation=="resume"?request.value("run_ids",std::vector<std::string>{}):request.at("run_ids").get<std::vector<std::string>>();}
            auto response=CreateRef<JFMCampaignResponse>();CommandContext context;context.Set("request",std::move(typed));context.Set("response",response);
            auto executed=commands->Execute(CommandID{JFMCampaignCommandId},std::move(context));
            if(!executed)return PythonBoundary::Failure(executed.Error());
            Json result={{"ok",true},{"project_id",project},{"campaign_id",response->campaignId},{"run_ids",response->runIds}};
            if(response->plan) {
                result["cells"]=Json::array();std::uint64_t draws=0;
                for(const auto& cell:response->plan->cells) {
                    const auto& input=*cell.input;draws+=input.settings.monteCarloSamples;
                    result["cells"].push_back({{"cell_id",cell.id},{"curve_id",input.characteristic.info.id},{"model_id",input.characteristic.info.prefit->modelId},
                        {"temperature_K",*input.characteristic.info.temperatureK},{"noise_percent",input.settings.monteCarloNoisePercent},
                        {"sample_count",input.settings.monteCarloSamples},{"seed",input.settings.monteCarloSeed},{"model_revision",input.modelRevision},{"rng_contract",input.rngContract}});
                }
                result["requested_draws"]=draws;result["prefix_reuse"]=false;
            }
            return result;
        }
        const auto snapshot=store->GetProjectSnapshot(project);
        if(operation=="status") {
            Json result={{"ok",true},{"project_id",project},{"runs",Json::array()},{"campaigns",Json::array()}};
            for(const auto& c:snapshot.campaigns)result["campaigns"].push_back({{"campaign_id",c->definition.id},{"name",c->definition.name},{"cell_count",c->cells.size()}});
            for(const auto& r:snapshot.analysisRuns) {
                if(request.contains("campaign_id") && request.at("campaign_id")!=r->campaignId)continue;
                result["runs"].push_back({{"run_id",r->id},{"attempt_id",r->attemptId},{"work_id",r->workId},{"campaign_id",r->campaignId},{"cell_id",r->cellId},
                    {"status",JFMRunStatusName(r->status)},{"attempted",r->attempted},{"durable",r->durable},{"running",r->running},{"committed_chunks",r->chunks.empty()?(r->chunk.committed?1:0):r->chunks.size()},{"reused_population_run_id",r->reusedPopulationRunId},{"requested",r->input->settings.monteCarloSamples},
                    {"job_id",r->jobId},{"backend",r->summary.backend},{"error",r->error},{"reused_point_run_id",r->reusedPointRunId},
                    {"sample_save_status",r->summary.sampleSaveStatus},{"sample_save_error",r->summary.sampleSaveError}});
            }
            return result;
        }
        if(operation=="results") {
            auto run=store->FindAnalysisRun(project,request.at("run_id").get<std::string>());
            if(!run)throw std::invalid_argument("Unknown run_id.");
            const auto unit=JFMCampaignCurrentUnit(run->input->characteristic);
            const bool density=unit!="A";
            const auto quantityKey=[&](const std::string& name){return ParameterField(name,density,false,unit=="A/m2"?"m2":"cm2");};
            Json result={{"ok",true},{"run_id",run->id},{"status",JFMRunStatusName(run->status)},{"accepted_count",run->summary.acceptedCount},
                {"sample_count",run->summary.sampleCount},{"backend",run->summary.backend},{"rng_contract",run->input->rngContract},
                {"seed",run->input->settings.monteCarloSeed},{"noise_percent",run->input->settings.monteCarloNoisePercent},
                {"temperature_K",*run->input->characteristic.info.temperatureK},{"error",run->error}};
            result["current_unit"]=unit;
            if(run->pointFit)for(const auto& [name,value]:run->pointFit->parameters)result["point_parameters"][quantityKey(name)]=value.value;
            if(request.value("include_samples",false)) {
                auto loaded=ReadJFMCampaignSamples(*run);
                if(!loaded)return PythonBoundary::Failure(loaded.Error());
                auto samples=*loaded;
                if(!samples)throw std::invalid_argument("Samples unavailable for this Run/output preset.");
                result["parameter_names"]=Json::array();for(const auto& name:samples->parameterNames)result["parameter_names"].push_back(quantityKey(name));
                result["samples"]=Json::array();
                for(std::size_t id=0;id<samples->samples.size();++id) {const auto& sample=samples->samples[id];
                    result["samples"].push_back({{"sample_id",id},{"parameters",sample.parameters},{"accepted",sample.accepted},{"solver_converged",sample.solverConverged},
                        {"restart_count",sample.restartCount},{"stop_reason",sample.stopReason},{"flat_directions",sample.flatDirections},{"objective_chi_squared",sample.objectiveChiSquared}});
                }
            }
            return result;
        }
        throw std::invalid_argument("Unknown campaign operation.");
    } catch(const std::exception& e){return PythonBoundary::Failure(MakeOperationError(ErrorCategory::Validation,e.what(),"JFM campaign","jfm.campaign.validation"));}
}

Result<JFMHeadlessFitResult> RunJFMTypedFit(JFMCharacteristicRecord record,const JFMFitMonteCarloSettings& settings,
    const Path& outputDirectory,const Path& exportDirectory) {
    try {
        if(!record.info.prefit || !record.data || !record.info.temperatureK || !std::isfinite(*record.info.temperatureK) || *record.info.temperatureK<=0)
            throw std::invalid_argument("Characteristic data, positive temperature and prefit are required");
        if(settings.fitMethod!="lm" && settings.fitMethod!="nm")throw std::invalid_argument("method must be lm or nm");
        if(settings.objectiveMode!="auto" && settings.objectiveMode!="isc_shift" && settings.objectiveMode!="signed_sigma" && settings.objectiveMode!="log_legacy")throw std::invalid_argument("Invalid objective mode");
        if(settings.recoveryStrategy!="single_start" && settings.recoveryStrategy!="local2_v1" && settings.recoveryStrategy!="hybrid_v1")throw std::invalid_argument("Invalid recovery strategy");
        if(settings.monteCarloSamples<0 || settings.fitMaxIterations<1 || settings.monteCarloMaxIterations<1
            || !std::isfinite(settings.monteCarloNoisePercent) || settings.monteCarloNoisePercent<0 || settings.monteCarloNoisePercent>100
            || !std::isfinite(settings.monteCarloStartPerturbationPercent) || settings.monteCarloStartPerturbationPercent<0 || settings.monteCarloStartPerturbationPercent>1000
            || !std::isfinite(settings.sigmaAbsolute) || settings.sigmaAbsolute<0 || !std::isfinite(settings.objectiveSwitchK) || settings.objectiveSwitchK<=0)
            throw std::invalid_argument("Invalid fit/MC iterations, sample count or noise settings");
        const auto names=JFMModelParameterNames(record.info.prefit->modelId);
        if(names.empty())throw std::invalid_argument("Unknown model_id");
        for(const auto& [name,bounds]:settings.parameters)
            if(std::find(names.begin(),names.end(),name)==names.end() || !std::isfinite(bounds.minimum) || !std::isfinite(bounds.maximum) || !(bounds.minimum<bounds.maximum))
                throw std::invalid_argument("Invalid parameter bounds: "+name);
        if(settings.saveSamples && outputDirectory.empty())throw std::invalid_argument("save_samples requires output_directory");
        auto store = CreateRef<JFMWorkspaceStore>(); const auto project = store->CreateProject("Headless fit");
        const auto ids = store->AddCharacteristicRecords(project, {record});
        const JFMCharacteristicRef ref{project, ids.at(0)};
        record = *store->FindCharacteristicRecord(ref);
        auto bus = CreateRef<EventBus>();
        JFMHeadlessFitResult result;
        std::optional<StructuredError> failure;
        auto failed = [&](const auto& event) { failure=MakeOperationError(ErrorCategory::Validation,event.error,"JFM","jfm.fit.failed"); };
        auto fitDone=bus->Subscribe<FitCompleted>([&](const FitCompleted& event){result.fit=event.state;});
        auto fitFailed=bus->Subscribe<FitFailed>(failed);
        auto mcDone=bus->Subscribe<MonteCarloCompleted>([&](const MonteCarloCompleted& event){result.monteCarlo=event.state;result.samples=event.result;});
        bool saveFinished=!settings.saveSamples;
        auto saved=bus->Subscribe<MonteCarloSamplesSaved>([&](const auto& event) {
            saveFinished=true; result.monteCarlo.sampleSaveStatus=event.status;
            if (!event.error.empty()) result.saveError=SST::MakeOperationError(event.status=="cancelled" ? ErrorCategory::Cancelled : ErrorCategory::IO,event.error,"JFM","jfm.mc.save");
        });
        auto mcFailed = bus->Subscribe<MonteCarloFailed>(failed);
        Ref<IJob> job;
        if (settings.monteCarloSamples == 0) {
            auto queue = CreateRef<JFMFitWorkQueue>();
            (void)queue->Enqueue({{ref, store->BeginFit(ref), record, settings, false}});
            job = CreateRef<JFMFitJob>(bus, store, queue);
        } else {
            JFMFitState fit; fit.modelId = record.info.prefit->modelId; fit.status = "completed"; fit.parameters = record.info.prefit->parameters;fit.recoveryStrategy=settings.recoveryStrategy;
            if (!store->ApplyFitResult(ref, store->BeginFit(ref), fit, {})) throw std::runtime_error("Cannot initialize Monte Carlo fit");
            auto queue = CreateRef<JFMMonteCarloWorkQueue>();
            const auto output = outputDirectory;
            (void)queue->Enqueue({{ref, store->BeginMonteCarlo(ref), record, *record.info.prefit, fit, settings, output}});
            job = CreateRef<JFMMonteCarloJob>(bus, store, queue);
        }
        auto jobs=FitJobs(); auto commands=FitCommands(); auto id=CreateRef<JobId>(0);
        const CommandID command{"jfm.fit"};
        if (!commands->HasCommand(command)) {
            auto registered = commands->Register({command, "Fit JFM characteristic", "JFM", "Submit a prepared fit job.", {}, CommandFlags::HiddenFromPalette | CommandFlags::AsyncCapable},
                [](CommandContext &context) {
                    auto *jobs=context.TryGet<JobSystem *>("jobs"); auto *job=context.TryGet<Ref<IJob>>("job");
                    auto *id=context.TryGet<Ref<JobId>>("job_id");
                    if (!jobs || !*jobs || !job || !id) throw std::invalid_argument("Missing JFM fit context");
                    return CreateUnique<SubmitFitCommand>(**jobs,*job,*id);
                });
            if (!registered) throw std::runtime_error(registered.Error().technicalDetails);
        }
        CommandContext context; context.Set("jobs",jobs.get()); context.Set("job",job); context.Set("job_id",id);
        auto submitted = commands->Execute(command, std::move(context));
        if (!submitted || !*id) throw std::runtime_error("Fit submission failed");
        while (true) {
            const auto status = jobs->GetJob(*id);
            if (!status) throw std::runtime_error("Fit job disappeared");
            if (status->status == JobStatus::Completed) break;
            if (status->status == JobStatus::Failed || status->status == JobStatus::Cancelled)
            {
                bus->ProcessQueue();
                auto error=SST::JobError(*status);
                error.code=error.category==SST::ErrorCategory::Cancelled ? "jfm.fit.cancelled" : error.category==SST::ErrorCategory::TimedOut ? "jfm.fit.timeout" : error.category==SST::ErrorCategory::Partial ? "jfm.fit.partial" : "jfm.fit.failed";
                error.userMessage=SST::OperationErrorSummary(error);
                failure=std::move(error);
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        bus->ProcessQueue();
        while (!saveFinished && settings.monteCarloSamples>0 && !failure) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1)); bus->ProcessQueue();
        }
        if (!exportDirectory.empty() && result.samples) {
            auto exportId=CreateRef<JobId>(0);
            CommandContext exportContext; exportContext.Set("jobs",jobs.get()); exportContext.Set("job_id",exportId);
            Ref<IJob> exportJob=CreateRef<JFMMonteCarloSaveJob>(bus,ref,0,exportDirectory,result.samples,true,settings.monteCarloNoisePercent);
            exportContext.Set("job",exportJob);
            if (!commands->Execute(command,std::move(exportContext)) || !*exportId) throw std::runtime_error("MC export submission failed");
            result.exportOk=true;
            while (true) {
                const auto status=jobs->GetJob(*exportId);
                if (!status) throw std::runtime_error("MC export job disappeared");
                if (status->status==JobStatus::Completed) break;
                if (status->status==JobStatus::Failed || status->status==JobStatus::Cancelled) {
                    auto error=SST::JobError(*status); error.code="jfm.mc.export";
                    result.exportOk=false; result.exportError=std::move(error);
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            result.exportJob=*exportId;
        }
        result.error=std::move(failure);
        result.project=project;result.characteristic=ref.characteristic;result.job=*id;
        return result;
    } catch(const std::invalid_argument& e) {return MakeOperationError(ErrorCategory::Validation,e.what(),"JFM","jfm.fit.validation");}
      catch(const std::exception& e) {return MakeOperationError(ErrorCategory::Internal,e.what(),"JFM","jfm.fit.failed");}
}

namespace {
nlohmann::json HeadlessFitJson(const JFMHeadlessFitResult& value) {
    using Json=nlohmann::json;
    auto objectiveJson=[](const JFMObjectiveSummary& o)->Json {return {{"mode",o.mode},{"shift_A",o.shift},{"sigma_abs_A",o.sigmaAbsolute},{"sigma_rel",o.sigmaRelative},
        {"switch_k",o.switchK},{"linear_points",o.linearPoints},{"log_points",o.logPoints}};};
    Json result;
    if(value.error)result=PythonBoundary::Failure(*value.error);
    else if(!value.samples) {
        const auto& f=value.fit;Json parameters=Json::object();for(const auto& [name,p]:f.parameters)parameters[name]=p.value;
        result={{"ok",true},{"parameters",parameters},{"chi_squared",f.chiSquared},{"reduced_chi_squared",f.reducedChiSquared},{"iterations",f.iterations},
            {"fit_method",f.fitMethod},{"accepted",f.accepted},{"converged",f.converged},{"stop_reason",f.stopReason},{"flat_directions",f.flatDirections},
            {"restart_count",f.restartCount},{"lm_status",f.lmStatus},{"backend",f.backend},{"objective",objectiveJson(f.objective)}};
    } else {
        const auto& mc=*value.samples;const auto& state=value.monteCarlo;Json samples=Json::array(),quality=Json::array();
        for(std::size_t i=0;i<mc.samples.size();++i) {
            const auto& s=mc.samples[i];samples.push_back({{"sample_id",i},{"parameters",s.parameters},{"chi_squared",s.chiSquared},
                {"objective_chi_squared",s.objectiveChiSquared},{"linear_points",s.linearPoints},{"log_points",s.logPoints},{"reduced_chi_squared",s.reducedChiSquared},
                {"accepted",s.accepted},{"converged",s.solverConverged},{"solver_converged",s.solverConverged},{"stop_reason",s.stopReason},{"fit_method",s.fitMethod},
                {"restart_count",s.restartCount},{"lm_status",s.lmStatus},{"flat_directions",s.flatDirections},{"iterations",s.iterations},{"sample_backend",s.usedGpu?"cuda":"cpu"}});
        }
        for(const auto& q:mc.uncertainty)quality.push_back({{"quality",JFMUncertaintyQualityName(q.quality)},{"draws",q.sampleCount},{"finite",q.finiteCount},
            {"lower_bound",q.lowerBoundCount},{"upper_bound",q.upperBoundCount},{"non_stationary",q.nonStationaryCount},{"conductance",q.conductance},
            {"mean",q.mean},{"sd",q.standardDeviation},{"quantiles",q.quantiles},{"resistance_lower_limit",q.resistanceLowerLimit?Json(*q.resistanceLowerLimit):Json(nullptr)}});
        Json noisy=Json::array();for(std::size_t i=0;i<mc.samples.size();++i)for(double v:JFMMonteCarloNoisyCurve(mc,i))noisy.push_back(v);
        result={{"ok",true},{"samples",std::move(samples)},{"uncertainty",std::move(quality)},{"parameter_names",mc.parameterNames},{"voltage_V",mc.voltage},
            {"ideal_current_A",mc.idealCurrent},{"noisy_current_A",std::move(noisy)},{"total_ms",state.totalMilliseconds},{"accepted_count",state.acceptedCount},
            {"converged_count",state.convergedCount},{"backend",state.backend},{"warnings",state.warnings},{"objective",objectiveJson(state.objective)},
            {"sigma_current_A",mc.currentSigma},{"free_parameter_count",mc.freeParameterCount},{"fit_dof",static_cast<int>(mc.voltage.size())-mc.freeParameterCount},
            {"sample_save_status",state.sampleSaveStatus},{"sample_directory",state.outputPath.Utf8()}};
        if(value.saveError)result["sample_save_error"]=PythonBoundary::Failure(*value.saveError)["error"];
    }
    if(value.exportJob){result["export_job_id"]=value.exportJob;result["export_ok"]=value.exportOk;}
    if(value.exportError)result["sample_export_error"]=PythonBoundary::Failure(*value.exportError)["error"];
    result["project_id"]=value.project;result["characteristic_id"]=value.characteristic;result["job_id"]=value.job;
    return result;
}
}

nlohmann::json RunJFMFitRequest(const nlohmann::json &request) {
    using Json = nlohmann::json;
    try {
        const std::string method = request.value("method", "lm");
        if (method != "lm" && method != "nm") throw std::invalid_argument("method must be lm or nm");
        auto data = CreateRef<JFMCharacteristicData>();
        data->voltage = request.at("voltage_V").get<std::vector<double>>();
        data->current = request.at("current_A").get<std::vector<double>>();
        if (data->voltage.size() != data->current.size() || data->voltage.empty())
            throw std::invalid_argument("voltage_V and current_A require equal nonzero lengths");
        const double temperature = request.at("temperature_K");
        if (!std::isfinite(temperature) || temperature <= 0) throw std::invalid_argument("temperature_K must be positive");
        JFMCharacteristicRecord record;
        record.info.name = request.value("name", "Headless fit"); record.info.temperatureK = temperature; record.data = data;
        record.info.prefit = JFMPrefitState{};
        auto &pre = *record.info.prefit;
        pre.modelId = request.at("model_id"); pre.status = "completed";
        const auto &names = JFMModelParameterNames(pre.modelId);
        if (names.empty()) throw std::invalid_argument("Unknown model_id");
        for (auto name : names) {
            const auto key = std::string(name);
            double value = request.at("parameters").at(key);
            if (!std::isfinite(value)) throw std::invalid_argument("Non-finite parameter: "+key);
            pre.parameters[key] = {value, std::nullopt, "headless", {}};
        }
        auto limits = std::minmax_element(data->voltage.begin(), data->voltage.end());
        const auto range = request.value("fit_range_V", std::vector<double>{*limits.first, *limits.second});
        if (range.size() != 2) throw std::invalid_argument("fit_range_V requires two values");
        pre.fitRange = {0, data->voltage.size(), range[0], range[1], "headless"};
        JFMFitMonteCarloSettings settings;
        settings.objectiveMode = request.value("objective_mode", "auto");
        if (settings.objectiveMode != "auto" && settings.objectiveMode != "isc_shift" && settings.objectiveMode != "signed_sigma" && settings.objectiveMode != "log_legacy")
            throw std::invalid_argument("objective_mode must be auto, isc_shift, signed_sigma or log_legacy");
        settings.sigmaAbsolute = request.value("sigma_abs_A", 0.0);
        settings.objectiveSwitchK = request.value("objective_switch_k", 3.0);
        if (!std::isfinite(settings.sigmaAbsolute) || settings.sigmaAbsolute < 0 || !std::isfinite(settings.objectiveSwitchK) || settings.objectiveSwitchK <= 0)
            throw std::invalid_argument("sigma_abs_A must be nonnegative and objective_switch_k positive, both finite");
        settings.recoveryStrategy = request.value("recovery_strategy",std::string("single_start"));
        if(settings.recoveryStrategy!="single_start" && settings.recoveryStrategy!="local2_v1" && settings.recoveryStrategy!="hybrid_v1") throw std::invalid_argument("Invalid recovery strategy.");
        settings.fitMethod = method; settings.preferGpu = request.value("backend", "cpu") == "cuda";
        if (request.value("backend", "cpu") != "cpu" && request.value("backend", "cpu") != "cuda")
            throw std::invalid_argument("backend must be cpu or cuda");
        settings.useCpuWithGpu = request.value("use_cpu_with_gpu", true);
        settings.fitMaxIterations = settings.monteCarloMaxIterations = request.value("max_iterations", 2500);
        if (settings.fitMaxIterations < 1) throw std::invalid_argument("max_iterations must be positive");
        settings.monteCarloSamples = request.value("samples", 0);
        if (settings.monteCarloSamples < 0) throw std::invalid_argument("samples must be nonnegative");
        settings.monteCarloNoisePercent = request.value("noise_percent", 1.0);
        settings.monteCarloStartPerturbationPercent = request.value("start_perturbation_percent", 5.0);
        const auto seed = request.value("seed", Json(42));
        if (!seed.is_number_integer() || seed.get<std::uint64_t>() > std::numeric_limits<std::uint32_t>::max())
            throw std::invalid_argument("seed must be an integer in [0, 4294967295]");
        settings.monteCarloSeed = seed.get<std::uint32_t>();
        if (!std::isfinite(settings.monteCarloNoisePercent) || settings.monteCarloNoisePercent < 0 || settings.monteCarloNoisePercent > 100
            || !std::isfinite(settings.monteCarloStartPerturbationPercent) || settings.monteCarloStartPerturbationPercent < 0 || settings.monteCarloStartPerturbationPercent > 1000)
            throw std::invalid_argument("noise_percent must be in [0, 100] and start_perturbation_percent in [0, 1000]");
        settings.autoCalibrateGpuSimplexIterations = false; settings.saveSamples = request.value("save_samples",false);
        const auto exportDirectory=request.value("export_samples_tsv_directory",std::string{});
        if (settings.monteCarloSamples==0 && (settings.saveSamples || !exportDirectory.empty()))
            throw std::invalid_argument("MC sample persistence and export require samples > 0");
        if (settings.saveSamples && request.value("output_directory",std::string{}).empty())
            throw std::invalid_argument("save_samples requires output_directory");
        for (const auto &[name, bound] : request.value("bounds", Json::object()).items()) {
            if (std::find(names.begin(), names.end(), name) == names.end()) throw std::invalid_argument("Unknown bound parameter: "+name);
            const double lo = bound.at(0), hi = bound.at(1);
            if (!std::isfinite(lo) || !std::isfinite(hi) || lo >= hi) throw std::invalid_argument("Invalid bounds for "+name);
            settings.parameters[name] = {lo, hi, true};
        }
        const auto fixed = request.value("fixed_parameters", std::vector<std::string>{});
        for (const auto &name : fixed) {
            if (std::find(names.begin(), names.end(), name) == names.end()) throw std::invalid_argument("Unknown fixed parameter: "+name);
            if (!settings.parameters.contains(name)) {
                const double v = pre.parameters.at(name).value;
                settings.parameters[name] = {std::nextafter(v, -INFINITY), std::nextafter(v, INFINITY), false};
            } else settings.parameters[name].monteCarloFree = false;
        }
        auto typed=RunJFMTypedFit(std::move(record),settings,
            Path::FromResolved(std::filesystem::u8path(request.value("output_directory",std::string{}))),
            Path::FromResolved(std::filesystem::u8path(exportDirectory)));
        return typed ? HeadlessFitJson(*typed) : PythonBoundary::Failure(typed.Error());
    } catch (const std::invalid_argument &e) {
        return SST::PythonBoundary::Failure(SST::MakeOperationError(SST::ErrorCategory::Validation,e.what(),"JFM","jfm.fit.validation"));
    } catch (const Json::exception &e) {
        return SST::PythonBoundary::Failure(SST::MakeOperationError(SST::ErrorCategory::Validation,e.what(),"JFM","jfm.fit.validation"));
    } catch (const std::exception &e) {
        return SST::PythonBoundary::Failure(SST::MakeOperationError(SST::ErrorCategory::Internal,e.what(),"JFM","jfm.fit.failed"));
    }
}
}

#if DS_PYTHON_CAPI_AVAILABLE
#include "ScientificRuntime/Python/PythonInterpreter.hpp"

#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/array.h>
#include "Core/Presentation/PythonConsolePanel.hpp"
#include <sst/plotlab/host/PlotTransferPython.hpp>
#include "sst/plotlab/host/PlotEditingPython.hpp"
#include "Presentation/JFMPlotDocument.hpp"
#include <nanobind/stl/optional.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/unordered_map.h>
#include <nanobind/stl/vector.h>
#endif

#if DS_PYTHON_CAPI_AVAILABLE
namespace nb = nanobind;

namespace {
// The legacy dict contract maps objects directly; native arrays bypass this compatibility adapter.
nlohmann::json LegacyFitInput(nb::handle value) {
    using Json=nlohmann::json;
    if(value.is_none())return nullptr;
    if(nb::isinstance<nb::bool_>(value))return nb::cast<bool>(value);
    if(nb::isinstance<nb::int_>(value))return nb::cast<std::int64_t>(value);
    if(nb::isinstance<nb::float_>(value)) {
        const auto number=nb::cast<double>(value);if(!std::isfinite(number))throw std::invalid_argument("Nonfinite request number");return number;
    }
    if(nb::isinstance<nb::str>(value))return nb::cast<std::string>(value);
    if(nb::isinstance<nb::dict>(value)) {
        auto out=Json::object();for(auto [key,item]:nb::borrow<nb::dict>(value))out[nb::cast<std::string>(key)]=LegacyFitInput(item);return out;
    }
    if(nb::isinstance<nb::list>(value) || nb::isinstance<nb::tuple>(value)) {
        auto out=Json::array();for(auto item:nb::borrow<nb::sequence>(value))out.push_back(LegacyFitInput(item));return out;
    }
    throw std::invalid_argument("Legacy fit expects scalar settings and lists; use fit_native for NumPy arrays");
}
nb::object LegacyFitOutput(const nlohmann::json& value) {
    if(value.is_object()){nb::dict out;for(const auto& [key,item]:value.items())out[nb::str(key.c_str())]=LegacyFitOutput(item);return out;}
    if(value.is_array()){nb::list out;for(const auto& item:value)out.append(LegacyFitOutput(item));return out;}
    if(value.is_boolean())return nb::bool_(value.get<bool>());
    if(value.is_number_unsigned())return nb::int_(value.get<std::uint64_t>());
    if(value.is_number_integer())return nb::int_(value.get<std::int64_t>());
    if(value.is_number_float()){const auto number=value.get<double>();return std::isfinite(number)?nb::object(nb::float_(number)):nb::none();}
    if(value.is_string())return nb::str(value.get_ref<const std::string&>().c_str());
    return nb::none();
}
}

NB_MODULE(sst_jfm, module)
{
    using namespace SST;
    SST::PlotEditingPython::Bind<SST::Prototypes::JFM::JFMPlotDocument>(module);
	using namespace SST::Prototypes::JFM;
    nb::enum_<JFMUncertaintyQuality>(module,"UncertaintyQuality")
        .value("ok",JFMUncertaintyQuality::Ok).value("boundary",JFMUncertaintyQuality::Boundary)
        .value("multimodal",JFMUncertaintyQuality::Multimodal).value("weak",JFMUncertaintyQuality::Weak);
    nb::class_<JFMParameterUncertainty>(module,"ParameterUncertainty")
        .def_ro("quality",&JFMParameterUncertainty::quality).def_ro("draws",&JFMParameterUncertainty::sampleCount)
        .def_ro("finite_count",&JFMParameterUncertainty::finiteCount).def_ro("lower_bound_count",&JFMParameterUncertainty::lowerBoundCount)
        .def_ro("upper_bound_count",&JFMParameterUncertainty::upperBoundCount).def_ro("non_stationary_count",&JFMParameterUncertainty::nonStationaryCount)
        .def_ro("conductance",&JFMParameterUncertainty::conductance).def_ro("mean",&JFMParameterUncertainty::mean)
        .def_ro("sd",&JFMParameterUncertainty::standardDeviation).def_ro("quantiles",&JFMParameterUncertainty::quantiles)
        .def_ro("resistance_lower_limit",&JFMParameterUncertainty::resistanceLowerLimit);
    nb::class_<JFMParameterSolverSetting>(module,"ParameterSolverSetting")
        .def(nb::init<>()).def_rw("minimum",&JFMParameterSolverSetting::minimum).def_rw("maximum",&JFMParameterSolverSetting::maximum)
        .def_rw("free",&JFMParameterSolverSetting::monteCarloFree);
    nb::class_<JFMFitMonteCarloSettings>(module,"FitSettings")
        .def(nb::init<>()).def_rw("method",&JFMFitMonteCarloSettings::fitMethod).def_rw("recovery",&JFMFitMonteCarloSettings::recoveryStrategy)
        .def_rw("objective",&JFMFitMonteCarloSettings::objectiveMode).def_rw("sigma_abs_A",&JFMFitMonteCarloSettings::sigmaAbsolute)
        .def_rw("switch_k",&JFMFitMonteCarloSettings::objectiveSwitchK).def_rw("fit_iterations",&JFMFitMonteCarloSettings::fitMaxIterations)
        .def_rw("mc_iterations",&JFMFitMonteCarloSettings::monteCarloMaxIterations).def_rw("samples",&JFMFitMonteCarloSettings::monteCarloSamples)
        .def_rw("noise_percent",&JFMFitMonteCarloSettings::monteCarloNoisePercent).def_rw("start_perturbation_percent",&JFMFitMonteCarloSettings::monteCarloStartPerturbationPercent)
        .def_rw("seed",&JFMFitMonteCarloSettings::monteCarloSeed).def_rw("prefer_gpu",&JFMFitMonteCarloSettings::preferGpu)
        .def_rw("use_cpu_with_gpu",&JFMFitMonteCarloSettings::useCpuWithGpu).def_rw("save_samples",&JFMFitMonteCarloSettings::saveSamples)
        .def_rw("parameters",&JFMFitMonteCarloSettings::parameters);
    nb::class_<JFMMonteCarloResult>(module,"MonteCarloResult")
        .def_ro("parameter_names",&JFMMonteCarloResult::parameterNames).def_ro("uncertainty",&JFMMonteCarloResult::uncertainty)
        .def_prop_ro("parameter_fields",[](const JFMMonteCarloResult& r){std::vector<std::string> fields;for(const auto& name:r.parameterNames)fields.push_back(ParameterField(name,false,false));return fields;})
        .def_prop_ro("parameters",[](const JFMMonteCarloResult& r) {
            // Samples own separate vectors, so this explicitly requested matrix is one packed copy.
            auto* values=new std::vector<double>;values->reserve(r.samples.size()*r.parameterNames.size());
            for(const auto& sample:r.samples)values->insert(values->end(),sample.parameters.begin(),sample.parameters.end());
            nb::capsule owner(values,[](void* p)noexcept{delete static_cast<std::vector<double>*>(p);});
            return nb::ndarray<nb::numpy,const double>(values->data(),{r.samples.size(),r.parameterNames.size()},owner);
        },nb::rv_policy::reference);
    nb::class_<JFMHeadlessFitResult>(module,"NativeFitResult")
        .def_ro("fit",&JFMHeadlessFitResult::fit).def_ro("job_id",&JFMHeadlessFitResult::job)
        .def_prop_ro("monte_carlo",[](const JFMHeadlessFitResult& r){return r.samples.get();},nb::rv_policy::reference_internal);
    module.def("fit_native",[](nb::ndarray<nb::numpy,const double,nb::ndim<1>,nb::c_contig> voltage,
        nb::ndarray<nb::numpy,const double,nb::ndim<1>,nb::c_contig> current,double temperature,const std::string& model,
        const std::unordered_map<std::string,double>& parameters,const JFMFitMonteCarloSettings& settings,const std::string& output) {
        if(voltage.size()!=current.size() || voltage.size()==0)throw nb::value_error("jfm.fit.validation: equal nonempty voltage_V/current_A arrays required");
        JFMCharacteristicRecord record;auto data=CreateRef<JFMCharacteristicData>();
        data->voltage.assign(voltage.data(),voltage.data()+voltage.size());data->current.assign(current.data(),current.data()+current.size());record.data=std::move(data);
        record.info.temperatureK=temperature;record.info.prefit=JFMPrefitState{};auto& pre=*record.info.prefit;pre.modelId=model;pre.status="completed";
        const auto names=JFMModelParameterNames(model);if(names.empty())throw nb::value_error("jfm.fit.validation: unknown model_id");
        for(const auto& name:names) {const auto it=parameters.find(std::string(name));if(it==parameters.end() || !std::isfinite(it->second))throw nb::value_error("jfm.fit.validation: missing or nonfinite parameter");pre.parameters[std::string(name)]={it->second,{},"headless",{}};}
        const auto limits=std::minmax_element(record.data->voltage.begin(),record.data->voltage.end());pre.fitRange={0,voltage.size(),*limits.first,*limits.second,"headless"};
        Result<JFMHeadlessFitResult> result=MakeOperationError(ErrorCategory::Internal,"Not submitted","JFM","jfm.fit.failed");
        {nb::gil_scoped_release release;result=RunJFMTypedFit(std::move(record),settings,Path::FromResolved(std::filesystem::u8path(output)));}
        if(!result || result->error) {const auto& error=!result?result.Error():*result->error;const auto message=error.code+": "+error.technicalDetails;if(error.category==ErrorCategory::Validation)throw nb::value_error(message.c_str());throw std::runtime_error(message);}
        return std::move(*result);
    },"Typed command/job fit. parameters/settings use stable internal IDs (I0, A, Rs, Rsh, alpha, Rsh2, I_ph) in A, V, ohm and V^alpha/A. MC quantiles p2.5/16/50/84/97.5 and sd describe spread, not calibrated CI. Shunts use 1/R >= 0; resistance_lower_limit=1/G(p97.5). The requested parameter matrix is one explicit immutable NumPy copy.",
        nb::arg("voltage_V"),nb::arg("current_A"),nb::arg("temperature_K"),nb::arg("model_id"),nb::arg("parameters"),nb::arg("settings"),nb::arg("output_directory")="");
	module.attr("schema_version") = JFMProjectSchemaVersion;
    module.def("console",[](const std::string& source) {
        auto jobs=FitJobs();auto commands=FitCommands();
        auto job=SST::CreateRef<SST::ConsoleJob>();job->source=source;
        const auto result=SST::SubmitPythonConsole(*commands,jobs,job);
        if(!result)throw std::runtime_error(result.Error().userMessage);
        const auto id=*result;
        {nb::gil_scoped_release release;for(;;){auto state=jobs->TryGetStatus(id);if(!state || *state==SST::JobStatus::Completed || *state==SST::JobStatus::Failed || *state==SST::JobStatus::Cancelled)break;std::this_thread::sleep_for(std::chrono::milliseconds(1));}}
        const auto status=jobs->GetJob(id);if(!status || status->status!=SST::JobStatus::Completed)throw std::runtime_error(status?status->errorMessage:"Console job disappeared");
        return job->output;
    });
    SST::PlotTransferPython::Bind(module,FitJobs,FitCommands);

    nb::class_<JFMImportOptions>(module,"JFMImportOptions")
        .def(nb::init<>())
        .def_rw("series_layout",&JFMImportOptions::seriesLayout)
        .def_rw("split_forward_reverse",&JFMImportOptions::splitForwardReverse)
        .def_rw("series_temperatures_K",&JFMImportOptions::seriesTemperaturesK);
    module.def("hzb_import_profile",[]{return nb::module_::import_("json").attr("loads")(sst::plotlab::edges::importRecipeJson(sst::plotlab::hzbImportRecipe()).dump());});
    module.def("detect_series",[](const std::string& path) {
        const auto result=ImportNativeDat({SST::Path{path}}, {}, {});
        if(!result) throw std::runtime_error(result.Error().technicalDetails);
        nb::dict detected; nb::list series;
        for(const auto& curve:result->characteristics) {
            nb::dict item;
            item["key"]=curve.info.sourceRecordKey;item["label"]=curve.info.name;
            item["temperature_K"]=nb::cast(curve.info.temperatureK);item["temperature_source"]=curve.info.temperatureSource;
            item["direction"]=curve.info.sweep.direction;series.append(item);
            detected["layout"]=curve.info.importOptions.seriesLayout;
        }
        detected["series"]=series;return detected;
    },nb::arg("path"));
    module.def("import_series",[](const std::string& path,const std::string& layout,bool split,
                                  const std::unordered_map<std::string,double>& temperatures,nb::object profile,const std::string& parser,const std::string& scriptPath,nb::object replayRequest) {
        using Json=nlohmann::json;
        const auto request=replayRequest.is_none()?Json::object():Json::parse(nb::cast<std::string>(nb::module_::import_("json").attr("dumps")(replayRequest,nb::arg("allow_nan")=false)));
        auto bus=SST::CreateRef<SST::EventBus>();std::vector<JFMCharacteristicRecord> records;std::vector<ImportCompleted> batches;std::string failure;
        auto completed=bus->Subscribe<ImportCompleted>([&](const auto& event){
            records.insert(records.end(),event.characteristics.begin(),event.characteristics.end());
            if(!event.characteristics.empty())batches.push_back(event);
        });
        auto failed=bus->Subscribe<ImportFailed>([&](const auto& event){failure=event.error;});
        JFMImportOptions options;options.seriesLayout=layout;options.splitForwardReverse=split;options.parser=parser;options.customScriptPath=scriptPath;
        if(!profile.is_none())options.measurementProfile=sst::plotlab::edges::importRecipeFromJson(nlohmann::json::parse(nb::cast<std::string>(nb::module_::import_("json").attr("dumps")(profile,nb::arg("allow_nan")=false))));
        for(const auto& [key,t]:temperatures) options.seriesTemperaturesK[path+"|"+key]=t;
        if(request.contains("options"))options=ImportEdge::Options(request.at("options"));
        std::vector<Path> paths;
        if(request.contains("paths"))for(const auto& p:request.at("paths"))paths.emplace_back(p.get<std::string>());
        else paths.emplace_back(path);
        if(paths.empty() || std::any_of(paths.begin(),paths.end(),[](const auto& p){return p.Empty();}))throw std::invalid_argument("Provide import source paths.");
        auto store=CampaignWorkspace();
        const auto project=request.value("project_id",store->GetActiveProjectHandle());
        if(!store->CaptureProjectState(project))throw std::invalid_argument("Unknown project_id.");
        auto jobs=FitJobs();auto commands=FitCommands();
        if(!commands->HasCommand(CommandID{JFMImportApplyCommandId}))RegisterJFMCommands({bus,commands,CreateRef<KeymapResolver>(),store,CreateRef<JFMUserSettingsStore>(Path{}),CreateRef<JFMImportDialogState>()});
        const auto target=request.value("target_series_id",std::string{});
        SST::Ref<SST::IJob> job=SST::CreateRef<JFMImportJob>(bus,std::move(paths),request.value("recursive",false),target.empty()?JFMImportPlacement::NewSeries:JFMImportPlacement::ExistingSeries,target,ResolveJFMPythonRoot(SST::ApplicationConfig{}),options);
        {
            nb::gil_scoped_release release;
            RunImportJob(job,jobs,commands);
            bus->ProcessQueue();
        }
        if(failure.empty() && !batches.empty()) {
            for(auto& batch:batches) {
                batch.project=project;
                if(request.contains("series_name"))batch.seriesName=request.at("series_name").get<std::string>();
                if(request.contains("group_path"))batch.groupPath=request.at("group_path").get<std::vector<std::string>>();
            }
            CommandContext publish;publish.Set("project",project);publish.Set("batches",std::move(batches));publish.Set("fit_after_import",false);
            publish.Set("target_group_id",request.value("target_group_id",std::string{}));
            auto applied=commands->Execute(CommandID{JFMImportApplyCommandId},std::move(publish));
            if(!applied)failure=applied.Error().technicalDetails;
            else {
                records.clear();for(const auto id:store->CaptureProjectState(project)->selectedCharacteristicIds)
                    if(auto record=store->FindCharacteristicRecord({project,id}))records.push_back(std::move(*record));
            }
        }
        nb::dict result;result["project_id"]=project;result["ok"]=failure.empty();result["error_code"]=failure.empty()?"":"jfm.import.failed";
        result["error"]=failure;nb::list series;
        for(const auto& record:records) {
            nb::dict item;item["characteristic_id"]=record.info.id;item["key"]=record.info.sourceRecordKey;item["name"]=record.info.name;
            item["temperature_K"]=nb::cast(record.info.temperatureK);item["temperature_source"]=record.info.temperatureSource;
            item["voltage_V"]=record.data->voltage;item["current_A"]=record.data->current;
            item["metadata"]=nb::module_::import_("json").attr("loads")(sst::plotlab::edges::metadataJson(record.info.importMetadata).dump());series.append(item);
        }
        result["series"]=series;return result;
    },nb::arg("path"),nb::arg("layout")="auto",nb::arg("split_forward_reverse")=true,
      nb::arg("temperatures_K")=std::unordered_map<std::string,double>{},nb::arg("profile")=nb::none(),nb::arg("parser")="auto",nb::arg("script_path")="",nb::arg("request")=nb::none());
    module.def("import_data",[](nb::dict request){return nb::module_::import_("sst_jfm").attr("import_series")("",nb::arg("request")=request);},nb::arg("request"));
    module.def("new_import_project",[](const std::string& name){return CampaignWorkspace()->CreateProject(name);},nb::arg("name")="Python import");
    module.def("import_history",[](std::optional<ProjectHandle> handle) {
        auto store=CampaignWorkspace();const auto project=store->GetProjectSnapshot(handle.value_or(store->GetActiveProjectHandle()));
        return ImportHistoryAsPython(project);
    },nb::arg("project_id")=nb::none());
    module.def("reimport",[](nb::dict input) {
        using Json=nlohmann::json;
        const auto request=Json::parse(nb::cast<std::string>(nb::module_::import_("json").attr("dumps")(input,nb::arg("allow_nan")=false)));
        auto store=CampaignWorkspace();auto commands=FitCommands();auto jobs=FitJobs();auto bus=CreateRef<EventBus>();
        if(!commands->HasCommand(CommandID{JFMReimportApplyCommandId}))RegisterJFMCommands({bus,commands,CreateRef<KeymapResolver>(),store,CreateRef<JFMUserSettingsStore>(Path{}),CreateRef<JFMImportDialogState>()});
        const auto project=request.value("project_id",store->GetActiveProjectHandle());const auto snapshot=store->CaptureProjectState(project);
        if(!snapshot)throw std::invalid_argument("Unknown project_id.");
        auto job=CreateRef<JFMReimportJob>(Ref<EventBus>{},project,*snapshot,request.value("selection",std::vector<CharacteristicId>{}),ResolveJFMPythonRoot(ApplicationConfig{}));
        {nb::gil_scoped_release release;RunImportJob(job,jobs,commands);}
        const auto plan=job->result;nb::dict result;nb::list diffs;
        result["ok"]=plan->errors.empty();result["project_id"]=project;result["errors"]=plan->errors;result["revision_before"]=snapshot->revision;
        result["error_code"]=plan->errors.empty()?"":"jfm.reimport.preview";
        for(const auto& item:plan->items) {
            const auto& d=item.diff;nb::dict diff;diff["characteristic_id"]=item.id;diff["unchanged"]=d.unchanged;
            diff["schema_changed"]=d.schemaChanged;diff["local_edits"]=d.localEdits;diff["grid_changed"]=d.gridChanged;diff["can_apply"]=d.canApply;diff["changed_cells"]=d.changedCells;diff["metadata_changed"]=d.metadataChanged;
            diffs.append(diff);
        }
        result["diffs"]=diffs;
        if(plan->errors.empty() && !request.value("preview_only",true)) {
            CommandContext context;context.Set("plan",plan);context.Set("replace_local",request.value("replace_local",false));context.Set("accept_grid",request.value("accept_grid",false));context.Set("as_new",request.value("as_new",false));
            const auto applied=commands->Execute(CommandID{JFMReimportApplyCommandId},std::move(context));
            result["ok"]=bool(applied);
            if(!applied){result["error_code"]=applied.Error().code;result["errors"]=std::vector<std::string>{applied.Error().technicalDetails};}
        }
        result["revision_after"]=store->GetProjectRevision(project);return result;
    },nb::arg("request"));
    for(const auto* action:{"undo","redo"})module.def(action,[action] {
        const auto outcome=FitCommands()->Execute(CommandID{std::string("edit.")+action});
        nb::dict result;result["ok"]=bool(outcome);result["error_code"]=outcome?"":outcome.Error().code;return result;
    });
    module.def("refresh", [](std::optional<std::vector<CharacteristicId>> selection,bool force) {
        SST::CommandContext context;
        if (selection) context.Set("characteristic_ids",std::move(*selection));
        context.Set("force",force);
        const auto result=FitCommands()->Execute(SST::CommandID{JFMRefreshCommandId},std::move(context));
        nb::dict response; response["ok"]=static_cast<bool>(result);
        if (!result) response["error_code"]="refresh_command_failed";
        return response;
    },nb::arg("selection")=nb::none(),nb::arg("force")=false);
    module.def("set_temperature", [](ProjectHandle project, std::vector<CharacteristicId> ids, double kelvin) {
        nb::dict response;
        if (!std::isfinite(kelvin) || kelvin <= 0) { response["ok"]=false; response["error_code"]="invalid_temperature"; return response; }
        SST::CommandContext context; context.Set("project", project); context.Set("characteristic_ids", std::move(ids)); context.Set("temperature_K", kelvin);
        const auto result = FitCommands()->Execute(SST::CommandID{JFMSetTemperatureCommandId}, std::move(context));
        response["ok"]=static_cast<bool>(result);
        if (!result) response["error_code"]="temperature_command_failed";
        return response;
    }, nb::arg("project_id"), nb::arg("characteristic_ids"), nb::arg("temperature_K"));
    module.def("light_metrics", [](std::vector<double> voltage, std::vector<double> current) {
        JFMCharacteristicData data; data.voltage=std::move(voltage); data.current=std::move(current);
        const auto m=AnalyzeJFMLight(data); nb::dict response; response["ok"]=static_cast<bool>(m);
        if (!m) { response["error_code"]="light_metrics_unavailable"; return response; }
        response["Voc_V"]=m->vocV; response["Isc_A"]=m->iscA; response["Pmax_W"]=m->pmaxW;
        response["Vmp_V"]=m->vmpV; response["Imp_A"]=m->impA; response["FF"]=m->ff; return response;
    }, nb::arg("voltage_V"), nb::arg("current_A"));
    module.def("arrhenius_linear_fit", [](std::vector<double> x, std::vector<double> y, std::vector<double> sigma, std::vector<bool> excluded, const std::string &quantity) {
        nb::dict response; response["ok"]=false;
        if (x.size()!=y.size() || (!sigma.empty() && sigma.size()!=x.size()) || (!excluded.empty() && excluded.size()!=x.size()) ||
            (quantity!="ln_I0" && quantity!="A_ln_I0" && quantity!="Voc")) { response["error_code"]="invalid_input"; return response; }
        std::vector<JFMArrheniusPoint> points;
        for (std::size_t n=0;n<x.size();++n) { JFMArrheniusPoint p; p.x=x[n]; p.y=y[n]; if (!sigma.empty()) p.uncertainty=sigma[n]; p.excluded=!excluded.empty() && excluded[n]; points.push_back(p); }
        auto q=quantity=="Voc" ? JFMArrheniusQuantity::Voc : quantity=="ln_I0" ? JFMArrheniusQuantity::LnI0 : JFMArrheniusQuantity::ALnI0;
        const auto f=FitJFMArrhenius(points,q);
        if (!f) { response["error_code"]="insufficient_fit_points"; return response; }
        response["ok"]=true; response["slope"]=f->slope; response["intercept"]=f->intercept; response["slope_std"]=f->slopeStd;
        response["intercept_std"]=f->interceptStd; response["R_squared"]=f->rSquared; response["Ea_eV"]=f->eaEv; response["Ea_std_eV"]=f->eaStd; response["prefactor"]=f->prefactor; return response;
    }, nb::arg("x_1000_per_K_or_T_K"), nb::arg("y"), nb::arg("sigma"), nb::arg("excluded"), nb::arg("quantity"));
    module.def("plot", [](nb::dict request) -> nb::object {
        auto json = nb::module_::import_("json");
        auto response = [&](const nlohmann::json &value) -> nb::object {
            return json.attr("loads")(nb::str(value.dump().c_str()));
        };
        auto failure = [&](const SST::StructuredError &error) {
            return response(SST::PythonBoundary::Failure(error));
        };
        try {
            const auto operation = nb::cast<std::string>(request["operation"]);
            if (operation == "status") {
                const auto id = nb::cast<SST::JobId>(request["job_id"]);
                const auto job = JFMPlotExportStatus(id);
                if (!job) return failure(job.Error());
                static constexpr const char *names[] = {"queued", "running", "completed", "failed", "cancelled"};
                nlohmann::json result = {{"ok", true}, {"job_id", id}, {"status", names[static_cast<int>(job->status)]}};
                if (job->status == SST::JobStatus::Failed || job->status == SST::JobStatus::Cancelled) {
                    result["ok"] = false;
                    result["status"] = SST::JobOutcomeName(*job);
                    result["error"] = SST::PythonBoundary::Error(SST::JobError(*job));
                }
                return response(result);
            }
            // The engine's text API is used only at this Python boundary.
            auto project = sst::plotlab::Project::fromJson(nb::cast<std::string>(json.attr("dumps")(request["project"])));
            auto view = request.contains("view") ? sst::plotlab::viewStateFromJson(nb::cast<std::string>(json.attr("dumps")(request["view"]))) : sst::ui::plot::PlotViewState{};
            auto options = nb::cast<nb::dict>(request.attr("copy")());
            options.attr("pop")("project"); options.attr("pop")("view", nb::none());
            const auto input = nlohmann::json::parse(nb::cast<std::string>(json.attr("dumps")(options)));
            const auto &ranges = input.at("ranges");
            if (ranges.size() != 4) throw std::invalid_argument("ranges requires four values");
            view.viewport = sst::ui::plot::Bounds{ranges.at(0), ranges.at(1), ranges.at(2), ranges.at(3)};
            for (const auto &[key, value] : input.value("visibility", nlohmann::json::object()).items()) view.visibility[key] = value.get<bool>();
            auto ticks = [&](const char *key, auto &out) {
                for (const auto &tick : input.value(key, nlohmann::json::array()))
                    out.push_back({tick.at("value"), tick.value("label", ""), tick.value("major", true)});
            };
            ticks("x_ticks", view.xTicks); ticks("y_ticks", view.yTicks);
            std::shared_ptr<const sst::plotlab::GraphSnapshot> snapshot;
            {
                nb::gil_scoped_release release;
                snapshot = sst::plotlab::snapshotGraph(project, input.at("graph_id"), view);
            }
            const double width = input.value("width_mm", snapshot->widthMm), height = input.value("height_mm", snapshot->heightMm);
            if (!std::isfinite(width) || width <= 0 || !std::isfinite(height) || height <= 0)
                throw std::invalid_argument("width_mm and height_mm must be positive");
            if (operation == "snapshot") {
                nb::dict result; result["ok"] = true;
                auto value = json.attr("loads")(nb::str(sst::plotlab::SnapshotJson(*snapshot).c_str()));
                value["width_mm"] = width; value["height_mm"] = height;
                result["snapshot"] = value;
                return result;
            }
            if (operation != "export") throw std::invalid_argument("Unknown plot operation");
            const std::string path = input.at("path"), format = input.at("format");
            SST::Result<SST::JobId> exported = [&] {
                nb::gil_scoped_release release;
                return ExportJFMPlot(snapshot, path, format, input.value("dpi", 300.0), JFMPlotSize{width, height});
            }();
            if (!exported) return failure(exported.Error());
            return response({{"ok", true}, {"job_id", *exported}, {"status", "queued"}, {"project_id", snapshot->project}, {"graph_id", snapshot->graph}, {"path", path}});
        } catch (const std::exception &e) {
            return response({{"ok", false}, {"error", {{"code", "jfm.plot.validation"}, {"message", e.what()}}}});
        }
    });

    module.def("campaign", [](nb::dict request) {
        auto json=nb::module_::import_("json");
        const auto input=nlohmann::json::parse(nb::cast<std::string>(json.attr("dumps")(request)));
        nlohmann::json result;
        { nb::gil_scoped_release release; result=RunJFMCampaignRequest(input); }
        return json.attr("loads")(result.dump());
    },nb::arg("request"));

    module.def("fit", [](nb::dict request, const std::string &method) {
        nlohmann::json result;
        try {
            auto input = LegacyFitInput(request);
            const bool density = input.contains("current_density_A_per_cm2");
            if (density && input.contains("current_A")) throw std::invalid_argument("Choose current_A or current_density_A_per_cm2");
            if (density) { input["current_A"] = std::move(input["current_density_A_per_cm2"]); input.erase("current_density_A_per_cm2"); }
            // Preserve GUI density values: converting to A would change the current log-ratio weights.
            auto field=[&](const std::string& name,bool incoming){return ParameterField(name,density,incoming);};
            if ((density && input.contains("sigma_abs_A")) || (!density && input.contains("sigma_abs_A_per_cm2")))
                throw std::invalid_argument("Absolute sigma units must match the supplied current or current density");
            if (density && input.contains("sigma_abs_A_per_cm2")) {
                input["sigma_abs_A"] = input.at("sigma_abs_A_per_cm2"); input.erase("sigma_abs_A_per_cm2");
            }
            input["method"] = method;
            for (const char *key : {"parameters", "bounds"}) if (input.contains(key)) {
                auto values = nlohmann::json::object();
                for (const auto &[name, value] : input.at(key).items()) values[field(name, true)] = value;
                input[key] = std::move(values);
            }
            if (input.contains("fixed_parameters"))
                for (auto &name : input.at("fixed_parameters")) name = field(name.get<std::string>(), true);
            { nb::gil_scoped_release release; result = RunJFMFitRequest(input); }
            if (result.contains("parameters")) {
                auto values = nlohmann::json::object();
                for (const auto &[name, value] : result.at("parameters").items()) values[field(name, false)] = value;
                result["parameters"] = std::move(values);
            }
            if (density) for (const auto &[from, to] : {std::pair{"ideal_current_A", "ideal_current_density_A_per_cm2"},
                                                         std::pair{"noisy_current_A", "noisy_current_density_A_per_cm2"}})
                if (result.contains(from)) { result[to] = std::move(result[from]); result.erase(from); }
            if (density && result.contains("sigma_current_A")) {
                result["sigma_current_density_A_per_cm2"] = std::move(result["sigma_current_A"]); result.erase("sigma_current_A");
            }
            if (density && result.contains("objective")) for (const auto &[from,to] : {std::pair{"shift_A", "shift_A_per_cm2"}, std::pair{"sigma_abs_A", "sigma_abs_A_per_cm2"}}) {
                result["objective"][to] = std::move(result["objective"][from]); result["objective"].erase(from);
            }
            if (result.contains("parameter_names"))
                for (auto &name : result.at("parameter_names")) name = field(name.get<std::string>(), false);
        } catch (const std::exception &error) {
            result = {{"ok", false}, {"error", {{"code", "jfm.fit.validation"}, {"message", error.what()}}}};
        }
        return LegacyFitOutput(result);
    }, nb::arg("request"), nb::arg("method") = "lm");

	nb::class_<JFMColumn>(module, "JFMColumn")
		.def(nb::init<>())
		.def_rw("name", &JFMColumn::name)
		.def_rw("unit", &JFMColumn::unit)
		.def_rw("role", &JFMColumn::role);

	nb::class_<JFMSweepInfo>(module, "JFMSweepInfo")
		.def(nb::init<>())
		.def_rw("direction", &JFMSweepInfo::direction)
		.def_rw("v_start", &JFMSweepInfo::vStart)
		.def_rw("v_stop", &JFMSweepInfo::vStop)
		.def_rw("n_points", &JFMSweepInfo::pointCount);

	nb::class_<JFMQualityControl>(module, "JFMQualityControl")
		.def(nb::init<>())
		.def_rw("non_monotonic_sweep", &JFMQualityControl::nonMonotonicSweep)
		.def_rw("has_missing_temperature", &JFMQualityControl::hasMissingTemperature)
		.def_rw("warnings", &JFMQualityControl::warnings);

	nb::class_<JFMFitState>(module,"JFMFitState")
        .def_prop_ro("parameters",[](const JFMFitState& f){std::unordered_map<std::string,double> values;for(const auto& [name,p]:f.parameters)values[name]=p.value;return values;})
        .def_ro("chi_squared",&JFMFitState::chiSquared).def_ro("accepted",&JFMFitState::accepted)
        .def_ro("restart_count",&JFMFitState::restartCount)
        .def_ro("recovery_strategy",&JFMFitState::recoveryStrategy)
        .def_ro("converged",&JFMFitState::converged)
        .def_ro("stop_reason",&JFMFitState::stopReason)
        .def_ro("iterations",&JFMFitState::iterations);
    nb::class_<JFMCharacteristicInfo>(module, "JFMCharacteristicInfo")
		.def(nb::init<>())
		.def_rw("id", &JFMCharacteristicInfo::id)
		.def_rw("name", &JFMCharacteristicInfo::name)
		.def_rw("measurement", &JFMCharacteristicInfo::measurement)
		.def_prop_rw(
			"source_path",
			[](const JFMCharacteristicInfo &info) { return info.sourcePath.Utf8(); },
			[](JFMCharacteristicInfo &info, const std::string &path) { info.sourcePath = SST::Path::FromResolved(std::filesystem::u8path(path)); })
		.def_rw("source_record_key", &JFMCharacteristicInfo::sourceRecordKey)
		.def_rw("parser", &JFMCharacteristicInfo::parser)
		.def_rw("temperature_K", &JFMCharacteristicInfo::temperatureK)
		.def_rw("temperature_source", &JFMCharacteristicInfo::temperatureSource)
		.def_rw("columns", &JFMCharacteristicInfo::columns)
		.def_rw("sweep", &JFMCharacteristicInfo::sweep)
		.def_rw("qc", &JFMCharacteristicInfo::qc)
        .def_ro("fit", &JFMCharacteristicInfo::fit)
		.def_prop_rw("plot_color",
            [](const JFMCharacteristicInfo &info) { return info.plotColor; },
            [](JFMCharacteristicInfo &info, std::optional<sst::ui::plot::Color> color) {
                if (color) sst::ui::plot::ValidatePalette({*color});
                info.plotColor = color;
            })
        .def_prop_rw("metadata",
            [](const JFMCharacteristicInfo &info) {
                auto metadata = info.metadata;
                if (info.plotColor) metadata["plot_color"] = SST::WritePlotColour(*info.plotColor);
                return metadata;
            },
            [](JFMCharacteristicInfo &info, std::unordered_map<std::string, std::string> metadata) {
                info.plotColor.reset();
                if (const auto it = metadata.find("plot_color"); it != metadata.end()) {
                    info.plotColor = SST::ReadPlotColour(it->second);
                    metadata.erase(it);
                }
                info.metadata = std::move(metadata);
            });

	nb::class_<JFMCharacteristicData>(module, "JFMCharacteristicData")
		.def(nb::init<>())
		.def_rw("voltage", &JFMCharacteristicData::voltage)
		.def_rw("current", &JFMCharacteristicData::current)
		.def_rw("current_density", &JFMCharacteristicData::currentDensity);

	nb::class_<JFMCharacteristic>(module, "JFMCharacteristic")
		.def(nb::init<>())
		.def_rw("info", &JFMCharacteristic::info)
		.def_rw("data", &JFMCharacteristic::data);

	nb::class_<JFMGroup>(module, "JFMGroup")
		.def(nb::init<>())
		.def_rw("id", &JFMGroup::id)
		.def_rw("name", &JFMGroup::name)
		.def_rw("parent_id", &JFMGroup::parentId);

	nb::class_<JFMSeries>(module, "JFMSeries")
		.def(nb::init<>())
		.def_rw("id", &JFMSeries::id)
		.def_rw("name", &JFMSeries::name)
		.def_rw("group_id", &JFMSeries::groupId)
		.def_rw("characteristic_ids", &JFMSeries::characteristicIds);
}
#endif

namespace SST::Prototypes::JFM
{
	bool RegisterJFMPythonBindings()
	{
#if DS_PYTHON_CAPI_AVAILABLE
		static bool registered = false;
		if (registered)
			return true;

		if (PythonInterpreter::IsRuntimeInitialized() || Py_IsInitialized())
		{
			DS_LOG_WARN("JFM Python bindings registration skipped: Python runtime is already initialized");
			return false;
		}

		if (PyImport_AppendInittab("sst_jfm", PyInit_sst_jfm) != 0)
		{
			DS_LOG_ERROR("JFM Python bindings registration failed");
			return false;
		}

		registered = true;
		return true;
#else
		return false;
#endif
	}
} // namespace SST::Prototypes::JFM

namespace SST::Prototypes::JFM {
SST::PlotExportRequest MakeJFMPlotExportRequest(std::shared_ptr<const sst::plotlab::GraphSnapshot> snapshot,
    const std::filesystem::path& path,const std::string& format,double dpi,JFMPlotSize size) {
    return SST::MakePlotExportRequest(std::move(snapshot),path,format,dpi,size);
}
}

