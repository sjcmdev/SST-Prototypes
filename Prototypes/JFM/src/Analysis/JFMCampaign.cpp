#include "Core/dspch.hpp"
#include "Analysis/JFMCampaign.hpp"
#include "Analysis/JFMFitEngine.hpp"
#include "Core/Diagnostics/OperationOutcome.hpp"
#include "Core/BuildInfo.hpp"
#include "Core/Logging/Logger.hpp"
#include <atomic>
#include <chrono>
#include <cmath>
#include <ctime>

namespace SST::Prototypes::JFM {
std::string JFMCampaignUtcNow() {
    const auto now=std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());std::tm utc{};gmtime_s(&utc,&now);
    char text[32]{};std::strftime(text,sizeof(text),"%Y-%m-%dT%H:%M:%SZ",&utc);return text;
}
std::string NewJFMCampaignId(const char* prefix) {
    static std::atomic_uint64_t next{0};
    return std::string(prefix)+"-"+Logger::SessionId()+"-"+std::to_string(++next);
}
const std::string& JFMCampaignBuildIdentity() {
    static const auto identity=[] {
        const auto& build=GetBuildInfo();
        return std::string(build.sourceSha256)+"/"+std::string(build.dependencySha256)+"/"+
            std::string(build.toolchain)+"/"+std::string(build.configuration);
    }();
    return identity;
}
const char* JFMRunStatusName(JFMRunStatus status) {
    switch(status) {
    case JFMRunStatus::Queued:return "queued";
    case JFMRunStatus::Prefitting:return "prefitting";
    case JFMRunStatus::Fitting:return "fitting";
    case JFMRunStatus::Sampling:return "sampling";
    case JFMRunStatus::Saving:return "saving";
    case JFMRunStatus::Completed:return "completed";
    case JFMRunStatus::Failed:return "failed";
    case JFMRunStatus::Cancelled:return "cancelled";
    case JFMRunStatus::Interrupted:return "interrupted";
    }
    return "unknown";
}
bool JFMRunFinished(JFMRunStatus status) { return status>=JFMRunStatus::Completed; }
std::string JFMCampaignCurrentUnit(const JFMCharacteristicRecord& curve) {
    const bool density=curve.data?!curve.data->currentDensity.empty():std::any_of(curve.info.columns.begin(),curve.info.columns.end(),[](const auto& c){return c.role=="current_density";});
    const std::string role=density?"current_density":"current";
    for(const auto& column:curve.info.columns)if(column.role==role && !column.unit.empty())return column.unit;
    return density?"A/m2":"A";
}
bool JFMSamePointInput(const JFMRunInput& a,const JFMRunInput& b) {
    const auto& x=a.characteristic; const auto& y=b.characteristic;
    const auto& s=a.settings; const auto& t=b.settings;
    return a.buildIdentity==b.buildIdentity && a.modelRevision==b.modelRevision && a.solverPolicy==b.solverPolicy && a.rngContract==b.rngContract
        && x.data && y.data && *x.data==*y.data && x.info.temperatureK==y.info.temperatureK
        && x.info.columns==y.info.columns && x.info.sweep==y.info.sweep && x.info.measurement==y.info.measurement
        && x.info.metadata==y.info.metadata && x.info.prefit==y.info.prefit
        && s.recoveryStrategy==t.recoveryStrategy && s.fitMethod==t.fitMethod && s.fitMaxIterations==t.fitMaxIterations
        && s.fitReducedChiSquaredTolerance==t.fitReducedChiSquaredTolerance && s.objectiveMode==t.objectiveMode
        && s.objectiveSwitchK==t.objectiveSwitchK && s.sigmaAbsolute==t.sigmaAbsolute
        && s.monteCarloNoisePercent==t.monteCarloNoisePercent && s.parameters==t.parameters
        && s.preferGpu==t.preferGpu && s.useCpuWithGpu==t.useCpuWithGpu;
}
bool JFMSamePopulationInput(const JFMRunInput& a,const JFMRunInput& b) {
    const auto& s=a.settings;const auto& t=b.settings;
    return JFMSamePointInput(a,b) && a.output==b.output
        && s.monteCarloSamples==t.monteCarloSamples && s.monteCarloSeed==t.monteCarloSeed
        && s.monteCarloMaxIterations==t.monteCarloMaxIterations
        && s.monteCarloStartPerturbationPercent==t.monteCarloStartPerturbationPercent;
}
Result<JFMCampaign> PlanJFMCampaign(JFMCampaignDefinition d,const std::vector<JFMCharacteristicRecord>& curves) {
    const auto invalid=[](const std::string& reason)->Result<JFMCampaign> {
        return MakeOperationError(ErrorCategory::Validation,reason,"JFM campaign","jfm.campaign.validation");
    };
    if(d.type==JFMCampaignType::KnownTruthClosure)
        return invalid("KnownTruthClosure is reserved for C3: truth fixture revision, outer K, confirmation family and fresh measurement pipeline are required.");
    if(d.backend!=JFMCampaignBackend::CpuFp64 && d.backend!=JFMCampaignBackend::GpuFp64)
        return invalid("Unsupported campaign backend; FP32 remains experimental.");
    if(d.backend==JFMCampaignBackend::GpuFp64 && d.settings.fitMethod!="lm")
        return invalid("Campaign GPU FP64 matching validation covers LM only; select CPU FP64 for NM.");
    if(d.curves.empty() || d.models.empty() || d.noisePercent.empty() || d.sampleCounts.empty() || d.seeds.empty())
        return invalid("Campaign matrix requires curves, models, noise_percent, sample_counts and seeds.");
    if(d.chunkSize<1 || d.chunkSize>1048576 || d.diskBudgetBytes<1)
        return invalid("Invalid chunk_size or disk_budget_bytes.");
    const auto& s=d.settings;
    if((s.recoveryStrategy!="single_start" && s.recoveryStrategy!="local2_v1" && s.recoveryStrategy!="hybrid_v1") || (s.fitMethod!="lm" && s.fitMethod!="nm") || s.fitMaxIterations<1 || s.monteCarloMaxIterations<1
        || !std::isfinite(s.sigmaAbsolute) || s.sigmaAbsolute<0 || !std::isfinite(s.objectiveSwitchK) || s.objectiveSwitchK<=0
        || !std::isfinite(s.monteCarloStartPerturbationPercent) || s.monteCarloStartPerturbationPercent<0
        || (s.objectiveMode!="auto" && s.objectiveMode!="signed_sigma" && s.objectiveMode!="isc_shift" && s.objectiveMode!="log_legacy"))
        return invalid("Invalid solver, objective, budget or noise floor.");
    for(const auto& [name,bound]:s.parameters)
        if(!std::isfinite(bound.minimum) || !std::isfinite(bound.maximum) || bound.minimum>bound.maximum)
            return invalid("Invalid parameter bounds: "+name);
    std::size_t count=1;
    for(auto size:{d.curves.size(),d.models.size(),d.noisePercent.size(),d.sampleCounts.size(),d.seeds.size()}) {
        if(size>4096/count) return invalid("Campaign exceeds the C1 limit of 4096 cells; split the plan.");
        count*=size;
    }
    d.id=NewJFMCampaignId("campaign");
    JFMCampaign plan; plan.definition=std::move(d);
    std::optional<std::string> currentUnits;
    for(auto id:plan.definition.curves) {
        const auto found=std::find_if(curves.begin(),curves.end(),[&](const auto& c){return c.info.id==id;});
        if(found==curves.end() || !found->data || found->data->voltage.empty()
            || !found->info.temperatureK || !std::isfinite(*found->info.temperatureK) || *found->info.temperatureK<=0
            || found->data->voltage.size()>INT32_MAX)
            return invalid("Missing curve data or temperature_K: "+std::to_string(id));
        const auto unit=JFMCampaignCurrentUnit(*found);
        if(unit!="A" && unit!="A/cm2" && unit!="A/m2")return invalid("Unsupported current unit: "+unit+". Import A, A/cm2 or A/m2 explicitly.");
        if(currentUnits && *currentUnits!=unit)return invalid("Use one current unit per campaign: separate A, A/cm2 and A/m2 curve sets.");
        currentUnits=unit;
        const auto data=CreateRef<const JFMCharacteristicData>(*found->data);
        if(data->voltage.size()!=data->current.size() && data->voltage.size()!=data->currentDensity.size())
            return invalid("Voltage and current dimensions differ.");
        for(double v:data->voltage) if(!std::isfinite(v)) return invalid("Non-finite voltage_V.");
        for(const auto* values:{&data->current,&data->currentDensity})
            for(double value:*values) if(!std::isfinite(value)) return invalid("Non-finite current.");
        for(auto& model:plan.definition.models) {
            if(JFMModelParameterNames(model.modelId).empty()) return invalid("Unknown model: "+model.modelId);
            if(plan.definition.backend==JFMCampaignBackend::GpuFp64 && model.modelId!="SD-RsRsh" && model.modelId!="SD-RsRsh-alpha-Rsh2")
                return invalid("Campaign GPU FP64 matching validation covers SD-RsRsh and SD-RsRsh-alpha-Rsh2; select CPU FP64 for "+model.modelId+".");
            const std::string revision="builtin-Drobiazg31-32/"+model.modelId+"/"+std::string(GetBuildInfo().sourceSha256);
            if(!model.revision.empty() && model.revision!=revision) return invalid("Model revision is unavailable in this build.");
            model.revision=revision;
            for(double noise:plan.definition.noisePercent) for(int n:plan.definition.sampleCounts) for(auto seed:plan.definition.seeds) {
                if(!std::isfinite(noise) || noise<0 || noise>100 || n<1 || n>JFMMonteCarloSampleLimit(model.modelId))
                    return invalid("Invalid noise_percent or sample_count; respect the engine sample memory budget and RNG v2 31-bit counters.");
                auto input=CreateRef<JFMRunInput>(); input->characteristic=*found; input->characteristic.data=data;
                auto& info=input->characteristic.info; info.fit.reset(); info.monteCarlo.reset();
                if(!info.prefit) info.prefit=JFMPrefitState{};
                else if(info.prefit->modelId!=model.modelId) {
                    info.prefit->status="not_started";info.prefit->parameters.clear();info.prefit->warnings.clear();
                }
                info.prefit->modelId=model.modelId; info.prefit->autoModelSelection=false;
                input->modelRevision=revision; input->buildIdentity=JFMCampaignBuildIdentity(); input->output=plan.definition.output;
                input->settings=plan.definition.settings; input->settings.preferGpu=plan.definition.backend==JFMCampaignBackend::GpuFp64; input->settings.useCpuWithGpu=false;
                info.metadata.erase(JFMCampaignGpuValidationKey);
                if(input->settings.preferGpu)info.metadata[JFMCampaignGpuValidationKey]=JFMCampaignGpuValidationRecord;
                input->settings.monteCarloNoisePercent=noise; input->settings.monteCarloSamples=n; input->settings.monteCarloSeed=seed;
                // Persistence is performed by the campaign job; never allocate repeated noisy curves.
                input->settings.saveSamples=false; input->settings.savedSampleLimit=0;
                plan.cells.push_back({NewJFMCampaignId("cell"),std::move(input)});
            }
        }
    }
    return plan;
}
}
