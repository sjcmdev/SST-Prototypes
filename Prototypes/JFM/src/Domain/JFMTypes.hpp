#pragma once

#include "Core/Utils/Memory.hpp"
#include "Domain/JFMFitSettings.hpp"
#include "Domain/JFMRuntimeTypes.hpp"
#include "Core/Utils/Path.hpp"

#include <sst/ui/Plot/Model.hpp>
#include <sst/plotlab/ImportWorkflow.hpp>

#include <array>
#include <bit>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace SST::Prototypes::JFM
{
	inline constexpr int JFMProjectSchemaVersion = 7;
	using ProjectHandle = std::uint64_t;
	inline constexpr ProjectHandle InvalidProjectHandle = 0;
	using JFMOperationId = std::uint64_t;
	inline constexpr JFMOperationId InvalidJFMOperationId = 0;
	using CharacteristicId = std::uint64_t;
	inline constexpr CharacteristicId InvalidCharacteristicId = 0;

	struct JFMCharacteristicRef
	{
		ProjectHandle project = InvalidProjectHandle;
		CharacteristicId characteristic = InvalidCharacteristicId;

		[[nodiscard]] bool IsValid() const noexcept
		{
			return project != InvalidProjectHandle && characteristic != InvalidCharacteristicId;
		}

		bool operator==(const JFMCharacteristicRef &) const = default;
	};

	enum class JFMTreeItemKind
	{
		None,
		Project,
		Group,
		Series,
		Characteristic
	};

	struct JFMTreeItemRef
	{
		ProjectHandle project = InvalidProjectHandle;
		JFMTreeItemKind kind = JFMTreeItemKind::None;
		std::string id;
		std::vector<CharacteristicId> characteristicIds;

		[[nodiscard]] bool IsValid() const noexcept
		{
			return project != InvalidProjectHandle && kind != JFMTreeItemKind::None;
		}
	};

	struct JFMColumn
	{
		std::string name;
		std::string unit;
		std::string role;
        bool operator==(const JFMColumn&) const = default;
	};

	struct JFMSweepInfo
	{
		std::string direction;
		std::optional<double> vStart;
		std::optional<double> vStop;
		std::size_t pointCount = 0;
        bool operator==(const JFMSweepInfo&) const = default;
	};

	struct JFMQualityControl
	{
		bool nonMonotonicSweep = false;
		bool hasMissingTemperature = false;
		std::vector<std::string> warnings;
	};

	struct JFMNameVariableRule
	{
		bool operator==(const JFMNameVariableRule&) const = default;
		std::string name;
		std::string source = "stem";
		int tokenIndex = -1;
		int substringStart = 0;
		int substringLength = -1;
	};

	struct JFMImportOptions
	{
		bool operator==(const JFMImportOptions&) const = default;
		std::string parser = "auto";
		std::string namePattern = "{stem}";
		std::string shortNamePattern;
		std::string variableDelimiter = "_";
		std::vector<JFMNameVariableRule> customVariables;
		std::string delimiter;
		std::string decimalSeparator = "auto";
		std::string temperatureExtraction = "auto";
		std::string seriesLayout = "auto";
		bool splitForwardReverse = true;
		std::unordered_map<std::string, double> seriesTemperaturesK;
		std::string customScriptPath;
		std::optional<sst::plotlab::ImportRecipe> measurementProfile;
	};

	struct JFMParameterEstimate
	{
		double value = 0.0;
		std::optional<double> standardError;
		std::string source;
		std::vector<std::string> warnings;
        bool operator==(const JFMParameterEstimate&) const = default;
	};

	struct JFMFitRange
	{
		std::size_t lowerIndex = 0;
		std::size_t upperIndex = 0;
		double lowerVoltage = 0.0;
		double upperVoltage = 0.0;
		std::string reason = "automatic";
        bool operator==(const JFMFitRange&) const = default;
	};

	struct JFMPrefitState
	{
		std::string modelId = "SD-RsRsh";
		std::string status = "not_started";
		std::optional<double> manualLowerVoltage;
		std::optional<double> manualUpperVoltage;
		JFMFitRange fitRange;
		std::unordered_map<std::string, JFMParameterEstimate> parameters;
		std::vector<std::string> warnings;
		// When true, JFMPrefitJob runs the Python hierarchical branch/model/range
		// search (auto_prefit_characteristic) instead of prefitting the fixed
		// modelId above (docs/model-detection.md §12.3). Sticky across re-fits
		// until an explicit manual model/range edit turns it back off.
		bool autoModelSelection = false;
        bool recomputeForMonteCarlo = false; // Default: MC draws reuse the measured curve's prefit window and start; true repeats the full prefit on each draw.
        bool operator==(const JFMPrefitState&) const = default;
	};

	struct JFMPrefitCurve
	{
		std::vector<double> voltage;
		std::vector<double> current;
	};

    enum class JFMMinimumStatus { Unchecked, Passed, Failed };

    enum class JFMParameterClass { Determined, OneSidedLimit, NotDeterminable, FitUnreliable };

    inline const char* JFMParameterClassName(JFMParameterClass value) noexcept {
        switch(value) {
        case JFMParameterClass::Determined:return "determined";
        case JFMParameterClass::OneSidedLimit:return "one-sided limit";
        case JFMParameterClass::NotDeterminable:return "not determinable from this curve";
        default:return "fit unreliable";
        }
    }

    struct JFMParameterDeterminability {
        JFMParameterClass classification = JFMParameterClass::FitUnreliable;
        std::optional<double> relativeCrb;
        bool fixed = false, profiled = false, conductance = false;
        bool lowerClosed = false, upperClosed = false;
        std::optional<double> lower, upper; // Profile crossings in theta, or G/G2 for shunts; never a search bound.
        double confidence = .95, deltaChiSquared = 3.841458820694124;
        bool nuisanceBoundary = false;
        std::optional<std::array<double,2>> profileInterval68, profileInterval95; // Nuisance-refitted LR, nominal delta=1/3.841458820694124.
        std::optional<double> bound95Lower, bound95Upper; // One-sided 95 % profile crossings, G/G2 for shunts; absent = open side.
        std::string reason = "diagnostics unavailable; refit this curve";
        std::vector<std::string> couplingPartners;
        bool operator==(const JFMParameterDeterminability&) const = default;
    };

    // Typed flag: a shunt conductance whose profile is open on at least one side. Its MC spread is not an sd.
    inline bool JFMIsNotIdentifiable(const JFMParameterDeterminability& p) noexcept {
        return p.conductance && p.profiled && !p.fixed
            && (p.classification == JFMParameterClass::OneSidedLimit || p.classification == JFMParameterClass::NotDeterminable);
    }
    // One-sided 95 % bound in resistance units {lower, upper}: R >= 1/G_upper and R <= 1/G_lower; NaN where the side is open.
    inline std::array<double, 2> JFMShuntResistanceBound95(const JFMParameterDeterminability& p) noexcept {
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const double lower = p.bound95Upper && *p.bound95Upper > 0 ? 1.0 / *p.bound95Upper : nan;
        const double upper = p.bound95Lower && *p.bound95Lower > 0 ? 1.0 / *p.bound95Lower : nan;
        return {lower, upper};
    }

    struct JFMDeterminability {
        std::unordered_map<std::string, JFMParameterDeterminability> parameters;
        std::vector<std::string> parameterNames; // Free coordinates, in SVD order.
        std::vector<double> singularValues, weakestDirections; // Two right singular vectors, row-major.
        double screeningMilliseconds = 0, profileMilliseconds = 0, minimumProfileDelta = 0;
        int profileSolves = 0;
        int adoptedLowerMinima = 0; // fitfix8: times a lower profile minimum replaced the point fit (bounded, lm::maxLowerMinimumAdoptions).
        std::optional<double> shuntSum, shuntSumStandardError; // G+G2, only at alpha=1 and invariant to the null space.
    };

    struct JFMObjectiveSummary
    {
        std::string mode = "log_legacy";
        std::string currentUnit = "A";
        double shift = 0;
        double sigmaAbsolute = 0;
        double sigmaRelative = 0;
        double switchK = 3;
        int linearPoints = 0;
        int logPoints = 0;
    };
	struct JFMFitState
	{
		std::string modelId = "SD-RsRsh";
		std::string status = "not_started";
		JFMFitRange fitRange;
		std::unordered_map<std::string, JFMParameterEstimate> parameters;
		double chiSquared = 0.0;
		double reducedChiSquared = 0.0;
		int iterations = 0;
		bool converged = false;
        JFMObjectiveSummary objective;
        bool accepted = false;
        bool flatDirections = false;
        std::string fitMethod = "NM";
        std::string recoveryStrategy = "single_start";
        std::string stopReason = "unknown";
        int lmStatus = -1;
        int restartCount = 0;
		std::string backend = "cpu";
		std::vector<std::string> warnings;
        JFMMinimumStatus minimumStatus = JFMMinimumStatus::Unchecked;
		JFMDeterminability determinability;
	};

	struct JFMFitCurve
	{
		std::vector<double> voltage;
		std::vector<double> current;
	};

	struct JFMMonteCarloState
	{
        JFMObjectiveSummary objective;
		std::string modelId = "SD-RsRsh";
		std::string status = "not_started";
		int sampleCount = 0;
		int acceptedCount = 0;
		int convergedCount = 0;
		double noisePercent = 0.0;
		double startPerturbationPercent = 0.0;
		std::uint32_t seed = 42;
		std::string backend;
		Path outputPath;
        std::string sampleSaveStatus = "not_requested";
        std::string sampleSaveError;
        std::string sampleStorageId;
		double totalMilliseconds = 0.0;
		std::vector<std::string> warnings;
	};

	struct JFMMonteCarloSample
	{
		std::vector<double> parameters;
		double chiSquared = 0.0;
		double reducedChiSquared = 0.0;
		int iterations = 0;
        bool converged = false; // Legacy accepted flag retained for saved data.
        bool accepted = converged;
        bool solverConverged = false;
        std::string stopReason = "unknown";
        std::string fitMethod = "NM";
        bool flatDirections = false;
        bool usedGpu = false;
        int lmStatus = -1;
        int restartCount = 0;
        double objectiveChiSquared = 0.0;
        int linearPoints = 0;
        int logPoints = 0;
        JFMMinimumStatus minimumStatus = JFMMinimumStatus::Unchecked;
    };

    enum class JFMUncertaintyQuality { Ok, Boundary, Multimodal, Weak };

    struct JFMParameterUncertainty
    {
        JFMMinimumStatus minimumStatus = JFMMinimumStatus::Unchecked;
        std::optional<std::array<double, 2>> interval68, interval95; // Reported CI in the summary coordinate; quantiles below remain MC spread.
        bool profileLikelihood = false;
        std::string intervalUnavailableReason;
        std::size_t sampleCount = 0, finiteCount = 0;
        std::size_t lowerBoundCount = 0, upperBoundCount = 0, nonStationaryCount = 0;
        JFMUncertaintyQuality quality = JFMUncertaintyQuality::Weak;
        bool conductance = false; // Rsh/Rsh2 summaries use G=1/R, with physical lower bound zero.
        double mean = 0.0, standardDeviation = 0.0;
        std::array<double, 5> quantiles{}; // Empirical p2.5, p16, p50, p84, p97.5; not calibrated CI.
        std::optional<double> resistanceLowerLimit; // 1 / G(p97.5), an empirical one-sided spread limit.
    };

    struct JFMMonteCarloResult
	{
		std::vector<std::string> parameterNames;
		int freeParameterCount = 0;
		int fitPointCount = 0; // Fit-window points used by the draws; 0 = unknown (legacy file), dof then falls back to the full curve.
		bool confidenceAvailable = true;
		std::vector<JFMMonteCarloSample> samples;
        std::vector<double> parameterLowerBounds, parameterUpperBounds;
        std::vector<bool> parameterFree;
        std::vector<JFMParameterUncertainty> uncertainty;
		std::vector<double> voltage;
		std::vector<double> idealCurrent;
        std::vector<double> currentSigma;
		// Live noisy data: at most 16 MiB, and no more than the requested saved-sample prefix.
		std::vector<double> noisyCurrent;
		// Persisted recipe reproduces all sample IDs without storing repeated noisy curves.
		std::optional<std::uint64_t> noiseSeed;
		std::optional<std::uint64_t> firstSampleId; // Present only in campaign chunk schema jfm.mc.3.
		int noiseRecipeVersion = 2; // HDF5 without a version uses the historical v1 recipe.
		std::vector<double> noiseAmplitude;
        std::vector<int> noisePointIndices; // Full-curve points preserve the previous window's noise counters.
        JFMMinimumStatus pointMinimumStatus = JFMMinimumStatus::Unchecked;
        int adoptedLowerMinima = 0; // From the fit's determinability; receipts let a closure run count adoptions.
        bool estimatorParity = false; // Older populations retain spread, never acquire a corrected-estimator interval.
        std::vector<JFMParameterDeterminability> determinability; // Same order as parameterNames; legacy populations leave empty.
        std::string currentUnit; // Runtime metadata comes from the objective/project manifest, not numeric HDF5 datasets.
	};
    // Residual degrees of freedom of the fit window; legacy results without fitPointCount fall back to the stored curve.
    inline int JFMMonteCarloFitDof(const JFMMonteCarloResult& result) noexcept {
        const int points = result.fitPointCount > 0 ? result.fitPointCount : static_cast<int>(result.voltage.size());
        return points - result.freeParameterCount;
    }

	struct JFMMonteCarloBundleRecord
	{
		CharacteristicId characteristic = InvalidCharacteristicId;
		Ref<const JFMMonteCarloResult> result;
	};

	struct JFMArrheniusLayoutStyle
	{
		std::array<float, 4> color{0.26f, 0.47f, 0.86f, 1.0f};
		float pointSize = 5.0f;
		float lineWeight = 1.5f;
		int drawMode = 2;
		int marker = 0;
		bool visible = true;
	};

	struct JFMArrheniusFitLayout
	{
        double slope = 0, intercept = 0, slopeStd = 0, interceptStd = 0, rSquared = 0, eaEv = 0, eaStd = 0, prefactor = 0;
		std::string name;
		std::string modelName;
		int model = 0;
		int lower = 0;
		int upper = 0;
		std::array<float, 4> color{0.90f, 0.42f, 0.18f, 1.0f};
		float lineWeight = 2.5f;
		bool visible = true;
	};

	struct JFMArrheniusSeriesLayout
	{
		int sourceMode = 0;
		std::string sourceId;
		std::string title;
		int lower = 0;
		int upper = 0;
		JFMArrheniusLayoutStyle style;
		JFMArrheniusLayoutStyle tunedStyle{{1.0f, 0.52f, 0.10f, 1.0f}, 5.0f, 1.5f, 2, 0, false};
		std::vector<JFMArrheniusFitLayout> fits;
	};

	struct JFMArrheniusPlotLayout
	{
		std::uint64_t id = 0;
		std::string title;
		int quantity = 3;
		int fitModel = 0;
		bool preferFit = true;
		bool autoRefit = true;
		bool open = true;
		int dockSlot = -1;
		int activeSeries = 0;
		std::vector<JFMArrheniusSeriesLayout> series;
	};

	struct JFMArrheniusLayoutDocument
	{
		std::vector<JFMArrheniusPlotLayout> plots;
	};

	enum class JFMImportPlacement
	{
		NewSeries,
		ExistingSeries,
		PreserveFolderTree
	};

	struct JFMCharacteristicInfo
	{
		CharacteristicId id = InvalidCharacteristicId;
		std::string name;
		std::string measurement = "IV";
		Path sourcePath;
		std::string sourceRecordKey;
		std::string parser;
		std::optional<double> temperatureK;
		std::string temperatureSource = "missing";
		std::vector<JFMColumn> columns;
		JFMSweepInfo sweep;
		JFMQualityControl qc;
		std::unordered_map<std::string, std::string> metadata;
		std::vector<sst::plotlab::MetadataField> importMetadata;
		std::optional<sst::ui::plot::Color> plotColor;
		JFMImportOptions importOptions;
		std::optional<JFMPrefitState> prefit;
		std::optional<JFMFitState> fit;
		std::optional<JFMMonteCarloState> monteCarlo;
		std::optional<JFMFitMonteCarloSettings> lastFitSettings;
        bool lastFitUsedTunedStart = false;
		std::optional<JFMFitMonteCarloSettings> lastMonteCarloSettings;
		std::optional<std::array<std::uint64_t, 3>> sourceFingerprint;
		std::string refreshWarning;
		std::optional<std::array<std::uint64_t,3>> importBaseline;
	};

	struct JFMCharacteristicData
	{
		std::vector<double> voltage;
		std::vector<double> current;
		std::vector<double> currentDensity;
        bool operator==(const JFMCharacteristicData&) const = default;
	};

    // Fitting retains imported values; current-density columns take precedence over current.
    inline std::array<std::string,2> JFMMeasurementUnits(const JFMCharacteristicInfo* info)
    {
        auto columnIndex = [&](std::string_view role, std::size_t fallback) {
            if (info) for (std::size_t i = 0; i < info->columns.size(); ++i)
                if (info->columns[i].role == role) return i;
            return fallback;
        };
        auto unitAt = [&](std::size_t index, const char* fallback) {
            return info && index < info->columns.size() && !info->columns[index].unit.empty()
                ? info->columns[index].unit : std::string(fallback);
        };
        const auto voltage = unitAt(columnIndex("voltage", 0), "V");
        const auto current = unitAt(columnIndex("current_density", columnIndex("current", 1)), "A");
        return {voltage,current};
    }
    // Unit of a fitted parameter in the units the curve was imported in ("1" = dimensionless).
    inline std::string JFMParameterUnit(std::string_view name, const JFMCharacteristicInfo* info = nullptr)
    {
        const auto [voltage,current]=JFMMeasurementUnits(info);
        const auto resistance = voltage == "V" && current == "A" ? std::string("Ω")
            : voltage == "V" && (current == "A/cm2" || current == "A/cm^2") ? std::string("Ω·cm²")
            : voltage == "V" && (current == "A/m2" || current == "A/m^2") ? std::string("Ω·m²")
            : "(" + voltage + ")/(" + current + ")";
        return name == "I0" || name == "I_ph" ? current
            : name == "Rs" || name == "Rsh" ? resistance
            : name == "Rsh2" ? "(" + voltage + ")^alpha/(" + current + ")" : std::string("1");
    }

	inline std::array<std::uint64_t,3> JFMDataFingerprint(const JFMCharacteristicData& data)
	{
		std::array<std::uint64_t,3> hashes{};
		const std::vector<double>* columns[]={&data.voltage,&data.current,&data.currentDensity};
		for(std::size_t c=0;c<3;++c) {
			auto& hash=hashes[c];hash=14695981039346656037ull;
			for(double value:*columns[c]) {hash^=std::bit_cast<std::uint64_t>(value==0?0.:value);hash*=1099511628211ull;}
			hash^=columns[c]->size();
		}
		return hashes;
	}

	struct JFMCharacteristic
	{
		JFMCharacteristicInfo info;
		JFMCharacteristicData data;
	};

	struct JFMCharacteristicRecord
	{
		JFMCharacteristicInfo info;
		Ref<const JFMCharacteristicData> data;
	};

	struct JFMGroup
	{
		std::string id;
		std::string name;
		std::string parentId;
		std::unordered_map<std::string, std::string> metadata;
	};

	struct JFMSeries
	{
		std::string id;
		std::string name;
		std::string groupId;
		std::vector<CharacteristicId> characteristicIds;
		std::unordered_map<std::string, std::string> metadata;
	};

	struct JFMFitRun
	{
		std::string id;
		std::string name;
		std::string status = "not_started";
	};

	struct JFMMonteCarloRun
	{
		std::string id;
		std::string name;
		std::string status = "not_started";
	};

	struct JFMDerivedAnalysis
	{
		std::string id;
		std::string name;
		std::string status = "not_started";
	};

	struct JFMScriptInfo
	{
		std::string id;
		std::string name;
		Path path;
		bool enabled = true;
		std::size_t reloadCount = 0;
	};

	enum class JFMGroupingMode
	{
		Exact,
		NumericStep
	};

	struct JFMGroupingDefinition
	{
		std::string id;
		std::string name;
		std::vector<std::string> sourceSeriesIds;
		std::string metadataKey = "temperature_K";
		JFMGroupingMode mode = JFMGroupingMode::NumericStep;
		double numericStep = 1.0;
		bool includeMissing = true;
	};

	struct JFMGroupingBucket
	{
		std::string key;
		std::string label;
		std::vector<CharacteristicId> characteristicIds;
	};

    enum class JFMCampaignType { MeasurementBootstrap, NoiseSensitivity, KnownTruthClosure };
    enum class JFMRunStatus { Queued, Prefitting, Fitting, Sampling, Saving, Completed, Failed, Cancelled, Interrupted };
    enum class JFMCampaignBackend { CpuFp64, GpuFp64 };
    enum class JFMCampaignOutput { ParameterSamples, SummaryOnly };
    inline constexpr const char* JFMCampaignPointPolicy="LM425-production-v1";
    inline constexpr const char* JFMCampaignRngContract="counter-v2/noise-radius/noise-angle/start/31bit";

    struct JFMModelPlan {
        std::string modelId = "SD-RsRsh";
        std::string revision;
    };
    struct JFMCampaignDefinition {
        std::string id, name;
        std::uint64_t revision = 1;
        JFMCampaignType type = JFMCampaignType::MeasurementBootstrap;
        std::vector<CharacteristicId> curves;
        std::vector<JFMModelPlan> models;
        std::vector<double> noisePercent;
        std::vector<int> sampleCounts;
        std::vector<std::uint32_t> seeds;
        JFMFitMonteCarloSettings settings;
        JFMCampaignBackend backend = JFMCampaignBackend::CpuFp64;
        JFMCampaignOutput output = JFMCampaignOutput::ParameterSamples;
        int chunkSize = 256;
        std::uint64_t diskBudgetBytes = 1024ULL*1024*1024;
        std::uint64_t cacheGeneration = 0;
        // C3: outer measurements require truth fixtures and a declared confirmation family.
        std::string truthFixtureRevision, confirmationFamily;
        std::uint64_t outerMeasurements = 0;
    };
    struct JFMRunInput {
        JFMCharacteristicRecord characteristic;
        Path artifact;
        JFMFitMonteCarloSettings settings;
        std::string modelRevision, buildIdentity;
        std::string solverPolicy = JFMCampaignPointPolicy;
        std::string rngContract = JFMCampaignRngContract;
        JFMCampaignOutput output = JFMCampaignOutput::ParameterSamples;
    };
    struct JFMCampaignCell {
        std::string id;
        Ref<const JFMRunInput> input;
    };
    struct JFMCampaign {
        JFMCampaignDefinition definition;
        std::vector<JFMCampaignCell> cells;
    };
    // Immutable global-ID ranges; the legacy single chunk remains readable.
    struct JFMChunkRecord {
        std::string workId;
        std::uint64_t firstSampleId = 0, count = 0;
        Path artifact;
        bool committed = false;
        std::string backend;
        std::string contentHash;
    };
    struct JFMRunRecord {
        std::string id, attemptId, campaignId, cellId, workId;
        std::string createdUtc, finishedUtc;
        Ref<const JFMRunInput> input;
        JFMRunStatus status = JFMRunStatus::Queued;
        std::uint64_t jobId = 0, executionGeneration = 0;
        int attempted = 0, durable = 0;
        bool cancelRequested = false;
        std::string error, reusedPointRunId;
        Ref<const JFMPrefitState> prefit;
        Ref<const JFMFitState> pointFit;
        JFMMonteCarloState summary;
        Ref<const JFMMonteCarloResult> result;
        JFMChunkRecord chunk; // Legacy artifact / first chunk for view location.
        std::vector<JFMChunkRecord> chunks;
        Path checkpointDirectory, liveCheckpointDirectory;
        int chunkSize = 256, running = 0;
        std::uint64_t diskBudgetBytes = 1024ULL*1024*1024, cacheGeneration = 0;
        std::string reusedPopulationRunId;
    };

    struct JFMRecordedImport {
        std::vector<Path> paths;
        JFMImportOptions options;
        std::string targetSeriesId,seriesName,targetGroupId;
        std::vector<std::string> groupPath;
        std::vector<CharacteristicId> reimportIds;
        bool replaceLocal=false,acceptGrid=false,asNew=false;
    };
	struct JFMProject
	{
		int schemaVersion = JFMProjectSchemaVersion;
		std::string id;
		std::string name = "Untitled JFM Project";
		std::unordered_map<std::string, std::string> metadata;
		std::vector<JFMGroup> groups;
		std::vector<JFMSeries> series;
		std::vector<JFMCharacteristicInfo> characteristics;
		std::vector<JFMFitRun> fitRuns;
		std::vector<JFMMonteCarloRun> monteCarloRuns;
		std::vector<JFMDerivedAnalysis> derivedAnalyses;
		std::vector<JFMScriptInfo> scripts;
		std::vector<JFMGroupingDefinition> groupings;
        std::vector<JFMRecordedImport> importHistory;
        std::vector<Ref<const JFMCampaign>> campaigns;
        std::vector<Ref<const JFMRunRecord>> analysisRuns;
        std::vector<JFMRuntimeModel> runtimeModels;
        std::vector<JFMRuntimeRun> runtimeRuns;
        std::optional<JFMModelDraft> runtimeDraft;
	};

	struct JFMProjectBundleSnapshot
	{
		JFMProject project;
		std::vector<JFMCharacteristicRecord> characteristics;
		std::vector<JFMMonteCarloBundleRecord> monteCarloResults;
		std::optional<JFMArrheniusLayoutDocument> arrheniusLayout;
		std::uint64_t revision = 0;
	};
} // namespace SST::Prototypes::JFM
