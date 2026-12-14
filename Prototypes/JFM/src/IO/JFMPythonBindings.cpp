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
#include "IO/JFMRuntimeJobs.hpp"
#include "App/JFMModelDocument.hpp"
#include <sst/physics/coupled_diode.hpp>
#include <sst/physics/jfm_model.hpp>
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
    if(auto registry=commands.lock()) {
        auto registered=RegisterJFMRuntimeCommand(*registry,jobs);
        if(!registered)throw std::runtime_error(registered.Error().technicalDetails);
    }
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
Result<JFMCampaignResponse> RunJFMTypedCampaign(JFMCampaignRequest request) {
    try {
        if(campaignOutputRoot.Empty())campaignOutputRoot=Path::FromResolved(std::filesystem::temp_directory_path()/"sst-jfm-campaigns");
        if(campaignPythonRoot.Empty())campaignPythonRoot=ResolveJFMPythonRoot(ApplicationConfig{});
        auto commands=FitCommands();
        RegisterJFMCampaignCommand(*commands,FitJobs(),CampaignWorkspace(),campaignPythonRoot,campaignOutputRoot);
        auto response=CreateRef<JFMCampaignResponse>();CommandContext context;
        context.Set("request",std::move(request));context.Set("response",response);
        auto executed=commands->Execute(CommandID{JFMCampaignCommandId},std::move(context));
        if(!executed)return executed.Error();
        return std::move(*response);
    } catch(const std::exception& e){return MakeOperationError(ErrorCategory::Validation,e.what(),"JFM campaign","jfm.campaign.validation");}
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
            auto response=RunJFMTypedCampaign(std::move(typed));
            if(!response)return PythonBoundary::Failure(response.Error());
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
        const auto& input=*record.data;
        const auto& current=input.currentDensity.empty()?input.current:input.currentDensity;
        if(input.voltage.empty() || current.size()!=input.voltage.size() || (!input.current.empty() && !input.currentDensity.empty())
            || !std::all_of(input.voltage.begin(),input.voltage.end(),[](double n){return std::isfinite(n);})
            || !std::all_of(current.begin(),current.end(),[](double n){return std::isfinite(n);}))
            throw std::invalid_argument("Equal nonempty finite voltage/current arrays required");
        const auto& pre=*record.info.prefit;
        if(!std::isfinite(pre.fitRange.lowerVoltage) || !std::isfinite(pre.fitRange.upperVoltage) || pre.fitRange.lowerVoltage>=pre.fitRange.upperVoltage)
            throw std::invalid_argument("fit_range_V requires increasing finite bounds");
        for(const auto name:JFMModelParameterNames(pre.modelId)) {
            const auto it=pre.parameters.find(std::string(name));
            if(it==pre.parameters.end() || !std::isfinite(it->second.value))throw std::invalid_argument("Missing or nonfinite parameter: "+std::string(name));
        }
        if(settings.monteCarloSamples==0 && (settings.saveSamples || !exportDirectory.empty()))
            throw std::invalid_argument("MC sample persistence and export require samples > 0");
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
            auto pointSettings=settings;pointSettings.monteCarloSamples=0;pointSettings.saveSamples=false;
            auto computed=RunJFMTypedFit(record,pointSettings,{},{});
            if(!computed)return computed.Error();
            if(computed->error)return *computed->error;
            JFMFitState fit=std::move(computed->fit);result.fit=fit;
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
                {"accepted",s.accepted},{"converged",s.converged},{"solver_converged",s.solverConverged},{"stop_reason",s.stopReason},{"fit_method",s.fitMethod},
                {"restart_count",s.restartCount},{"lm_status",s.lmStatus},{"flat_directions",s.flatDirections},{"iterations",s.iterations},{"sample_backend",s.usedGpu?"cuda":"cpu"}});
        }
        for(const auto& q:mc.uncertainty)quality.push_back({{"quality",JFMUncertaintyQualityName(q.quality)},{"draws",q.sampleCount},{"finite",q.finiteCount},
            {"lower_bound",q.lowerBoundCount},{"upper_bound",q.upperBoundCount},{"non_stationary",q.nonStationaryCount},{"conductance",q.conductance},
            {"mean",q.mean},{"sd",q.standardDeviation},{"quantiles",q.quantiles},{"resistance_lower_limit",q.resistanceLowerLimit?Json(*q.resistanceLowerLimit):Json(nullptr)},
            {"profile_likelihood",q.profileLikelihood},{"minimum_status",JFMMinimumStatusName(q.minimumStatus)},{"interval68",q.interval68?Json(*q.interval68):Json(nullptr)},
            {"interval95",q.interval95?Json(*q.interval95):Json(nullptr)},{"interval_unavailable_reason",q.intervalUnavailableReason}});
        Json noisy=Json::array();for(std::size_t i=0;i<mc.samples.size();++i)for(double v:JFMMonteCarloNoisyCurve(mc,i))noisy.push_back(v);
        result={{"ok",true},{"samples",std::move(samples)},{"uncertainty",std::move(quality)},{"parameter_names",mc.parameterNames},{"voltage_V",mc.voltage},
            {"ideal_current_A",mc.idealCurrent},{"noisy_current_A",std::move(noisy)},{"total_ms",state.totalMilliseconds},{"accepted_count",state.acceptedCount},
            {"converged_count",state.convergedCount},{"backend",state.backend},{"warnings",state.warnings},{"objective",objectiveJson(state.objective)},
            {"sigma_current_A",mc.currentSigma},{"free_parameter_count",mc.freeParameterCount},{"fit_dof",JFMMonteCarloFitDof(mc)},
            {"sample_save_status",state.sampleSaveStatus},{"sample_directory",state.outputPath.Utf8()}};
        if(value.saveError)result["sample_save_error"]=PythonBoundary::Failure(*value.saveError)["error"];
    }
    Json classification=Json::object();
    for(const auto& [name,p]:value.fit.determinability.parameters)classification[name]={
        {"classification",JFMParameterClassName(p.classification)},{"reason",p.reason},{"profiled",p.profiled},{"fixed",p.fixed},
        {"conductance",p.conductance},{"relative_crb",p.relativeCrb?Json(*p.relativeCrb):Json(nullptr)},
        {"lower",p.lower?Json(*p.lower):Json(nullptr)},{"upper",p.upper?Json(*p.upper):Json(nullptr)},
        {"nuisance_boundary",p.nuisanceBoundary},{"profile_interval68",p.profileInterval68?Json(*p.profileInterval68):Json(nullptr)},{"profile_interval95",p.profileInterval95?Json(*p.profileInterval95):Json(nullptr)},{"confidence",p.confidence},{"delta_chi_squared",p.deltaChiSquared},{"coupling_partners",p.couplingPartners},
        {"not_identifiable",JFMIsNotIdentifiable(p)},{"resistance_bound_95",[&]{const auto b=JFMShuntResistanceBound95(p);Json out=Json::array();for(double v:b)out.push_back(std::isfinite(v)?Json(v):Json(nullptr));return out;}()}};
    result["determinability"]=std::move(classification);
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
        settings.saveSamples = request.value("save_samples",false);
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
#include <nanobind/stl/shared_ptr.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/unordered_map.h>
#include <nanobind/stl/vector.h>
#include <nanobind/stl/map.h>
#include "IO/JFMReport.hpp"
#endif

#if DS_PYTHON_CAPI_AVAILABLE
namespace nb = nanobind;

namespace {
using namespace SST;
using namespace SST::Prototypes::JFM;
double pyReal(nb::handle value) {
    if(nb::isinstance<nb::bool_>(value) || (!nb::isinstance<nb::float_>(value) && !nb::isinstance<nb::int_>(value)))
        throw std::invalid_argument("Real numbers required; booleans are not physical quantities");
    return nb::cast<double>(value);
}
template<class T> T pyValue(const nb::dict& d,const char* key,T fallback) {
    if(!d.contains(key))return fallback;
    if constexpr(std::is_floating_point_v<T>)return static_cast<T>(pyReal(d[key]));
    else return nb::cast<T>(d[key]);
}
std::uint64_t pyInteger(nb::handle value,std::uint64_t minimum,std::uint64_t maximum,const char* field) {
    std::uint64_t result;
    if(!nb::isinstance<nb::int_>(value) || nb::isinstance<nb::bool_>(value) || !nb::try_cast(value,result)
        || result<minimum || result>maximum)throw std::invalid_argument(std::string(field)+" requires integers in the declared ID/counter range.");
    return result;
}
std::vector<double> pyNumbers(nb::handle value) {
    if(nb::isinstance<nb::list>(value) || nb::isinstance<nb::tuple>(value))
        for(auto item:nb::borrow<nb::sequence>(value))if(nb::isinstance<nb::bool_>(item))throw std::invalid_argument("Real numeric arrays required");
    const auto numpy=nb::module_::import_("numpy");
    const auto raw=numpy.attr("asarray")(value);
    if(nb::cast<int>(raw.attr("ndim"))!=1)throw std::invalid_argument("One-dimensional numeric arrays required");
    const auto kind=nb::cast<std::string>(raw.attr("dtype").attr("kind"));
    if(kind!="f" && kind!="i" && kind!="u")throw std::invalid_argument("Real numeric arrays required");
    auto array=nb::cast<nb::ndarray<nb::numpy,const double,nb::ndim<1>,nb::c_contig>>(
        numpy.attr("ascontiguousarray")(raw,nb::arg("dtype")="float64"));
    return {array.data(),array.data()+array.size()};
}
nb::object pyArray(const std::vector<double>& values,nb::handle owner) {
    return nb::cast(nb::ndarray<nb::numpy,const double>(values.data(),{values.size()},owner));
}
nb::object pySharedArray(const std::vector<double>& values,Ref<const JFMMonteCarloResult> result) {
    auto* held=new Ref<const JFMMonteCarloResult>(std::move(result));
    nb::capsule owner(held,[](void* p)noexcept{delete static_cast<Ref<const JFMMonteCarloResult>*>(p);});
    return pyArray(values,owner);
}
nb::dict pyError(const StructuredError& error) {
    nb::dict out;out["code"]=error.code;out["canonical_code"]=error.code;out["error_contract_version"]=1;
    out["category"]=ErrorCategoryName(error.category);out["message"]=error.userMessage;out["details"]=error.technicalDetails;
    out["suggestion"]=error.suggestion;out["retryable"]=error.retryable;out["field_path"]=error.fieldPath;
    out["job_id"]=error.jobId;out["run_id"]=error.runId;return out;
}
nb::dict pyFailure(const StructuredError& error) {
    nb::dict out;out["ok"]=false;out["error"]=pyError(error);out["exit_contract_version"]=CliExitContractVersion;
    out["status"]=error.category==ErrorCategory::Cancelled?"cancelled":error.category==ErrorCategory::TimedOut?"timed_out":error.category==ErrorCategory::Partial?"partial":"failed";
    return out;
}
nb::dict pyObjective(const JFMObjectiveSummary& o,bool density) {
    nb::dict out;out["mode"]=o.mode;out[density?"shift_A_per_cm2":"shift_A"]=o.shift;
    out[density?"sigma_abs_A_per_cm2":"sigma_abs_A"]=o.sigmaAbsolute;out["sigma_rel"]=o.sigmaRelative;
    out["switch_k"]=o.switchK;out["linear_points"]=o.linearPoints;out["log_points"]=o.logPoints;return out;
}
nb::dict pySample(const JFMMonteCarloSample& s,std::size_t id,Ref<const JFMMonteCarloResult> owner) {
    nb::dict out;out["sample_id"]=id;out["parameters"]=pySharedArray(s.parameters,std::move(owner));
    out["chi_squared"]=s.chiSquared;out["objective_chi_squared"]=s.objectiveChiSquared;
    out["linear_points"]=s.linearPoints;out["log_points"]=s.logPoints;out["reduced_chi_squared"]=s.reducedChiSquared;
    out["accepted"]=s.accepted;out["converged"]=s.converged;out["solver_converged"]=s.solverConverged;
    out["stop_reason"]=s.stopReason;out["fit_method"]=s.fitMethod;out["restart_count"]=s.restartCount;
    out["lm_status"]=s.lmStatus;out["flat_directions"]=s.flatDirections;out["iterations"]=s.iterations;
    out["sample_backend"]=s.usedGpu?"cuda":"cpu";return out;
}
nb::dict pyFitResult(const JFMHeadlessFitResult& value,bool density,bool includeNoisy) {
    nb::dict out;
    if(value.error)out=pyFailure(*value.error);
    else if(!value.samples) {
        const auto& f=value.fit;nb::dict parameters;for(const auto& [name,p]:f.parameters)parameters[nb::str(ParameterField(name,density,false).c_str())]=p.value;
        out["ok"]=true;out["parameters"]=parameters;out["chi_squared"]=f.chiSquared;out["reduced_chi_squared"]=f.reducedChiSquared;
        out["iterations"]=f.iterations;out["fit_method"]=f.fitMethod;out["accepted"]=f.accepted;out["converged"]=f.converged;
        out["stop_reason"]=f.stopReason;out["flat_directions"]=f.flatDirections;out["restart_count"]=f.restartCount;
        out["lm_status"]=f.lmStatus;out["backend"]=f.backend;out["objective"]=pyObjective(f.objective,density);
    } else {
        const auto& mc=*value.samples;const auto& state=value.monteCarlo;nb::list samples,quality;std::vector<std::string> names;
        for(std::size_t i=0;i<mc.samples.size();++i)samples.append(pySample(mc.samples[i],i,value.samples));
        for(const auto& name:mc.parameterNames)names.push_back(ParameterField(name,density,false));
        for(const auto& q:mc.uncertainty) {
            nb::dict d;d["quality"]=JFMUncertaintyQualityName(q.quality);d["draws"]=q.sampleCount;d["finite"]=q.finiteCount;
            d["lower_bound"]=q.lowerBoundCount;d["upper_bound"]=q.upperBoundCount;d["non_stationary"]=q.nonStationaryCount;
            d["conductance"]=q.conductance;d["mean"]=std::isfinite(q.mean)?nb::object(nb::float_(q.mean)):nb::none();
            d["sd"]=std::isfinite(q.standardDeviation)?nb::object(nb::float_(q.standardDeviation)):nb::none();
            nb::list quantiles;for(double n:q.quantiles)quantiles.append(std::isfinite(n)?nb::object(nb::float_(n)):nb::none());
            d["quantiles"]=quantiles;d["resistance_lower_limit"]=nb::cast(q.resistanceLowerLimit);
            d["profile_likelihood"]=q.profileLikelihood;d["minimum_status"]=JFMMinimumStatusName(q.minimumStatus);d["interval68"]=nb::cast(q.interval68);d["interval95"]=nb::cast(q.interval95);
            d["interval_unavailable_reason"]=q.intervalUnavailableReason;quality.append(d);
        }
        out["ok"]=true;out["samples"]=samples;out["uncertainty"]=quality;out["parameter_names"]=names;
        out["voltage_V"]=pySharedArray(mc.voltage,value.samples);
        out[density?"ideal_current_density_A_per_cm2":"ideal_current_A"]=pySharedArray(mc.idealCurrent,value.samples);
        out[density?"sigma_current_density_A_per_cm2":"sigma_current_A"]=pySharedArray(mc.currentSigma,value.samples);
        if(includeNoisy) {
            auto values=std::make_unique<std::vector<double>>();values->reserve(mc.samples.size()*mc.voltage.size());
            for(std::size_t i=0;i<mc.samples.size();++i){auto curve=JFMMonteCarloNoisyCurve(mc,i);values->insert(values->end(),curve.begin(),curve.end());}
            auto* data=values.release();nb::capsule owner(data,[](void* p)noexcept{delete static_cast<std::vector<double>*>(p);});
            out[density?"noisy_current_density_A_per_cm2":"noisy_current_A"]=pyArray(*data,owner);
        }
        out["total_ms"]=state.totalMilliseconds;out["accepted_count"]=state.acceptedCount;out["converged_count"]=state.convergedCount;
        out["backend"]=state.backend;out["warnings"]=state.warnings;out["objective"]=pyObjective(state.objective,density);
        out["free_parameter_count"]=mc.freeParameterCount;out["fit_dof"]=JFMMonteCarloFitDof(mc);
        out["sample_save_status"]=state.sampleSaveStatus;out["sample_directory"]=state.outputPath.Utf8();
        if(value.saveError)out["sample_save_error"]=pyError(*value.saveError);
    }
    if(value.exportJob){out["export_job_id"]=value.exportJob;out["export_ok"]=value.exportOk;}
    if(value.exportError)out["sample_export_error"]=pyError(*value.exportError);
    out["project_id"]=value.project;out["characteristic_id"]=value.characteristic;out["job_id"]=value.job;return out;
}
nb::dict pyFit(const nb::dict& request,const std::string& method) {
    try {
        const bool density=request.contains("current_density_A_per_cm2");
        if(density && request.contains("current_A"))throw std::invalid_argument("Choose current_A or current_density_A_per_cm2");
        if((density && request.contains("sigma_abs_A")) || (!density && request.contains("sigma_abs_A_per_cm2")))
            throw std::invalid_argument("Absolute sigma units must match the supplied current or current density");
        JFMCharacteristicRecord record;auto data=CreateRef<JFMCharacteristicData>();
        data->voltage=pyNumbers(request["voltage_V"]);
        (density?data->currentDensity:data->current)=pyNumbers(request[density?"current_density_A_per_cm2":"current_A"]);
        record.info.columns={{"Voltage","V","voltage"},{"Current",density?"A/cm2":"A",density?"current_density":"current"}};
        if(data->voltage.empty())throw std::invalid_argument("Empty voltage_V");record.data=data;
        record.info.name=pyValue(request,"name",std::string("Headless fit"));record.info.temperatureK=pyReal(request["temperature_K"]);
        record.info.prefit=JFMPrefitState{};auto& pre=*record.info.prefit;pre.modelId=nb::cast<std::string>(request["model_id"]);pre.status="completed";
        for(auto [key,value]:nb::cast<nb::dict>(request["parameters"]))pre.parameters[ParameterField(nb::cast<std::string>(key),density,true)]={pyReal(value),{},"headless",{}};
        auto limits=std::minmax_element(data->voltage.begin(),data->voltage.end());
        const auto range=request.contains("fit_range_V")?pyNumbers(request["fit_range_V"]):std::vector<double>{*limits.first,*limits.second};
        if(range.size()!=2)throw std::invalid_argument("fit_range_V requires two values");pre.fitRange={0,data->voltage.size(),range[0],range[1],"headless"};
        JFMFitMonteCarloSettings settings;settings.fitMethod=method;
        settings.objectiveMode=pyValue(request,"objective_mode",std::string("auto"));settings.sigmaAbsolute=pyValue(request,density?"sigma_abs_A_per_cm2":"sigma_abs_A",0.);
        settings.objectiveSwitchK=pyValue(request,"objective_switch_k",3.);settings.recoveryStrategy=pyValue(request,"recovery_strategy",std::string("single_start"));
        const auto backend=pyValue(request,"backend",std::string("cpu"));if(backend!="cpu" && backend!="cuda")throw std::invalid_argument("backend must be cpu or cuda");
        settings.preferGpu=backend=="cuda";settings.useCpuWithGpu=pyValue(request,"use_cpu_with_gpu",true);
        settings.fitMaxIterations=settings.monteCarloMaxIterations=request.contains("max_iterations")?static_cast<int>(pyInteger(request["max_iterations"],1,INT32_MAX,"max_iterations")):2500;
        settings.monteCarloSamples=request.contains("samples")?static_cast<int>(pyInteger(request["samples"],0,INT32_MAX,"samples")):0;
        settings.monteCarloNoisePercent=pyValue(request,"noise_percent",1.);settings.monteCarloStartPerturbationPercent=pyValue(request,"start_perturbation_percent",5.);
        settings.monteCarloSeed=request.contains("seed")?static_cast<std::uint32_t>(pyInteger(request["seed"],0,UINT32_MAX,"seed")):42;
        settings.saveSamples=pyValue(request,"save_samples",false);
        if(request.contains("bounds"))for(auto [key,value]:nb::cast<nb::dict>(request["bounds"])) {
            const auto bounds=pyNumbers(value);if(bounds.size()!=2)throw std::invalid_argument("Bounds require two values");
            settings.parameters[ParameterField(nb::cast<std::string>(key),density,true)]={bounds[0],bounds[1],true};
        }
        for(const auto& key:pyValue(request,"fixed_parameters",std::vector<std::string>{})) {
            const auto name=ParameterField(key,density,true);const double v=pre.parameters.at(name).value;
            if(!settings.parameters.contains(name))settings.parameters[name]={std::nextafter(v,-INFINITY),std::nextafter(v,INFINITY),false};
            else settings.parameters[name].monteCarloFree=false;
        }
        const Path output{pyValue(request,"output_directory",std::string{})},exports{pyValue(request,"export_samples_tsv_directory",std::string{})};
        Result<JFMHeadlessFitResult> result=MakeOperationError(ErrorCategory::Internal,"Not submitted");
        {nb::gil_scoped_release release;result=RunJFMTypedFit(std::move(record),settings,output,exports);}
        return result?pyFitResult(*result,density,pyValue(request,"include_noisy_current",false)):pyFailure(result.Error());
    } catch(const std::exception& e){return pyFailure(MakeOperationError(ErrorCategory::Validation,e.what(),"JFM","jfm.fit.validation"));}
}
nb::dict pyCampaign(const nb::dict& request) {
    try {
        auto store=CampaignWorkspace();
        const auto operation=pyValue(request,"operation",std::string("status"));
        auto project=request.contains("project_id")?pyInteger(request["project_id"],1,UINT64_MAX,"project_id"):store->GetActiveProjectHandle();
        if(operation=="create" || operation=="preview") {
            if(request.contains("curves")) {
                project=store->CreateTransientProject(pyValue(request,"name",std::string("Python campaign")));
                std::vector<JFMCharacteristicRecord> records;
                for(auto handle:nb::cast<nb::sequence>(request["curves"])) {
                    const auto c=nb::cast<nb::dict>(handle);JFMCharacteristicRecord record;auto data=CreateRef<JFMCharacteristicData>();
                    data->voltage=pyNumbers(c["voltage_V"]);
                    if(c.contains("current_A"))data->current=pyNumbers(c["current_A"]);
                    if(c.contains("current_density_A_per_cm2"))data->currentDensity=pyNumbers(c["current_density_A_per_cm2"]);
                    if(!data->current.empty() && !data->currentDensity.empty())throw std::invalid_argument("Choose current_A or current_density_A_per_cm2.");
                    record.info.temperatureK=pyReal(c["temperature_K"]);record.info.name=pyValue(c,"name",std::string("Curve"));
                    record.info.columns={{"Voltage","V","voltage"},{"Current",data->current.empty()?"A/cm2":"A",data->current.empty()?"current_density":"current"}};
                    if(c.contains("initial_parameters")) {
                        JFMPrefitState pre;pre.modelId=pyValue(c,"model_id",std::string("SD-RsRsh"));pre.status="completed";
                        const auto range=pyNumbers(c["fit_range_V"]);
                        if(range.size()!=2 || !std::isfinite(range[0]) || !std::isfinite(range[1]) || range[0]>=range[1])throw std::invalid_argument("fit_range_V requires increasing bounds.");
                        pre.fitRange={0,data->voltage.size(),range[0],range[1],"manual"};pre.manualLowerVoltage=range[0];pre.manualUpperVoltage=range[1];
                        for(auto [name,value]:nb::cast<nb::dict>(c["initial_parameters"])) {
                            const double v=pyReal(value);if(!std::isfinite(v))throw std::invalid_argument("Non-finite initial parameter.");
                            pre.parameters[nb::cast<std::string>(name)]={v,{},"manual",{}};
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
                typed.operation=operation=="create"?JFMCampaignOperation::Create:JFMCampaignOperation::Preview;auto& d=typed.definition;
                if(request.contains("chunk_size"))d.chunkSize=static_cast<int>(pyInteger(request["chunk_size"],1,1048576,"chunk_size"));
                if(request.contains("disk_budget_bytes"))d.diskBudgetBytes=pyInteger(request["disk_budget_bytes"],1,UINT64_MAX,"disk_budget_bytes");
                d.name=pyValue(request,"name",std::string("Campaign"));const auto type=pyValue(request,"type",std::string("measurement_bootstrap"));
                if(type=="measurement_bootstrap")d.type=JFMCampaignType::MeasurementBootstrap;
                else if(type=="noise_sensitivity")d.type=JFMCampaignType::NoiseSensitivity;
                else if(type=="known_truth_closure")d.type=JFMCampaignType::KnownTruthClosure;
                else throw std::invalid_argument("Unknown campaign type.");
                if(request.contains("curve_ids"))for(auto id:nb::cast<nb::sequence>(request["curve_ids"]))d.curves.push_back(pyInteger(id,1,UINT64_MAX,"curve_ids"));
                else d.curves=store->CaptureProjectState(project)->selectedCharacteristicIds;
                for(const auto& model:nb::cast<std::vector<std::string>>(request["models"]))d.models.push_back({model,{}});
                d.noisePercent=pyNumbers(request["noise_percent"]);
                for(auto n:nb::cast<nb::sequence>(request["sample_counts"]))d.sampleCounts.push_back(static_cast<int>(pyInteger(n,1,INT32_MAX,"sample_counts")));
                for(auto seed:nb::cast<nb::sequence>(request["seeds"]))d.seeds.push_back(static_cast<std::uint32_t>(pyInteger(seed,0,UINT32_MAX,"seeds")));
                const auto backend=pyValue(request,"backend",std::string("cpu_fp64"));
                if(backend!="cpu_fp64" && backend!="gpu_fp64")throw std::invalid_argument("Backend must be cpu_fp64 or gpu_fp64; FP32 is experimental.");
                d.backend=backend=="gpu_fp64"?JFMCampaignBackend::GpuFp64:JFMCampaignBackend::CpuFp64;
                const auto output=pyValue(request,"output",std::string("parameter_samples"));
                if(output!="parameter_samples" && output!="summary_only")throw std::invalid_argument("Unknown output preset.");
                d.output=output=="summary_only"?JFMCampaignOutput::SummaryOnly:JFMCampaignOutput::ParameterSamples;
                auto& s=d.settings;s.recoveryStrategy=pyValue(request,"recovery_strategy",std::string("single_start"));s.fitMethod=pyValue(request,"method",std::string("lm"));s.objectiveMode=pyValue(request,"objective_mode",std::string("auto"));
                s.fitMaxIterations=request.contains("fit_max_iterations")?static_cast<int>(pyInteger(request["fit_max_iterations"],1,INT32_MAX,"fit_max_iterations")):2500;
                s.monteCarloMaxIterations=request.contains("mc_max_iterations")?static_cast<int>(pyInteger(request["mc_max_iterations"],1,INT32_MAX,"mc_max_iterations")):1500;
                std::string unit="A";if(!d.curves.empty())if(auto curve=store->FindCharacteristicRecord({project,d.curves.front()}))unit=JFMCampaignCurrentUnit(*curve);
                const std::string sigmaKey=unit=="A/cm2"?"sigma_absolute_A_per_cm2":unit=="A/m2"?"sigma_absolute_A_per_m2":"sigma_absolute_A";
                for(const char* key:{"sigma_absolute_A","sigma_absolute_A_per_cm2","sigma_absolute_A_per_m2"})if(request.contains(key) && sigmaKey!=key)throw std::invalid_argument("Absolute noise floor units must match the curve current unit.");
                s.sigmaAbsolute=pyValue(request,sigmaKey.c_str(),0.);s.objectiveSwitchK=pyValue(request,"objective_switch_k",3.);
                s.monteCarloStartPerturbationPercent=pyValue(request,"start_perturbation_percent",5.);
                if(request.contains("parameters"))for(auto [name,bounds]:nb::cast<nb::dict>(request["parameters"])) {
                    const auto b=nb::cast<nb::dict>(bounds);s.parameters[nb::cast<std::string>(name)]={pyReal(b["minimum"]),pyReal(b["maximum"]),pyValue(b,"free",true)};
                }
            } else if(operation=="submit") {
                typed.operation=JFMCampaignOperation::Submit;typed.campaignId=nb::cast<std::string>(request["campaign_id"]);typed.cellIds=pyValue(request,"cell_ids",std::vector<std::string>{});
            } else if(operation=="purge_cache") {typed.operation=JFMCampaignOperation::PurgeCache;typed.campaignId=nb::cast<std::string>(request["campaign_id"]);}
            else {typed.operation=operation=="resume"?JFMCampaignOperation::Resume:JFMCampaignOperation::Cancel;typed.runIds=operation=="resume"?pyValue(request,"run_ids",std::vector<std::string>{}):nb::cast<std::vector<std::string>>(request["run_ids"]);}
            Result<JFMCampaignResponse> response=MakeOperationError(ErrorCategory::Internal,"Not submitted");
            {nb::gil_scoped_release release;response=RunJFMTypedCampaign(std::move(typed));}
            if(!response)return pyFailure(response.Error());
            nb::dict result;result["ok"]=true;result["project_id"]=project;result["campaign_id"]=response->campaignId;result["run_ids"]=response->runIds;
            if(response->plan) {
                nb::list cells;std::uint64_t draws=0;
                for(const auto& cell:response->plan->cells) {
                    const auto& input=*cell.input;draws+=input.settings.monteCarloSamples;nb::dict c;
                    c["cell_id"]=cell.id;c["curve_id"]=input.characteristic.info.id;c["model_id"]=input.characteristic.info.prefit->modelId;
                    c["temperature_K"]=*input.characteristic.info.temperatureK;c["noise_percent"]=input.settings.monteCarloNoisePercent;
                    c["sample_count"]=input.settings.monteCarloSamples;c["seed"]=input.settings.monteCarloSeed;c["model_revision"]=input.modelRevision;c["rng_contract"]=input.rngContract;cells.append(c);
                }
                result["cells"]=cells;result["requested_draws"]=draws;result["prefix_reuse"]=false;
            }
            return result;
        }
        const auto snapshot=store->GetProjectSnapshot(project);
        if(operation=="status") {
            nb::dict result;nb::list runs,campaigns;result["ok"]=true;result["project_id"]=project;
            for(const auto& c:snapshot.campaigns){nb::dict d;d["campaign_id"]=c->definition.id;d["name"]=c->definition.name;d["cell_count"]=c->cells.size();campaigns.append(d);}
            for(const auto& r:snapshot.analysisRuns) {
                if(request.contains("campaign_id") && nb::cast<std::string>(request["campaign_id"])!=r->campaignId)continue;
                nb::dict d;d["run_id"]=r->id;d["attempt_id"]=r->attemptId;d["work_id"]=r->workId;d["campaign_id"]=r->campaignId;d["cell_id"]=r->cellId;
                d["status"]=JFMRunStatusName(r->status);d["attempted"]=r->attempted;d["durable"]=r->durable;d["running"]=r->running;
                d["committed_chunks"]=r->chunks.empty()?(r->chunk.committed?1:0):r->chunks.size();d["reused_population_run_id"]=r->reusedPopulationRunId;
                d["requested"]=r->input->settings.monteCarloSamples;d["job_id"]=r->jobId;d["backend"]=r->summary.backend;d["error"]=r->error;
                d["reused_point_run_id"]=r->reusedPointRunId;d["sample_save_status"]=r->summary.sampleSaveStatus;d["sample_save_error"]=r->summary.sampleSaveError;runs.append(d);
            }
            result["runs"]=runs;result["campaigns"]=campaigns;return result;
        }
        if(operation=="results") {
            auto run=store->FindAnalysisRun(project,nb::cast<std::string>(request["run_id"]));if(!run)throw std::invalid_argument("Unknown run_id.");
            const auto unit=JFMCampaignCurrentUnit(run->input->characteristic);auto field=[&](const std::string& n){return ParameterField(n,unit!="A",false,unit=="A/m2"?"m2":"cm2");};
            nb::dict result;result["ok"]=true;result["run_id"]=run->id;result["status"]=JFMRunStatusName(run->status);
            result["accepted_count"]=run->summary.acceptedCount;result["sample_count"]=run->summary.sampleCount;result["backend"]=run->summary.backend;
            result["rng_contract"]=run->input->rngContract;result["seed"]=run->input->settings.monteCarloSeed;result["noise_percent"]=run->input->settings.monteCarloNoisePercent;
            result["temperature_K"]=*run->input->characteristic.info.temperatureK;result["error"]=run->error;result["current_unit"]=unit;
            if(run->pointFit){nb::dict parameters;for(const auto& [name,p]:run->pointFit->parameters)parameters[nb::str(field(name).c_str())]=p.value;result["point_parameters"]=parameters;}
            if(pyValue(request,"include_samples",false)) {
                Result<Ref<const JFMMonteCarloResult>> loaded=MakeOperationError(ErrorCategory::Internal,"Not loaded");
                {nb::gil_scoped_release release;loaded=ReadJFMCampaignSamples(*run);}
                if(!loaded)return pyFailure(loaded.Error());if(!*loaded)throw std::invalid_argument("Samples unavailable for this Run/output preset.");
                auto samples=*loaded;nb::list names,values;for(const auto& n:samples->parameterNames)names.append(nb::str(field(n).c_str()));
                for(std::size_t id=0;id<samples->samples.size();++id){const auto& s=samples->samples[id];nb::dict d;
                    d["sample_id"]=id;d["parameters"]=pySharedArray(s.parameters,samples);d["accepted"]=s.accepted;d["solver_converged"]=s.solverConverged;
                    d["restart_count"]=s.restartCount;d["stop_reason"]=s.stopReason;d["flat_directions"]=s.flatDirections;d["objective_chi_squared"]=s.objectiveChiSquared;values.append(d);}
                result["parameter_names"]=names;result["samples"]=values;
            }
            return result;
        }
        throw std::invalid_argument("Unknown campaign operation.");
    } catch(const std::exception& e){return pyFailure(MakeOperationError(ErrorCategory::Validation,e.what(),"JFM campaign","jfm.campaign.validation"));}
}

}

namespace SST::Prototypes::JFM {
struct JFMNativeModelEditor {
    std::mutex mutex;
    Ref<JFMWorkspaceStore> store=CreateRef<JFMWorkspaceStore>();
    Ref<JobSystem> jobs=FitJobs();
    Ref<UndoStack> history=CreateRef<UndoStack>();
    Ref<CommandRegistry> commands=CreateRef<CommandRegistry>();
    Ref<JFMModelDocuments> documents;
    ProjectHandle project=store->GetActiveProjectHandle();
    JFMNativeModelEditor() {
        commands->SetUndoStack(history);documents=CreateRef<JFMModelDocuments>(store,jobs,commands);
        auto result=documents->Edit({project,DefaultJFMModelDraft()});
        if(!result)throw std::runtime_error(result.Error().technicalDetails);
    }
};
}
namespace {
// report_prepare / report_render: the same scope builder, resolver and renderer as the JFM "Report..." panel.
struct JFMPythonReport { sst::report::Template report; sst::report::Prepared prepared; };
JFMPythonReport PrepareJFMPythonReport(std::optional<CharacteristicId> characteristic,const sst::report::Answers& answers,
    const std::string& templatePath,std::optional<ProjectHandle> project) {
    auto store=CampaignWorkspace();
    const auto state=store->CaptureProjectState(project.value_or(store->GetActiveProjectHandle()));
    if(!state)throw nb::value_error("jfm.report.validation: unknown project");
    const auto id=characteristic.value_or(state->selectedCharacteristicId);
    if(id==InvalidCharacteristicId)throw nb::value_error("jfm.report.validation: no measurement selected; pass characteristic=<id>");
    auto report=LoadJFMReportTemplate(std::filesystem::path(std::u8string(templatePath.begin(),templatePath.end())));
    auto prepared=sst::report::prepareReport(report,BuildJFMReportScope(*state,id,JFMReportBuild()),answers);
    return {std::move(report),std::move(prepared)};
}
}
NB_MODULE(sst_jfm, module)
{
    using namespace SST;
    SST::PlotEditingPython::Bind<SST::Prototypes::JFM::JFMPlotDocument>(module);
	using namespace SST::Prototypes::JFM;
    using namespace sst::math::model;
    nb::enum_<ErrorCode>(module,"RuntimeErrorCode")
        .value("ok",ErrorCode::Ok).value("invalid_model",ErrorCode::InvalidModel).value("domain",ErrorCode::Domain)
        .value("singular",ErrorCode::Singular).value("nonconvergence",ErrorCode::Nonconvergence).value("cancelled",ErrorCode::Cancelled);
    auto runtimeException=nb::exception<ModelError>(module,"RuntimeModelError");
    nb::register_exception_translator([](const std::exception_ptr& p,void* payload) {
        try {std::rethrow_exception(p);}catch(const ModelError& error) {
            auto type=static_cast<PyObject*>(payload);auto value=nb::borrow<nb::object>(type)(nb::str(error.what()));
            value.attr("code")=int(error.code);PyErr_SetObject(type,value.ptr());
        }
    },runtimeException.ptr());
    nb::enum_<ObjectiveMode>(module,"RuntimeObjective").value("signed_sigma_v1",ObjectiveMode::SignedSigmaV1)
        .value("log_legacy_v1",ObjectiveMode::LogLegacyV1).value("isc_shift_v1",ObjectiveMode::IscShiftV1);
    nb::enum_<NoiseAssumption>(module,"RuntimeNoise").value("known_gaussian",NoiseAssumption::KnownIndependentGaussian)
        .value("estimated",NoiseAssumption::Estimated).value("correlated",NoiseAssumption::Correlated).value("deterministic",NoiseAssumption::Deterministic);
    nb::enum_<Quality>(module,"RuntimeQuality").value("accepted",Quality::Accepted).value("rejected",Quality::Rejected).value("undetermined",Quality::Undetermined);
    nb::enum_<SolverStatus>(module,"RuntimeSolverStatus").value("stationary",SolverStatus::Stationary).value("max_iterations",SolverStatus::MaxIterations)
        .value("invalid",SolverStatus::Invalid).value("damping_exhausted",SolverStatus::DampingExhausted).value("cancelled",SolverStatus::Cancelled);
    nb::enum_<Identifiability>(module,"RuntimeIdentifiability").value("full_rank",Identifiability::FullRank).value("flat",Identifiability::Flat)
        .value("bound_limited",Identifiability::BoundLimited).value("unknown",Identifiability::Unknown);
    nb::enum_<AcceptanceReason>(module,"RuntimeAcceptanceReason").value("invalid",AcceptanceReason::Invalid).value("nonstationary",AcceptanceReason::Nonstationary)
        .value("rank_deficient",AcceptanceReason::RankDeficient).value("active_bounds",AcceptanceReason::ActiveBounds).value("noise_assumptions",AcceptanceReason::NoiseAssumptions)
        .value("legacy_objective",AcceptanceReason::LegacyObjective).value("no_degrees_of_freedom",AcceptanceReason::NoDegreesOfFreedom);
    nb::class_<Acceptance>(module,"RuntimeAcceptance").def_ro("validity",&Acceptance::validity).def_ro("solver_status",&Acceptance::solverStatus)
        .def_ro("identifiability",&Acceptance::identifiability).def_ro("quality",&Acceptance::quality).def_ro("reasons",&Acceptance::reasons)
        .def_ro("p_value",&Acceptance::pValue).def_ro("reduced_chi_squared",&Acceptance::reducedChiSquared);
    nb::class_<Unit>(module,"RuntimeUnit").def_ro("si_powers",&Unit::powers).def_ro("jfm_nonlinear_scale",&Unit::jfmNonlinearScale);
    nb::class_<Signature>(module,"RuntimeSignature").def_ro("unit",&Signature::unit);
    nb::class_<Parameter>(module,"RuntimeParameter").def_prop_ro("id",[](const Parameter& p){return std::uint32_t(p.id);})
        .def_rw("name",&Parameter::name).def_ro("signature",&Parameter::signature).def_rw("value",&Parameter::value)
        .def_rw("lower",&Parameter::lower).def_rw("upper",&Parameter::upper).def_rw("free",&Parameter::free);
    nb::enum_<Op>(module,"RuntimeOp")
        .value("constant",Op::Constant).value("input",Op::Input).value("parameter",Op::Parameter)
        .value("negate",Op::Negate).value("add",Op::Add).value("subtract",Op::Subtract).value("multiply",Op::Multiply)
        .value("divide",Op::Divide).value("exp",Op::Exp).value("expm1",Op::Expm1).value("log",Op::Log)
        .value("log1p",Op::Log1p).value("sqrt",Op::Sqrt).value("pow",Op::Pow).value("primitive",Op::Primitive);
    nb::enum_<JFMNodeAction>(module,"RuntimeNodeAction").value("add",JFMNodeAction::Add).value("add_block",JFMNodeAction::AddBlock)
        .value("connect",JFMNodeAction::Connect).value("disconnect",JFMNodeAction::Disconnect).value("output",JFMNodeAction::Output)
        .value("remove",JFMNodeAction::Remove).value("constant",JFMNodeAction::Constant);
    nb::class_<Node>(module,"RuntimeNode").def_prop_ro("id",[](const Node& n){return std::uint32_t(n.id);})
        .def_ro("op",&Node::op).def_ro("signature",&Node::signature)
        .def_prop_ro("operands",[](const Node& n){std::vector<std::uint32_t> ids;for(auto id:n.operands)ids.push_back(std::uint32_t(id));return ids;});
    nb::class_<JFMNodeEdit>(module,"RuntimeNodeEdit").def(nb::init<>()).def_rw("action",&JFMNodeEdit::action)
        .def_rw("op",&JFMNodeEdit::op).def_rw("pin",&JFMNodeEdit::pin).def_rw("block",&JFMNodeEdit::block)
        .def_rw("value",&JFMNodeEdit::value)
        .def_rw("unit",&JFMNodeEdit::unit)
        .def_prop_rw("node",[](const JFMNodeEdit& e){return std::uint32_t(e.node);},[](JFMNodeEdit& e,unsigned id){e.node=NodeId(id);})
        .def_prop_rw("source",[](const JFMNodeEdit& e){return std::uint32_t(e.source);},[](JFMNodeEdit& e,unsigned id){e.source=NodeId(id);});
    nb::class_<JFMModelNodeLayout>(module,"RuntimeNodeLayout").def_prop_ro("node",[](const JFMModelNodeLayout& l){return std::uint32_t(l.node);})
        .def_ro("x",&JFMModelNodeLayout::x).def_ro("y",&JFMModelNodeLayout::y).def_ro("collapsed",&JFMModelNodeLayout::collapsed);
    nb::class_<ModelDefinition>(module,"RuntimeDefinition").def_rw("parameters",&ModelDefinition::parameters)
        .def_ro("nodes",&ModelDefinition::nodes).def_prop_ro("output",[](const ModelDefinition& d){return std::uint32_t(d.output);})
        .def_ro("inputs",&ModelDefinition::inputs).def_ro("output_signature",&ModelDefinition::outputSignature);
    nb::class_<JFMRuntimeRevision>(module,"RuntimeRevision").def_prop_ro("id",[](const JFMRuntimeRevision&r){return r.model.id;})
        .def_prop_ro("revision",[](const JFMRuntimeRevision&r){return r.model.revision;});
    nb::class_<JFMModelDraft>(module,"RuntimeDraft").def(nb::init<>())
        .def_rw("text",&JFMModelDraft::text).def_rw("parameters",&JFMModelDraft::parameters)
        .def_rw("authored_ir",&JFMModelDraft::authoredIR).def_ro("ir",&JFMModelDraft::ir).def_ro("layout",&JFMModelDraft::layout)
        .def_rw("sigma_A",&JFMModelDraft::sigmaA).def_rw("samples",&JFMModelDraft::samples)
        .def_ro("revision",&JFMModelDraft::revision).def_ro("valid_revision",&JFMModelDraft::validRevision);
    nb::class_<JFMModelDiagnostic>(module,"RuntimeDiagnostic").def_ro("message",&JFMModelDiagnostic::message)
        .def_ro("code",&JFMModelDiagnostic::code).def_ro("pin",&JFMModelDiagnostic::pin)
        .def_prop_ro("node",[](const JFMModelDiagnostic& d){return std::uint32_t(d.node);})
        .def_prop_ro("begin",[](const JFMModelDiagnostic& d){return d.source.begin;})
        .def_prop_ro("end",[](const JFMModelDiagnostic& d){return d.source.end;});
    nb::class_<JFMModelPreview>(module,"RuntimePreview")
        .def_prop_ro("revision",[](const JFMModelPreview& p){return p.revision->model.revision;})
        .def_prop_ro("voltage",[](const JFMModelPreview& p){return pyArray(p.voltage,nb::cast(&p,nb::rv_policy::reference));})
        .def_prop_ro("current",[](const JFMModelPreview& p){return pyArray(p.current,nb::cast(&p,nb::rv_policy::reference));});
    nb::class_<JFMModelCompilation>(module,"RuntimeCompilation").def_ro("diagnostic",&JFMModelCompilation::diagnostic)
        .def_ro("compile_ms",&JFMModelCompilation::compileMs).def_ro("semantic_hash",&JFMModelCompilation::semanticHash)
        .def_ro("preview",&JFMModelCompilation::preview);
    module.def("runtime_default_draft",&DefaultJFMModelDraft);
    module.def("runtime_parameter",[](unsigned id,std::string name,std::string unit,double start,double lower,double upper,bool free){
        return Parameter{ParameterId(id),std::move(name),{JFMParseUnit(unit)},start,lower,upper,free};
    });
    module.def("runtime_print_formula",[](const ModelDefinition& d){return PrintJFMFormula(d);});
    nb::class_<JFMNativeModelEditor>(module,"RuntimeEditor").def(nb::init<>())
        .def_prop_ro("draft",[](JFMNativeModelEditor& e){std::scoped_lock lock(e.mutex);return e.store->GetModelDraft(e.project);})
        .def("edit",[](JFMNativeModelEditor& e,JFMModelDraft d){std::scoped_lock lock(e.mutex);
            auto result=e.documents->Edit({e.project,std::move(d)});if(!result)throw ModelError(ErrorCode::InvalidModel,{},result.Error().technicalDetails.c_str());})
        .def("next_gesture",[](JFMNativeModelEditor& e){std::scoped_lock lock(e.mutex);return e.documents->NextGesture();})
        .def("edit_node",[](JFMNativeModelEditor& e,const JFMNodeEdit& edit,std::uint64_t gesture){std::scoped_lock lock(e.mutex);
            auto result=e.documents->EditNode(e.project,edit,gesture?gesture:e.documents->NextGesture());
            if(!result)throw ModelError(e.documents->Session(e.project).nodeDiagnostic?e.documents->Session(e.project).nodeDiagnostic->code:ErrorCode::InvalidModel,
                edit.node,result.Error().technicalDetails.c_str());},nb::arg("edit"),nb::arg("gesture")=0)
        .def("move_node",[](JFMNativeModelEditor& e,unsigned node,float x,float y,bool collapsed,std::uint64_t gesture){
            std::scoped_lock lock(e.mutex);auto d=*e.store->GetModelDraft(e.project);
            auto it=std::find_if(d.layout.begin(),d.layout.end(),[&](const auto& l){return l.node==NodeId(node);});
            if(it==d.layout.end())d.layout.push_back({NodeId(node),x,y,collapsed});else *it={NodeId(node),x,y,collapsed};
            auto result=e.documents->Edit({e.project,std::move(d),gesture?gesture:e.documents->NextGesture()});
            if(!result)throw ModelError(ErrorCode::InvalidModel,NodeId(node),result.Error().technicalDetails.c_str());
        },nb::arg("node"),nb::arg("x"),nb::arg("y"),nb::arg("collapsed")=false,nb::arg("gesture")=0)
        .def("undo",[](JFMNativeModelEditor& e){std::scoped_lock lock(e.mutex);auto result=e.history->Undo();if(!result)throw std::runtime_error(result.Error().technicalDetails);})
        .def("redo",[](JFMNativeModelEditor& e){std::scoped_lock lock(e.mutex);auto result=e.history->Redo();if(!result)throw std::runtime_error(result.Error().technicalDetails);})
        .def("set_curve",[](JFMNativeModelEditor& e,nb::handle voltage,nb::handle current,double temperature){
            auto v=pyNumbers(voltage),i=pyNumbers(current);
            if(v.empty()||v.size()!=i.size()||v.size()>Limits::points||!std::isfinite(temperature)||temperature<=0)
                throw ModelError(ErrorCode::BufferSize,{},"Expected equal SI voltage/current buffers and positive T [K]");
            std::scoped_lock lock(e.mutex);JFMCharacteristic c;c.info.name="Runtime input";c.info.temperatureK=temperature;
            c.data.voltage=std::move(v);c.data.current=std::move(i);
            const auto selected=e.store->GetSelectedCharacteristicId();
            if(selected!=InvalidCharacteristicId){c.info.id=selected;(void)e.store->UpdateCharacteristicData(e.project,{std::move(c)});(void)e.store->SetTemperature(e.project,{selected},temperature);}
            else e.store->AddImportedCharacteristics({std::move(c)});
        })
        .def("wait",[](JFMNativeModelEditor& e){
            nb::gil_scoped_release release;
            for(;;) {
                {std::scoped_lock lock(e.mutex);e.documents->OnUpdate(0);auto& s=e.documents->Session(e.project);
                    if(!s.compiling&&s.compileJob)if(auto job=e.jobs->GetJob(s.compileJob);job&&job->status==JobStatus::Failed)throw std::runtime_error(job->errorMessage);
                    if(!s.compiling&&s.completion)return s.completion;
                    if(!s.compiling&&!s.status.empty())throw std::runtime_error(s.status);}
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        })
        .def("submit",[](JFMNativeModelEditor& e,bool mc){std::scoped_lock lock(e.mutex);e.documents->OnUpdate(0);
            auto result=e.documents->Run(e.project,mc);if(!result)throw ModelError(ErrorCode::InvalidModel,{},result.Error().technicalDetails.c_str());
            auto& s=e.documents->Session(e.project);auto submission=std::make_shared<JFMRuntimeSubmission>();submission->slot=s.run;submission->job=s.runJob;return submission;
        })
        .def("cancel",[](JFMNativeModelEditor& e){std::scoped_lock lock(e.mutex);e.documents->Cancel(e.project);});
    module.def("runtime_coupled_definition",&sst::physics::coupledDiodeDefinition);
    module.def("runtime_jfm_definition",[](int builtin){return sst::physics::jfmModelDefinition(sst::physics::JfmBuiltin(builtin));});
    module.def("runtime_compile",[](std::string id,std::uint64_t revision,ModelDefinition d){return CompileJFMRuntime({std::move(id),revision,std::move(d)});});
    nb::class_<JFMRuntimeData>(module,"RuntimeData").def_static("from_arrays",[](nb::handle inputs,nb::handle measured,nb::handle sigma){
        auto d=std::make_shared<JFMRuntimeData>();d->inputs=pyNumbers(inputs);d->measured=pyNumbers(measured);d->sigma=pyNumbers(sigma);return d;
    });
    nb::class_<JFMRuntimeFitRequest>(module,"RuntimeFitRequest").def(nb::init<>()).def_rw("model",&JFMRuntimeFitRequest::revision)
        .def_rw("data",&JFMRuntimeFitRequest::data).def_rw("run_id",&JFMRuntimeFitRequest::runId).def_rw("objective",&JFMRuntimeFitRequest::objective)
        .def_rw("noise",&JFMRuntimeFitRequest::noise).def_rw("iterations",&JFMRuntimeFitRequest::iterations).def_rw("samples",&JFMRuntimeFitRequest::samples)
        .def_rw("prefer_gpu",&JFMRuntimeFitRequest::preferGpu)
        .def_rw("force_gpu",&JFMRuntimeFitRequest::forceGpu)
        .def_rw("seed",&JFMRuntimeFitRequest::seed).def_prop_rw("starts",[](const JFMRuntimeFitRequest&r){
            // The request is mutable; an array must survive replacing its starts.
            auto* values=new std::vector<double>(r.starts);
            nb::capsule owner(values,[](void* p)noexcept{delete static_cast<std::vector<double>*>(p);});return pyArray(*values,owner);
        },
            [](JFMRuntimeFitRequest&r,nb::handle a){r.starts=pyNumbers(a);});
    nb::class_<JFMRuntimeRun>(module,"RuntimeRun").def_ro("run_id",&JFMRuntimeRun::id).def_ro("model_id",&JFMRuntimeRun::modelId)
        .def_ro("backend",&JFMRuntimeRun::backend).def_ro("fallback_reason",&JFMRuntimeRun::fallbackReason)
        .def_ro("gpu_compile_ms",&JFMRuntimeRun::gpuCompileMs).def_ro("gpu_run_ms",&JFMRuntimeRun::gpuRunMs)
        .def_ro("revision",&JFMRuntimeRun::revision).def_ro("acceptance",&JFMRuntimeRun::acceptance).def_ro("chi_squared",&JFMRuntimeRun::chiSquared)
        .def_prop_ro("parameters",[](const JFMRuntimeRun&r){return pyArray(r.parameters,nb::cast(&r,nb::rv_policy::reference));});
    nb::class_<JFMRuntimeResult>(module,"RuntimeResult").def_ro("fit",&JFMRuntimeResult::fit).def_ro("monte_carlo",&JFMRuntimeResult::monteCarlo)
        .def_ro("sample_acceptance",&JFMRuntimeResult::sampleAcceptance);
    nb::class_<JFMRuntimeSubmission>(module,"RuntimeSubmission").def_ro("job_id",&JFMRuntimeSubmission::job)
        .def_prop_ro("result",[](const JFMRuntimeSubmission&s){return s.slot->Snapshot();})
        .def("cancel",[](const JFMRuntimeSubmission&s){return FitJobs()->RequestCancel(s.job);})
        .def("wait",[](const JFMRuntimeSubmission&s){
            nb::gil_scoped_release release;auto jobs=FitJobs();
            for(;;) {
                auto status=jobs->GetJob(s.job);if(!status)throw std::runtime_error("Runtime job no longer available");
                if(status->status==JobStatus::Completed)return s.slot->Snapshot();
                if(status->status==JobStatus::Failed||status->status==JobStatus::Cancelled) {
                    auto failure=s.slot->Failure();
                    throw ModelError(failure?failure->code:status->status==JobStatus::Cancelled?ErrorCode::Cancelled:ErrorCode::InvalidModel,{},status->errorMessage.c_str());
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        });
    module.def("runtime_submit_native",[](JFMRuntimeFitRequest request){
        auto jobs=FitJobs();auto commands=FitCommands();auto registered=RegisterJFMRuntimeCommand(*commands,jobs);
        if(!registered)throw std::runtime_error(registered.Error().technicalDetails);
        auto s=std::make_shared<JFMRuntimeSubmission>();s->request=std::move(request);s->slot=std::make_shared<JFMRuntimeSlot>();s->request.generation=s->slot->Invalidate();
        CommandContext c;c.Set("jfm.runtime.submission",s);auto outcome=commands->Execute(CommandID("jfm.runtime.fit"),std::move(c));
        if(!outcome)throw std::runtime_error(outcome.Error().technicalDetails);return s;
    });
    nb::enum_<JFMUncertaintyQuality>(module,"UncertaintyQuality")
        .value("ok",JFMUncertaintyQuality::Ok).value("boundary",JFMUncertaintyQuality::Boundary)
        .value("multimodal",JFMUncertaintyQuality::Multimodal).value("weak",JFMUncertaintyQuality::Weak);
    nb::enum_<JFMMinimumStatus>(module,"MinimumStatus")
        .value("unchecked",JFMMinimumStatus::Unchecked).value("passed",JFMMinimumStatus::Passed).value("failed",JFMMinimumStatus::Failed);
    nb::enum_<JFMParameterClass>(module,"ParameterClass")
        .value("determined",JFMParameterClass::Determined).value("one_sided_limit",JFMParameterClass::OneSidedLimit)
        .value("not_determinable",JFMParameterClass::NotDeterminable).value("fit_unreliable",JFMParameterClass::FitUnreliable);
    nb::class_<JFMParameterDeterminability>(module,"ParameterDeterminability")
        .def_ro("classification",&JFMParameterDeterminability::classification)
        .def_ro("relative_crb",&JFMParameterDeterminability::relativeCrb)
        .def_ro("fixed",&JFMParameterDeterminability::fixed).def_ro("profiled",&JFMParameterDeterminability::profiled)
        .def_ro("conductance",&JFMParameterDeterminability::conductance)
        .def_ro("lower",&JFMParameterDeterminability::lower).def_ro("upper",&JFMParameterDeterminability::upper)
        .def_ro("lower_closed",&JFMParameterDeterminability::lowerClosed).def_ro("upper_closed",&JFMParameterDeterminability::upperClosed)
        .def_ro("confidence",&JFMParameterDeterminability::confidence).def_ro("delta_chi_squared",&JFMParameterDeterminability::deltaChiSquared)
        .def_ro("nuisance_boundary",&JFMParameterDeterminability::nuisanceBoundary)
        .def_ro("profile_interval68",&JFMParameterDeterminability::profileInterval68).def_ro("profile_interval95",&JFMParameterDeterminability::profileInterval95)
        .def_prop_ro("not_identifiable",[](const JFMParameterDeterminability& p){return JFMIsNotIdentifiable(p);})
        .def_prop_ro("resistance_bound_95",[](const JFMParameterDeterminability& p){const auto b=JFMShuntResistanceBound95(p);return std::vector<double>(b.begin(),b.end());})
        .def_ro("bound95_lower",&JFMParameterDeterminability::bound95Lower).def_ro("bound95_upper",&JFMParameterDeterminability::bound95Upper)
        .def_ro("reason",&JFMParameterDeterminability::reason).def_ro("coupling_partners",&JFMParameterDeterminability::couplingPartners);
    nb::class_<JFMDeterminability>(module,"FitDeterminability")
        .def_ro("parameters",&JFMDeterminability::parameters).def_ro("parameter_names",&JFMDeterminability::parameterNames)
        .def_ro("singular_values",&JFMDeterminability::singularValues).def_ro("weakest_directions",&JFMDeterminability::weakestDirections)
        .def_ro("screening_ms",&JFMDeterminability::screeningMilliseconds).def_ro("profile_ms",&JFMDeterminability::profileMilliseconds)
        .def_ro("profile_solves",&JFMDeterminability::profileSolves).def_ro("minimum_profile_delta",&JFMDeterminability::minimumProfileDelta).def_ro("adopted_lower_minima",&JFMDeterminability::adoptedLowerMinima)
        .def_ro("shunt_sum",&JFMDeterminability::shuntSum).def_ro("shunt_sum_standard_error",&JFMDeterminability::shuntSumStandardError);
    nb::class_<JFMParameterUncertainty>(module,"ParameterUncertainty")
        .def_ro("quality",&JFMParameterUncertainty::quality).def_ro("draws",&JFMParameterUncertainty::sampleCount)
        .def_ro("finite_count",&JFMParameterUncertainty::finiteCount).def_ro("lower_bound_count",&JFMParameterUncertainty::lowerBoundCount)
        .def_ro("upper_bound_count",&JFMParameterUncertainty::upperBoundCount).def_ro("non_stationary_count",&JFMParameterUncertainty::nonStationaryCount)
        .def_ro("conductance",&JFMParameterUncertainty::conductance).def_ro("mean",&JFMParameterUncertainty::mean)
        .def_ro("sd",&JFMParameterUncertainty::standardDeviation).def_ro("quantiles",&JFMParameterUncertainty::quantiles)
        .def_ro("resistance_lower_limit",&JFMParameterUncertainty::resistanceLowerLimit)
        .def_ro("minimum_status",&JFMParameterUncertainty::minimumStatus)
        .def_ro("interval68",&JFMParameterUncertainty::interval68).def_ro("interval95",&JFMParameterUncertainty::interval95)
        .def_ro("profile_likelihood",&JFMParameterUncertainty::profileLikelihood)
        .def_ro("interval_unavailable_reason",&JFMParameterUncertainty::intervalUnavailableReason);
    nb::class_<JFMParameterSolverSetting>(module,"ParameterSolverSetting")
        .def(nb::init<>()).def_rw("minimum",&JFMParameterSolverSetting::minimum).def_rw("maximum",&JFMParameterSolverSetting::maximum)
        .def_rw("free",&JFMParameterSolverSetting::monteCarloFree);
    nb::class_<JFMFitMonteCarloSettings>(module,"FitSettings","Absolute sigma uses the input current unit; sigma_abs_A is the legacy Ampere alias.")
        .def(nb::init<>()).def_rw("method",&JFMFitMonteCarloSettings::fitMethod).def_rw("recovery",&JFMFitMonteCarloSettings::recoveryStrategy)
        .def_rw("objective",&JFMFitMonteCarloSettings::objectiveMode).def_rw("sigma_absolute",&JFMFitMonteCarloSettings::sigmaAbsolute)
        .def_rw("sigma_abs_A",&JFMFitMonteCarloSettings::sigmaAbsolute)
        .def_rw("switch_k",&JFMFitMonteCarloSettings::objectiveSwitchK).def_rw("fit_iterations",&JFMFitMonteCarloSettings::fitMaxIterations)
        .def_rw("mc_iterations",&JFMFitMonteCarloSettings::monteCarloMaxIterations).def_rw("samples",&JFMFitMonteCarloSettings::monteCarloSamples)
        .def_rw("noise_percent",&JFMFitMonteCarloSettings::monteCarloNoisePercent).def_rw("start_perturbation_percent",&JFMFitMonteCarloSettings::monteCarloStartPerturbationPercent)
        .def_rw("seed",&JFMFitMonteCarloSettings::monteCarloSeed).def_rw("prefer_gpu",&JFMFitMonteCarloSettings::preferGpu)
        .def_rw("use_cpu_with_gpu",&JFMFitMonteCarloSettings::useCpuWithGpu).def_rw("save_samples",&JFMFitMonteCarloSettings::saveSamples)
        .def_rw("parameters",&JFMFitMonteCarloSettings::parameters);
    nb::class_<JFMMonteCarloSample>(module,"MonteCarloSample")
        .def_prop_ro("parameters",[](const JFMMonteCarloSample& r){return pyArray(r.parameters,nb::cast(&r,nb::rv_policy::reference));})
        .def_ro("chi_squared",&JFMMonteCarloSample::chiSquared).def_ro("objective_chi_squared",&JFMMonteCarloSample::objectiveChiSquared)
        .def_ro("iterations",&JFMMonteCarloSample::iterations).def_ro("accepted",&JFMMonteCarloSample::accepted)
        .def_ro("solver_converged",&JFMMonteCarloSample::solverConverged).def_ro("stop_reason",&JFMMonteCarloSample::stopReason)
        .def_ro("restart_count",&JFMMonteCarloSample::restartCount).def_ro("lm_status",&JFMMonteCarloSample::lmStatus)
        .def_ro("flat_directions",&JFMMonteCarloSample::flatDirections).def_ro("used_gpu",&JFMMonteCarloSample::usedGpu)
        .def_ro("minimum_status",&JFMMonteCarloSample::minimumStatus);
    nb::class_<JFMMonteCarloResult>(module,"MonteCarloResult")
        .def_prop_ro("sample_count",[](const JFMMonteCarloResult& r){return r.samples.size();})
        .def("sample",[](const JFMMonteCarloResult& r,std::size_t i)->const JFMMonteCarloSample&{return r.samples.at(i);},nb::rv_policy::reference_internal)
        .def_prop_ro("voltage_V",[](const JFMMonteCarloResult& r){return pyArray(r.voltage,nb::cast(&r,nb::rv_policy::reference));})
        .def_prop_ro("ideal_current",[](const JFMMonteCarloResult& r){return pyArray(r.idealCurrent,nb::cast(&r,nb::rv_policy::reference));})
        .def_prop_ro("current_sigma",[](const JFMMonteCarloResult& r){return pyArray(r.currentSigma,nb::cast(&r,nb::rv_policy::reference));})
        .def("noisy_current",[](const JFMMonteCarloResult& r,std::size_t i){
            if(i>=r.samples.size())throw nb::index_error();
            auto values=std::make_unique<std::vector<double>>(JFMMonteCarloNoisyCurve(r,i));auto* data=values.release();
            nb::capsule owner(data,[](void* p)noexcept{delete static_cast<std::vector<double>*>(p);});return pyArray(*data,owner);
        })
        .def_ro("parameter_names",&JFMMonteCarloResult::parameterNames).def_ro("uncertainty",&JFMMonteCarloResult::uncertainty)
        .def_ro("determinability",&JFMMonteCarloResult::determinability)
        .def_ro("adopted_lower_minima",&JFMMonteCarloResult::adoptedLowerMinima)
        .def_ro("current_unit",&JFMMonteCarloResult::currentUnit)
        .def_prop_ro("parameter_fields",[](const JFMMonteCarloResult& r){
            if(r.currentUnit.empty())return r.parameterNames;
            std::vector<std::string> fields;for(const auto& name:r.parameterNames)fields.push_back(ParameterField(name,r.currentUnit!="A",false,r.currentUnit=="A/m2"?"m2":"cm2"));return fields;
        })
        .def_prop_ro("parameters",[](const JFMMonteCarloResult& r) {
            // Samples own separate vectors, so this explicitly requested matrix is one packed copy.
            auto* values=new std::vector<double>;values->reserve(r.samples.size()*r.parameterNames.size());
            for(const auto& sample:r.samples)values->insert(values->end(),sample.parameters.begin(),sample.parameters.end());
            nb::capsule owner(values,[](void* p)noexcept{delete static_cast<std::vector<double>*>(p);});
            return nb::ndarray<nb::numpy,const double>(values->data(),{r.samples.size(),r.parameterNames.size()},owner);
        },nb::rv_policy::reference);
    nb::class_<StructuredError>(module,"OperationError")
        .def_ro("code",&StructuredError::code).def_ro("message",&StructuredError::userMessage)
        .def_ro("details",&StructuredError::technicalDetails).def_ro("retryable",&StructuredError::retryable)
        .def_ro("field_path",&StructuredError::fieldPath).def_ro("job_id",&StructuredError::jobId)
        .def_prop_ro("category",[](const StructuredError& error){return ErrorCategoryName(error.category);});
    nb::class_<JFMHeadlessFitResult>(module,"NativeFitResult")
        .def_ro("fit",&JFMHeadlessFitResult::fit).def_ro("job_id",&JFMHeadlessFitResult::job)
        .def_ro("summary",&JFMHeadlessFitResult::monteCarlo)
        .def_ro("project_id",&JFMHeadlessFitResult::project).def_ro("characteristic_id",&JFMHeadlessFitResult::characteristic)
        .def_ro("save_error",&JFMHeadlessFitResult::saveError).def_ro("export_error",&JFMHeadlessFitResult::exportError)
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
        nb::arg("voltage_V").noconvert(),nb::arg("current_A").noconvert(),nb::arg("temperature_K"),nb::arg("model_id"),nb::arg("parameters"),nb::arg("settings"),nb::arg("output_directory")="");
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

    nb::class_<sst::report::Question>(module,"ReportQuestion")
        .def_ro("name",&sst::report::Question::name).def_ro("text",&sst::report::Question::text)
        .def_ro("note",&sst::report::Question::note).def_ro("options",&sst::report::Question::options,"[option ID, label] pairs; answer with the ID.")
        .def("__repr__",[](const sst::report::Question& q){return "<ReportQuestion "+q.name+": "+q.text+">";});
    nb::class_<sst::report::Problem>(module,"ReportProblem")
        .def_ro("line",&sst::report::Problem::line).def_ro("message",&sst::report::Problem::message)
        .def("__repr__",[](const sst::report::Problem& p){return "<ReportProblem line "+std::to_string(p.line)+": "+p.message+">";});
    module.def("report_prepare",[](std::optional<CharacteristicId> characteristic,sst::report::Answers answers,const std::string& templatePath,std::optional<ProjectHandle> project) {
        const auto call=PrepareJFMPythonReport(characteristic,answers,templatePath,project);
        nb::dict result;
        result["ready"]=call.prepared.plan.has_value();
        result["questions"]=call.prepared.questions;result["errors"]=call.prepared.errors;
        result["answers"]=call.prepared.plan?call.prepared.plan->answers:answers;
        return result;
    },nb::arg("characteristic")=nb::none(),nb::arg("answers")=sst::report::Answers{},nb::arg("template_path")="",nb::arg("project")=nb::none(),
      "Resolve the report of one measurement (default: the selected one). ready=False lists the open questions (typed) or template errors.");
    module.def("report_render",[](const std::string& path,std::optional<CharacteristicId> characteristic,sst::report::Answers answers,const std::string& templatePath,std::optional<ProjectHandle> project) {
        const auto call=PrepareJFMPythonReport(characteristic,answers,templatePath,project);
        if(!call.prepared.errors.empty()) {
            std::string message="jfm.report.template: ";
            for(const auto& e:call.prepared.errors)message+=(e.line?"line "+std::to_string(e.line)+": ":std::string{})+e.message+"; ";
            throw nb::value_error(message.c_str());
        }
        if(!call.prepared.plan) {
            std::string message="jfm.report.questions: answer these first (answers={name: option ID}): ";
            for(const auto& q:call.prepared.questions) {
                message+=q.name+" - "+q.text+(q.note.empty()?"":" ("+q.note+")")+" Options: ";
                for(const auto& [id,label]:q.options)message+=id+" = "+label+"; ";
            }
            throw nb::value_error(message.c_str());
        }
        JFMReportOutput output;
        {
            nb::gil_scoped_release release;
            output=RenderJFMReport(call.report,*call.prepared.plan,JFMReportTimestamp());
            WriteJFMReport(output,std::filesystem::path(std::u8string(path.begin(),path.end())));
        }
        std::vector<std::string> figures;for(const auto& f:output.figures)figures.push_back(f.path);
        nb::dict result;result["path"]=path;result["figures"]=figures;result["answers"]=call.prepared.plan->answers;result["markdown"]=output.markdown;
        return result;
    },nb::arg("path"),nb::arg("characteristic")=nb::none(),nb::arg("answers")=sst::report::Answers{},nb::arg("template_path")="",nb::arg("project")=nb::none(),
      "Write <path>.md, <name>.report.json and assets/ for one measurement. Raises ValueError listing open questions or template errors.");
    module.def("campaign", &pyCampaign, nb::arg("request"));
    module.def("fit", &pyFit, nb::arg("request"), nb::arg("method")="lm");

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
        .def_ro("determinability",&JFMFitState::determinability)
        .def_prop_ro("parameters",[](const JFMFitState& f){std::unordered_map<std::string,double> values;for(const auto& [name,p]:f.parameters)values[name]=p.value;return values;},"Raw optimizer candidates in model units. Report measured values and MC intervals only for determined parameters; one-sided limits use determinability profile coordinates.")
        .def_ro("chi_squared",&JFMFitState::chiSquared).def_ro("accepted",&JFMFitState::accepted)
        .def_ro("restart_count",&JFMFitState::restartCount)
        .def_ro("minimum_status",&JFMFitState::minimumStatus)
        .def_ro("recovery_strategy",&JFMFitState::recoveryStrategy)
        .def_ro("converged",&JFMFitState::converged)
        .def_ro("stop_reason",&JFMFitState::stopReason)
        .def_ro("iterations",&JFMFitState::iterations)
        .def_ro("status",&JFMFitState::status).def_ro("model_id",&JFMFitState::modelId)
        .def_ro("reduced_chi_squared",&JFMFitState::reducedChiSquared).def_ro("backend",&JFMFitState::backend)
        .def_ro("fit_method",&JFMFitState::fitMethod).def_ro("lm_status",&JFMFitState::lmStatus)
        .def_ro("flat_directions",&JFMFitState::flatDirections).def_ro("objective",&JFMFitState::objective);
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
    nb::class_<JFMObjectiveSummary>(module,"ObjectiveSummary")
        .def_ro("mode",&JFMObjectiveSummary::mode).def_ro("current_unit",&JFMObjectiveSummary::currentUnit)
        .def_ro("shift",&JFMObjectiveSummary::shift).def_ro("sigma_absolute",&JFMObjectiveSummary::sigmaAbsolute)
        .def_ro("sigma_relative",&JFMObjectiveSummary::sigmaRelative).def_ro("switch_k",&JFMObjectiveSummary::switchK)
        .def_ro("linear_points",&JFMObjectiveSummary::linearPoints).def_ro("log_points",&JFMObjectiveSummary::logPoints);
    nb::class_<JFMMonteCarloState>(module,"MonteCarloState")
        .def_ro("status",&JFMMonteCarloState::status).def_ro("model_id",&JFMMonteCarloState::modelId)
        .def_ro("sample_count",&JFMMonteCarloState::sampleCount).def_ro("accepted_count",&JFMMonteCarloState::acceptedCount)
        .def_ro("converged_count",&JFMMonteCarloState::convergedCount).def_ro("backend",&JFMMonteCarloState::backend)
        .def_ro("sample_save_status",&JFMMonteCarloState::sampleSaveStatus).def_ro("sample_save_error",&JFMMonteCarloState::sampleSaveError)
        .def_ro("objective",&JFMMonteCarloState::objective).def_ro("warnings",&JFMMonteCarloState::warnings);
    nb::enum_<JFMCampaignOperation>(module,"CampaignOperation")
        .value("preview",JFMCampaignOperation::Preview).value("create",JFMCampaignOperation::Create)
        .value("submit",JFMCampaignOperation::Submit).value("cancel",JFMCampaignOperation::Cancel)
        .value("resume",JFMCampaignOperation::Resume).value("purge_cache",JFMCampaignOperation::PurgeCache);
    nb::enum_<JFMCampaignType>(module,"CampaignType")
        .value("measurement_bootstrap",JFMCampaignType::MeasurementBootstrap).value("noise_sensitivity",JFMCampaignType::NoiseSensitivity)
        .value("known_truth_closure",JFMCampaignType::KnownTruthClosure);
    nb::enum_<JFMCampaignBackend>(module,"CampaignBackend").value("cpu_fp64",JFMCampaignBackend::CpuFp64).value("gpu_fp64",JFMCampaignBackend::GpuFp64);
    nb::enum_<JFMCampaignOutput>(module,"CampaignOutput").value("parameter_samples",JFMCampaignOutput::ParameterSamples).value("summary_only",JFMCampaignOutput::SummaryOnly);
    nb::enum_<JFMRunStatus>(module,"RunStatus")
        .value("queued",JFMRunStatus::Queued).value("prefitting",JFMRunStatus::Prefitting).value("fitting",JFMRunStatus::Fitting)
        .value("sampling",JFMRunStatus::Sampling).value("saving",JFMRunStatus::Saving).value("completed",JFMRunStatus::Completed)
        .value("failed",JFMRunStatus::Failed).value("cancelled",JFMRunStatus::Cancelled).value("interrupted",JFMRunStatus::Interrupted);
    nb::class_<JFMModelPlan>(module,"ModelPlan").def(nb::init<>()).def_rw("model_id",&JFMModelPlan::modelId).def_rw("revision",&JFMModelPlan::revision);
    nb::class_<JFMCampaignDefinition>(module,"CampaignDefinition").def(nb::init<>())
        .def_rw("name",&JFMCampaignDefinition::name).def_rw("type",&JFMCampaignDefinition::type).def_rw("curves",&JFMCampaignDefinition::curves)
        .def_rw("models",&JFMCampaignDefinition::models).def_rw("noise_percent",&JFMCampaignDefinition::noisePercent)
        .def_rw("sample_counts",&JFMCampaignDefinition::sampleCounts).def_rw("seeds",&JFMCampaignDefinition::seeds)
        .def_rw("settings",&JFMCampaignDefinition::settings).def_rw("backend",&JFMCampaignDefinition::backend)
        .def_rw("output",&JFMCampaignDefinition::output).def_rw("chunk_size",&JFMCampaignDefinition::chunkSize)
        .def_rw("disk_budget_bytes",&JFMCampaignDefinition::diskBudgetBytes);
    nb::class_<JFMCampaignRequest>(module,"CampaignRequest").def(nb::init<>())
        .def_rw("operation",&JFMCampaignRequest::operation).def_rw("project_id",&JFMCampaignRequest::project)
        .def_rw("definition",&JFMCampaignRequest::definition).def_rw("campaign_id",&JFMCampaignRequest::campaignId)
        .def_rw("cell_ids",&JFMCampaignRequest::cellIds).def_rw("run_ids",&JFMCampaignRequest::runIds);
    nb::class_<JFMCampaignResponse>(module,"CampaignResponse")
        .def_ro("campaign_id",&JFMCampaignResponse::campaignId).def_ro("run_ids",&JFMCampaignResponse::runIds)
        .def_ro("plan",&JFMCampaignResponse::plan);
    nb::class_<JFMCampaign>(module,"Campaign").def_prop_ro("definition",[](const JFMCampaign& c){return c.definition;}).def_ro("cells",&JFMCampaign::cells);
    nb::class_<JFMCampaignCell>(module,"CampaignCell").def_ro("cell_id",&JFMCampaignCell::id).def_ro("input",&JFMCampaignCell::input);
    nb::class_<JFMRunInput>(module,"RunInput").def_prop_ro("settings",[](const JFMRunInput& r){return r.settings;})
        .def_ro("rng_contract",&JFMRunInput::rngContract).def_ro("model_revision",&JFMRunInput::modelRevision);
    nb::class_<JFMRunRecord>(module,"RunRecord")
        .def_ro("run_id",&JFMRunRecord::id).def_ro("campaign_id",&JFMRunRecord::campaignId).def_ro("cell_id",&JFMRunRecord::cellId)
        .def_ro("status",&JFMRunRecord::status).def_ro("job_id",&JFMRunRecord::jobId).def_ro("attempted",&JFMRunRecord::attempted)
        .def_ro("durable",&JFMRunRecord::durable).def_ro("running",&JFMRunRecord::running).def_ro("error",&JFMRunRecord::error)
        .def_ro("input",&JFMRunRecord::input).def_ro("summary",&JFMRunRecord::summary).def_ro("point_fit",&JFMRunRecord::pointFit);
    module.def("campaign_native",[](JFMCampaignRequest request){
        nb::gil_scoped_release release;auto result=RunJFMTypedCampaign(std::move(request));
        if(!result)throw std::invalid_argument(result.Error().code+": "+result.Error().technicalDetails);return std::move(*result);
    },nb::arg("request"));
    module.def("campaign_runs",[](ProjectHandle project){
        auto store=CampaignWorkspace();if(!store->CaptureProjectState(project))throw nb::value_error("jfm.campaign.validation: unknown project_id");
        return store->GetProjectSnapshot(project).analysisRuns;
    },nb::arg("project_id"));
    module.def("campaign_samples",[](ProjectHandle project,const std::string& id){
        nb::gil_scoped_release release;auto run=CampaignWorkspace()->FindAnalysisRun(project,id);
        if(!run)throw std::invalid_argument("jfm.campaign.validation: unknown run_id");auto result=ReadJFMCampaignSamples(*run);
        if(!result)throw std::runtime_error(result.Error().code+": "+result.Error().technicalDetails);return *result;
    },nb::arg("project_id"),nb::arg("run_id"));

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

