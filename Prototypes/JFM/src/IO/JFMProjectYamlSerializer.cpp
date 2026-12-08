#include <sst/plotlab/edges/ImportRecipeJson.hpp>
#include "Core/dspch.hpp"
#include "IO/JFMDeterminabilityYaml.hpp"

#include "IO/JFMProjectYamlSerializer.hpp"
#include "IO/JFMRuntimeProject.hpp"
#include "IO/JFMImportOptionsJson.hpp"
#include "Analysis/JFMCampaign.hpp"
#include <sst/plotlab/host/PlotColours.hpp>

#include <yaml-cpp/yaml.h>
#include <cmath>

namespace SST::Prototypes::JFM
{

	StructuredError makeYamlError(std::string message, std::string details)
	{
		return StructuredError{
			ErrorCategory::IO,
			Severity::Error,
			std::move(message),
			std::move(details),
			"Check that the selected file is a JFM YAML project.",
			"JFMProjectYamlSerializer",
			"jfm.yaml"};
	}

	template <typename TValue>
	TValue readOr(const YAML::Node &node, const char *key, TValue fallback)
	{
		if (!node || !node.IsMap())
			return fallback;
		const YAML::Node child = node[key];
		if (!child)
			return fallback;
		return child.as<TValue>();
	}

	YAML::Node stringMapNode(const std::unordered_map<std::string, std::string> &values)
	{
		YAML::Node node(YAML::NodeType::Map);
		for (const auto &[key, value] : values)
			node[key] = value;
		return node;
	}

	std::unordered_map<std::string, std::string> readStringMap(const YAML::Node &node)
	{
		std::unordered_map<std::string, std::string> values;
		if (!node || !node.IsMap())
			return values;

		for (const auto &entry : node)
			values[entry.first.as<std::string>()] = entry.second.as<std::string>();
		return values;
	}

	void emitOptionalDouble(YAML::Node &out, const char *key, const std::optional<double> &value)
	{
		if (value) out[key] = *value;
		else out[key] = YAML::Node(YAML::NodeType::Null);
	}

	std::optional<double> readOptionalDouble(const YAML::Node &node, const char *key)
	{
		if (!node || !node.IsMap())
			return std::nullopt;
		const YAML::Node child = node[key];
		if (!child || child.IsNull())
			return std::nullopt;
		return child.as<double>();
	}

	CharacteristicId legacyIdFromText(const std::string &text)
	{
		try
		{
			const auto value = static_cast<CharacteristicId>(std::stoull(text));
			return value == InvalidCharacteristicId ? 1 : value;
		}
		catch (const std::exception &)
		{
			CharacteristicId hash = 1469598103934665603ull;
			for (const unsigned char character : text)
			{
				hash ^= character;
				hash *= 1099511628211ull;
			}
			return hash == InvalidCharacteristicId ? 1 : hash;
		}
	}

	CharacteristicId readCharacteristicId(const YAML::Node &node, const char *key, CharacteristicId fallback = InvalidCharacteristicId)
	{
		if (!node || !node.IsMap())
			return fallback;
		const YAML::Node child = node[key];
		if (!child || child.IsNull())
			return fallback;
		return legacyIdFromText(child.as<std::string>());
	}

	YAML::Node importOptionsNode(const JFMImportOptions &options)
	{
		YAML::Node node(YAML::NodeType::Map);
		node["parser"] = options.parser;
		node["name_pattern"] = options.namePattern;
		node["short_name_pattern"] = options.shortNamePattern;
		node["variable_delimiter"] = options.variableDelimiter;
		node["delimiter"] = options.delimiter;
		node["decimal_separator"] = options.decimalSeparator;
		node["temperature_extraction"] = options.temperatureExtraction;
        node["series_layout"] = options.seriesLayout; node["split_forward_reverse"] = options.splitForwardReverse;
        for (const auto& [key,t] : options.seriesTemperaturesK) node["series_temperatures_K"][key] = t;
		node["custom_script_path"] = options.customScriptPath;
        if(options.measurementProfile) node["measurement_profile_json"] = sst::plotlab::edges::importRecipeJson(*options.measurementProfile).dump();
		YAML::Node variablesNode(YAML::NodeType::Sequence);
		for (const JFMNameVariableRule &rule : options.customVariables)
		{
			YAML::Node variableNode(YAML::NodeType::Map);
			variableNode["name"] = rule.name;
			variableNode["source"] = rule.source;
			variableNode["token_index"] = rule.tokenIndex;
			variableNode["substring_start"] = rule.substringStart;
			variableNode["substring_length"] = rule.substringLength;
			variablesNode.push_back(variableNode);
		}
		node["variables"] = variablesNode;
		return node;
	}

	JFMImportOptions readImportOptions(const YAML::Node &node, const std::string &fallbackParser)
	{
		JFMImportOptions options;
        // Projects saved before series layouts used one record per source file.
        options.seriesLayout = "single";
		if (!node || !node.IsMap())
		{
			options.parser = fallbackParser.empty() ? "auto" : fallbackParser;
			return options;
		}
		options.parser = readOr<std::string>(node, "parser", fallbackParser.empty() ? "auto" : fallbackParser);
		options.namePattern = readOr<std::string>(node, "name_pattern", "{stem}");
		options.shortNamePattern = readOr<std::string>(node, "short_name_pattern", {});
		options.variableDelimiter = readOr<std::string>(node, "variable_delimiter", "_");
		options.delimiter = readOr<std::string>(node, "delimiter", {});
		options.decimalSeparator = readOr<std::string>(node, "decimal_separator", "auto");
		options.temperatureExtraction = readOr<std::string>(node, "temperature_extraction", "auto");
        options.seriesLayout = readOr<std::string>(node, "series_layout", options.seriesLayout);
        options.splitForwardReverse = readOr<bool>(node, "split_forward_reverse", true);
        if (const auto temperatures = node["series_temperatures_K"]; temperatures && temperatures.IsMap())
            for (const auto& entry : temperatures) options.seriesTemperaturesK[entry.first.as<std::string>()] = entry.second.as<double>();
		options.customScriptPath = readOr<std::string>(node, "custom_script_path", {});
        if(node["measurement_profile_json"]) options.measurementProfile=sst::plotlab::edges::importRecipeFromJson(nlohmann::json::parse(node["measurement_profile_json"].as<std::string>()));
		for (const YAML::Node &ruleNode : node["variables"])
		{
			options.customVariables.push_back(JFMNameVariableRule{
				readOr<std::string>(ruleNode, "name", {}),
				readOr<std::string>(ruleNode, "source", "stem"),
				readOr<int>(ruleNode, "token_index", -1),
				readOr<int>(ruleNode, "substring_start", 0),
				readOr<int>(ruleNode, "substring_length", -1)});
		}
		return options;
	}

	YAML::Node prefitStateNode(const JFMPrefitState &prefit)
	{
		YAML::Node node(YAML::NodeType::Map);
		node["model"] = prefit.modelId;
		node["status"] = prefit.status;
        node["auto_model_selection"] = prefit.autoModelSelection;
        node["recompute_for_mc"] = prefit.recomputeForMonteCarlo;
		emitOptionalDouble(node, "manual_lower_voltage", prefit.manualLowerVoltage);
		emitOptionalDouble(node, "manual_upper_voltage", prefit.manualUpperVoltage);
		YAML::Node rangeNode(YAML::NodeType::Map);
		rangeNode["lower_index"] = prefit.fitRange.lowerIndex;
		rangeNode["upper_index"] = prefit.fitRange.upperIndex;
		rangeNode["lower_voltage"] = prefit.fitRange.lowerVoltage;
		rangeNode["upper_voltage"] = prefit.fitRange.upperVoltage;
		rangeNode["reason"] = prefit.fitRange.reason;
		node["fit_range"] = rangeNode;
		YAML::Node parametersNode(YAML::NodeType::Map);
		for (const auto &[name, estimate] : prefit.parameters)
		{
			YAML::Node estimateNode(YAML::NodeType::Map);
			estimateNode["value"] = estimate.value;
			emitOptionalDouble(estimateNode, "standard_error", estimate.standardError);
			estimateNode["source"] = estimate.source;
			estimateNode["warnings"] = estimate.warnings;
			parametersNode[name] = estimateNode;
		}
		node["parameters"] = parametersNode;
		node["warnings"] = prefit.warnings;
		return node;
	}

	std::optional<JFMPrefitState> readPrefitState(const YAML::Node &node)
	{
		if (!node || !node.IsMap())
			return std::nullopt;
		JFMPrefitState prefit;
		prefit.modelId = readOr<std::string>(node, "model", "SD-RsRsh");
		prefit.status = readOr<std::string>(node, "status", "not_started");
        prefit.autoModelSelection=readOr<bool>(node,"auto_model_selection",false);
        prefit.recomputeForMonteCarlo=readOr<bool>(node,"recompute_for_mc",false);
		prefit.manualLowerVoltage = readOptionalDouble(node, "manual_lower_voltage");
		prefit.manualUpperVoltage = readOptionalDouble(node, "manual_upper_voltage");
		const YAML::Node range = node["fit_range"];
		prefit.fitRange.lowerIndex = readOr<std::size_t>(range, "lower_index", 0);
		prefit.fitRange.upperIndex = readOr<std::size_t>(range, "upper_index", 0);
		prefit.fitRange.lowerVoltage = readOr<double>(range, "lower_voltage", 0.0);
		prefit.fitRange.upperVoltage = readOr<double>(range, "upper_voltage", 0.0);
		prefit.fitRange.reason = readOr<std::string>(range, "reason", "automatic");
		const YAML::Node parameters = node["parameters"];
		if (parameters && parameters.IsMap())
		{
			for (const auto &entry : parameters)
			{
				const YAML::Node estimateNode = entry.second;
				JFMParameterEstimate estimate;
				estimate.value = readOr<double>(estimateNode, "value", 0.0);
				estimate.standardError = readOptionalDouble(estimateNode, "standard_error");
				estimate.source = readOr<std::string>(estimateNode, "source", {});
				if (estimateNode["warnings"])
					estimate.warnings = estimateNode["warnings"].as<std::vector<std::string>>();
				prefit.parameters[entry.first.as<std::string>()] = std::move(estimate);
			}
		}
		if (node["warnings"])
			prefit.warnings = node["warnings"].as<std::vector<std::string>>();
		return prefit;
	}

	YAML::Node fitStateNode(const JFMFitState &fit)
	{
		YAML::Node node(YAML::NodeType::Map);
		node["model"] = fit.modelId;
		node["status"] = fit.status;
		YAML::Node rangeNode(YAML::NodeType::Map);
		rangeNode["lower_index"] = fit.fitRange.lowerIndex;
		rangeNode["upper_index"] = fit.fitRange.upperIndex;
		rangeNode["lower_voltage"] = fit.fitRange.lowerVoltage;
		rangeNode["upper_voltage"] = fit.fitRange.upperVoltage;
		rangeNode["reason"] = fit.fitRange.reason;
		node["fit_range"] = rangeNode;
		YAML::Node parametersNode(YAML::NodeType::Map);
		for (const auto &[name, estimate] : fit.parameters)
		{
			YAML::Node estimateNode(YAML::NodeType::Map);
			estimateNode["value"] = estimate.value;
			emitOptionalDouble(estimateNode, "standard_error", estimate.standardError);
			estimateNode["source"] = estimate.source;
			estimateNode["warnings"] = estimate.warnings;
			parametersNode[name] = estimateNode;
		}
		node["parameters"] = parametersNode;
		node["chi_squared"] = fit.chiSquared;
		node["reduced_chi_squared"] = fit.reducedChiSquared;
		node["iterations"] = fit.iterations;
		node["converged"] = fit.converged;
		node["fit_method"] = fit.fitMethod;
		node["stop_reason"] = fit.stopReason;
		node["accepted"] = fit.accepted;
		node["flat_directions"] = fit.flatDirections;
		node["lm_status"] = fit.lmStatus;
        node["minimum_status"] = static_cast<int>(fit.minimumStatus);
        node["determinability"]=JFMDeterminabilityNode(fit.determinability);
        node["restart_count"] = fit.restartCount; node["recovery_strategy"]=fit.recoveryStrategy;
		node["backend"] = fit.backend;
		node["objective_mode"] = fit.objective.mode;
		node["objective_current_unit"] = fit.objective.currentUnit;
		node["objective_shift"] = fit.objective.shift;
		node["objective_sigma_absolute"] = fit.objective.sigmaAbsolute;
		node["objective_sigma_relative"] = fit.objective.sigmaRelative;
		node["objective_switch_k"] = fit.objective.switchK;
		node["objective_linear_points"] = fit.objective.linearPoints;
		node["objective_log_points"] = fit.objective.logPoints;
		node["warnings"] = fit.warnings;
		return node;
	}

	std::optional<JFMFitState> readFitState(const YAML::Node &node)
	{
		if (!node || !node.IsMap())
			return std::nullopt;
		JFMFitState fit;
		fit.modelId = readOr<std::string>(node, "model", "SD-RsRsh");
		fit.status = readOr<std::string>(node, "status", "not_started");
		const YAML::Node range = node["fit_range"];
		fit.fitRange.lowerIndex = readOr<std::size_t>(range, "lower_index", 0);
		fit.fitRange.upperIndex = readOr<std::size_t>(range, "upper_index", 0);
		fit.fitRange.lowerVoltage = readOr<double>(range, "lower_voltage", 0.0);
		fit.fitRange.upperVoltage = readOr<double>(range, "upper_voltage", 0.0);
		fit.fitRange.reason = readOr<std::string>(range, "reason", "automatic");
		const YAML::Node parameters = node["parameters"];
		if (parameters && parameters.IsMap())
		{
			for (const auto &entry : parameters)
			{
				const YAML::Node estimateNode = entry.second;
				JFMParameterEstimate estimate;
				estimate.value = readOr<double>(estimateNode, "value", 0.0);
				estimate.standardError = readOptionalDouble(estimateNode, "standard_error");
				estimate.source = readOr<std::string>(estimateNode, "source", {});
				if (estimateNode["warnings"])
					estimate.warnings = estimateNode["warnings"].as<std::vector<std::string>>();
				fit.parameters[entry.first.as<std::string>()] = std::move(estimate);
			}
		}
		fit.chiSquared = readOr<double>(node, "chi_squared", 0.0);
		fit.reducedChiSquared = readOr<double>(node, "reduced_chi_squared", 0.0);
		fit.iterations = readOr<int>(node, "iterations", 0);
		fit.converged = readOr<bool>(node, "converged", false);
		fit.fitMethod = readOr<std::string>(node, "fit_method", "NM");
		fit.stopReason = readOr<std::string>(node, "stop_reason", "unknown");
		fit.accepted = readOr<bool>(node, "accepted", fit.converged);
		fit.flatDirections = readOr<bool>(node, "flat_directions", false);
		fit.lmStatus = readOr<int>(node, "lm_status", -1);
        const int minimum=readOr<int>(node,"minimum_status",0);
        if(minimum<0 || minimum>2)throw std::runtime_error("Invalid minimum status.");
        fit.minimumStatus=static_cast<JFMMinimumStatus>(minimum);
        fit.determinability=ReadJFMDeterminability(node["determinability"]);
        fit.restartCount = readOr<int>(node, "restart_count", 0);
        fit.recoveryStrategy = readOr<std::string>(node,"recovery_strategy","single_start");
		fit.backend = readOr<std::string>(node, "backend", "cpu");
        fit.objective.mode = readOr<std::string>(node, "objective_mode", "log_legacy");
        fit.objective.currentUnit = readOr<std::string>(node, "objective_current_unit", "A");
        fit.objective.shift = readOr<double>(node, "objective_shift", 0.0);
        fit.objective.sigmaAbsolute = readOr<double>(node, "objective_sigma_absolute", 0.0);
        fit.objective.sigmaRelative = readOr<double>(node, "objective_sigma_relative", 0.0);
        fit.objective.switchK = readOr<double>(node, "objective_switch_k", 3.0);
        fit.objective.linearPoints = readOr<int>(node, "objective_linear_points", 0);
        fit.objective.logPoints = readOr<int>(node, "objective_log_points", 0);
		if (node["warnings"])
			fit.warnings = node["warnings"].as<std::vector<std::string>>();
		return fit;
	}

	YAML::Node monteCarloStateNode(const JFMMonteCarloState &state)
	{
		YAML::Node node(YAML::NodeType::Map);
		node["model"] = state.modelId;
		node["status"] = state.status;
		node["sample_count"] = state.sampleCount;
		node["accepted_count"] = state.acceptedCount;
		node["converged_count"] = state.convergedCount;
		node["noise_percent"] = state.noisePercent;
		node["start_perturbation_percent"] = state.startPerturbationPercent;
		node["seed"] = state.seed;
		node["backend"] = state.backend;
		node["objective_mode"] = state.objective.mode;
		node["objective_current_unit"] = state.objective.currentUnit;
		node["objective_shift"] = state.objective.shift;
		node["objective_sigma_absolute"] = state.objective.sigmaAbsolute;
		node["objective_sigma_relative"] = state.objective.sigmaRelative;
		node["objective_switch_k"] = state.objective.switchK;
		node["objective_linear_points"] = state.objective.linearPoints;
		node["objective_log_points"] = state.objective.logPoints;
		node["output_path"] = state.outputPath.Utf8();
        node["sample_save_status"] = state.sampleSaveStatus;
        node["sample_save_error"] = state.sampleSaveError;
        node["sample_storage_id"] = state.sampleStorageId;
		node["total_milliseconds"] = state.totalMilliseconds;
		node["warnings"] = state.warnings;
		return node;
	}

	std::optional<JFMMonteCarloState> readMonteCarloState(const YAML::Node &node)
	{
		if (!node || !node.IsMap())
			return std::nullopt;
		JFMMonteCarloState state;
		state.modelId = readOr<std::string>(node, "model", "SD-RsRsh");
		state.status = readOr<std::string>(node, "status", "not_started");
		state.sampleCount = readOr<int>(node, "sample_count", 0);
		state.acceptedCount = readOr<int>(node, "accepted_count", 0);
        state.convergedCount = readOr<int>(node, "converged_count", 0);
		state.noisePercent = readOr<double>(node, "noise_percent", 0.0);
		state.startPerturbationPercent = readOr<double>(node, "start_perturbation_percent", 0.0);
		state.seed = readOr<std::uint32_t>(node, "seed", 42);
		state.backend = readOr<std::string>(node, "backend", {});
        state.objective.mode = readOr<std::string>(node, "objective_mode", "log_legacy");
        state.objective.currentUnit = readOr<std::string>(node, "objective_current_unit", "A");
        state.objective.shift = readOr<double>(node, "objective_shift", 0.0);
        state.objective.sigmaAbsolute = readOr<double>(node, "objective_sigma_absolute", 0.0);
        state.objective.sigmaRelative = readOr<double>(node, "objective_sigma_relative", 0.0);
        state.objective.switchK = readOr<double>(node, "objective_switch_k", 3.0);
        state.objective.linearPoints = readOr<int>(node, "objective_linear_points", 0);
        state.objective.logPoints = readOr<int>(node, "objective_log_points", 0);
		state.outputPath = Path::FromResolved(std::filesystem::u8path(readOr<std::string>(node, "output_path", {})));
        state.sampleSaveStatus = readOr<std::string>(node,"sample_save_status","not_requested");
        state.sampleSaveError = readOr<std::string>(node,"sample_save_error",{});
        state.sampleStorageId = readOr<std::string>(node,"sample_storage_id",{});
		state.totalMilliseconds = readOr<double>(node, "total_milliseconds", 0.0);
		if (node["warnings"])
			state.warnings = node["warnings"].as<std::vector<std::string>>();
		return state;
	}

	const char *groupingModeName(JFMGroupingMode mode)
	{
		return mode == JFMGroupingMode::Exact ? "exact" : "numeric_step";
	}

	JFMGroupingMode readGroupingMode(const YAML::Node &node)
	{
		return readOr<std::string>(node, "mode", "numeric_step") == "exact"
			? JFMGroupingMode::Exact
			: JFMGroupingMode::NumericStep;
	}

    YAML::Node refreshSettingsNode(const JFMFitMonteCarloSettings& settings) {
        YAML::Node node(YAML::NodeType::Map);
        node["autoCalibrateGpuSimplexIterations"]=settings.autoCalibrateGpuSimplexIterations;
        node["fitMaxIterations"]=settings.fitMaxIterations;
        node["fitMethod"]=settings.fitMethod; node["recoveryStrategy"]=settings.recoveryStrategy;
        node["fitReducedChiSquaredTolerance"]=settings.fitReducedChiSquaredTolerance;
        node["monteCarloMaxIterations"]=settings.monteCarloMaxIterations;
        node["monteCarloNoisePercent"]=settings.monteCarloNoisePercent;
        node["monteCarloSamples"]=settings.monteCarloSamples;
        node["monteCarloSeed"]=settings.monteCarloSeed;
        node["monteCarloStartPerturbationPercent"]=settings.monteCarloStartPerturbationPercent;
        node["objectiveMode"]=settings.objectiveMode;
        node["objectiveSwitchK"]=settings.objectiveSwitchK;
        node["preferGpu"]=settings.preferGpu;
        node["savedSampleLimit"]=settings.savedSampleLimit;
        node["saveSamples"]=settings.saveSamples;
        node["sigmaAbsolute"]=settings.sigmaAbsolute;
        node["simplexCalibrationExtraIterations"]=settings.simplexCalibrationExtraIterations;
        node["simplexCalibrationRuns"]=settings.simplexCalibrationRuns;
        node["useCpuWithGpu"]=settings.useCpuWithGpu;
        for (const auto& [name,bound]:settings.parameters) { node["parameters"][name]["minimum"]=bound.minimum; node["parameters"][name]["maximum"]=bound.maximum; node["parameters"][name]["free"]=bound.monteCarloFree; }
        return node;
    }
    std::optional<JFMFitMonteCarloSettings> readRefreshSettings(const YAML::Node& node) {
        if (!node || !node.IsMap()) return std::nullopt;
        JFMFitMonteCarloSettings settings;
        settings.autoCalibrateGpuSimplexIterations=readOr<bool>(node,"autoCalibrateGpuSimplexIterations",settings.autoCalibrateGpuSimplexIterations);
        settings.fitMaxIterations=readOr<int>(node,"fitMaxIterations",settings.fitMaxIterations);
        settings.fitMethod=readOr<std::string>(node,"fitMethod",settings.fitMethod);
        settings.recoveryStrategy=readOr<std::string>(node,"recoveryStrategy",settings.recoveryStrategy);
        settings.fitReducedChiSquaredTolerance=readOr<double>(node,"fitReducedChiSquaredTolerance",settings.fitReducedChiSquaredTolerance);
        settings.monteCarloMaxIterations=readOr<int>(node,"monteCarloMaxIterations",settings.monteCarloMaxIterations);
        settings.monteCarloNoisePercent=readOr<double>(node,"monteCarloNoisePercent",settings.monteCarloNoisePercent);
        settings.monteCarloSamples=readOr<int>(node,"monteCarloSamples",settings.monteCarloSamples);
        settings.monteCarloSeed=readOr<std::uint32_t>(node,"monteCarloSeed",settings.monteCarloSeed);
        settings.monteCarloStartPerturbationPercent=readOr<double>(node,"monteCarloStartPerturbationPercent",settings.monteCarloStartPerturbationPercent);
        settings.objectiveMode=readOr<std::string>(node,"objectiveMode",settings.objectiveMode);
        settings.objectiveSwitchK=readOr<double>(node,"objectiveSwitchK",settings.objectiveSwitchK);
        settings.preferGpu=readOr<bool>(node,"preferGpu",settings.preferGpu);
        settings.savedSampleLimit=readOr<int>(node,"savedSampleLimit",settings.savedSampleLimit);
        settings.saveSamples=readOr<bool>(node,"saveSamples",settings.saveSamples);
        settings.sigmaAbsolute=readOr<double>(node,"sigmaAbsolute",settings.sigmaAbsolute);
        settings.simplexCalibrationExtraIterations=readOr<int>(node,"simplexCalibrationExtraIterations",settings.simplexCalibrationExtraIterations);
        settings.simplexCalibrationRuns=readOr<int>(node,"simplexCalibrationRuns",settings.simplexCalibrationRuns);
        settings.useCpuWithGpu=readOr<bool>(node,"useCpuWithGpu",settings.useCpuWithGpu);
        if (node["parameters"]) for (const auto& pair:node["parameters"]) { const auto b=pair.second; settings.parameters[pair.first.as<std::string>()]={b["minimum"].as<double>(),b["maximum"].as<double>(),b["free"].as<bool>()}; }
        return settings;
    }
	YAML::Node characteristicInfoNode(const JFMCharacteristicInfo &characteristic)
	{
		YAML::Node node(YAML::NodeType::Map);
		node["id"] = characteristic.id;
		node["name"] = characteristic.name;
		node["measurement"] = characteristic.measurement;
		node["source_path"] = characteristic.sourcePath.Utf8();
		node["source_record_key"] = characteristic.sourceRecordKey;
		node["parser"] = characteristic.parser;
		node["import"] = importOptionsNode(characteristic.importOptions);
		emitOptionalDouble(node, "temperature_K", characteristic.temperatureK);
		node["temperature_source"] = characteristic.temperatureSource;
		node["metadata"] = stringMapNode(characteristic.metadata);
		if (characteristic.plotColor) node["metadata"]["plot_color"] = WritePlotColour(*characteristic.plotColor);
		YAML::Node columnsNode(YAML::NodeType::Sequence);
		for (const JFMColumn &column : characteristic.columns)
		{
			YAML::Node columnNode(YAML::NodeType::Map);
			columnNode["name"] = column.name;
			columnNode["unit"] = column.unit;
			columnNode["role"] = column.role;
			columnsNode.push_back(columnNode);
		}
		node["columns"] = columnsNode;
		YAML::Node sweepNode(YAML::NodeType::Map);
		sweepNode["direction"] = characteristic.sweep.direction;
		emitOptionalDouble(sweepNode, "v_start", characteristic.sweep.vStart);
		emitOptionalDouble(sweepNode, "v_stop", characteristic.sweep.vStop);
		sweepNode["n_points"] = characteristic.sweep.pointCount;
		node["sweep"] = sweepNode;
		YAML::Node qcNode(YAML::NodeType::Map);
		qcNode["non_monotonic_sweep"] = characteristic.qc.nonMonotonicSweep;
		qcNode["missing_temperature"] = characteristic.qc.hasMissingTemperature;
		qcNode["warnings"] = characteristic.qc.warnings;
		node["qc"] = qcNode;
        if(!characteristic.importMetadata.empty()) node["import_metadata_json"]=sst::plotlab::edges::metadataJson(characteristic.importMetadata).dump();
		if (characteristic.prefit)
		{
			node["prefit"] = prefitStateNode(*characteristic.prefit);
		}
		if (characteristic.fit)
		{
			node["fit"] = fitStateNode(*characteristic.fit);
		}
		if (characteristic.monteCarlo)
		{
			node["monte_carlo"] = monteCarloStateNode(*characteristic.monteCarlo);
		}
		if (characteristic.lastFitSettings) node["refresh_fit_settings"]=refreshSettingsNode(*characteristic.lastFitSettings);
        if (characteristic.lastFitSettings) node["refresh_tuned_start"]=characteristic.lastFitUsedTunedStart;
        if (characteristic.lastMonteCarloSettings) node["refresh_mc_settings"]=refreshSettingsNode(*characteristic.lastMonteCarloSettings);
        if (characteristic.sourceFingerprint) node["source_fingerprint"]=std::vector<std::uint64_t>(characteristic.sourceFingerprint->begin(),characteristic.sourceFingerprint->end());
        node["refresh_warning"]=characteristic.refreshWarning;
        if(characteristic.importBaseline)node["import_baseline"]=std::vector<std::uint64_t>(characteristic.importBaseline->begin(),characteristic.importBaseline->end());
        node["raw_data"] = "external_only";
		node["raw_point_count"] = characteristic.sweep.pointCount;
		return node;
	}

	JFMCharacteristicInfo readCharacteristicInfo(const YAML::Node &characteristicNode)
	{
		JFMCharacteristicInfo characteristic;
		characteristic.id = readCharacteristicId(characteristicNode, "id");
		characteristic.name = readOr<std::string>(characteristicNode, "name", "Characteristic");
		characteristic.measurement = readOr<std::string>(characteristicNode, "measurement", "IV");
		characteristic.sourcePath = Path::FromResolved(std::filesystem::u8path(readOr<std::string>(characteristicNode, "source_path", {})));
		characteristic.sourceRecordKey = readOr<std::string>(characteristicNode, "source_record_key", {});
		characteristic.parser = readOr<std::string>(characteristicNode, "parser", {});
		characteristic.importOptions = readImportOptions(characteristicNode["import"], characteristic.parser);
		characteristic.temperatureK = readOptionalDouble(characteristicNode, "temperature_K");
		characteristic.temperatureSource = readOr<std::string>(characteristicNode, "temperature_source", "missing");
		characteristic.metadata = readStringMap(characteristicNode["metadata"]);
        if(characteristicNode["import_metadata_json"]) characteristic.importMetadata=sst::plotlab::edges::metadataFromJson(nlohmann::json::parse(characteristicNode["import_metadata_json"].as<std::string>()));
		if (const auto it = characteristic.metadata.find("plot_color"); it != characteristic.metadata.end())
		{
			characteristic.plotColor = ReadPlotColour(it->second);
			characteristic.metadata.erase(it);
		}

		for (const YAML::Node &columnNode : characteristicNode["columns"])
		{
			characteristic.columns.push_back(JFMColumn{
				readOr<std::string>(columnNode, "name", {}),
				readOr<std::string>(columnNode, "unit", {}),
				readOr<std::string>(columnNode, "role", {})});
		}

		const YAML::Node sweepNode = characteristicNode["sweep"];
		characteristic.sweep.direction = readOr<std::string>(sweepNode, "direction", {});
		characteristic.sweep.vStart = readOptionalDouble(sweepNode, "v_start");
		characteristic.sweep.vStop = readOptionalDouble(sweepNode, "v_stop");
		characteristic.sweep.pointCount = readOr<std::size_t>(sweepNode, "n_points", 0);

		const YAML::Node qcNode = characteristicNode["qc"];
		characteristic.qc.nonMonotonicSweep = readOr<bool>(qcNode, "non_monotonic_sweep", false);
		characteristic.qc.hasMissingTemperature = readOr<bool>(qcNode, "missing_temperature", false);
		if (qcNode && qcNode.IsMap() && qcNode["warnings"])
			characteristic.qc.warnings = qcNode["warnings"].as<std::vector<std::string>>();
		characteristic.lastFitSettings=readRefreshSettings(characteristicNode["refresh_fit_settings"]);
        characteristic.lastFitUsedTunedStart=readOr<bool>(characteristicNode,"refresh_tuned_start",false);
        characteristic.lastMonteCarloSettings=readRefreshSettings(characteristicNode["refresh_mc_settings"]);
        characteristic.refreshWarning=readOr<std::string>(characteristicNode,"refresh_warning",{});
        if(const auto baseline=characteristicNode["import_baseline"];baseline) {
            if(!baseline.IsSequence() || baseline.size()!=3)throw std::runtime_error("Invalid import baseline.");
            characteristic.importBaseline=std::array<std::uint64_t,3>{baseline[0].as<std::uint64_t>(),baseline[1].as<std::uint64_t>(),baseline[2].as<std::uint64_t>()};
        }
        if (const auto stamp=characteristicNode["source_fingerprint"]; stamp && stamp.IsSequence() && stamp.size()==3) characteristic.sourceFingerprint=std::array<std::uint64_t,3>{stamp[0].as<std::uint64_t>(),stamp[1].as<std::uint64_t>(),stamp[2].as<std::uint64_t>()};
        characteristic.prefit = readPrefitState(characteristicNode["prefit"]);
		characteristic.fit = readFitState(characteristicNode["fit"]);
		characteristic.monteCarlo = readMonteCarloState(characteristicNode["monte_carlo"]);

		return characteristic;
	}


    YAML::Node campaignInputNode(const JFMRunInput& input) {
        YAML::Node n;
        n["characteristic"]=characteristicInfoNode(input.characteristic.info);
        n["settings"]=refreshSettingsNode(input.settings);
        n["artifact"]=input.artifact.Utf8();n["model_revision"]=input.modelRevision;
        n["build_identity"]=input.buildIdentity;n["solver_policy"]=input.solverPolicy;
        n["rng_contract"]=input.rngContract;n["output"]=static_cast<int>(input.output);
        return n;
    }
    Ref<const JFMRunInput> readCampaignInput(const YAML::Node& n) {
        auto input=CreateRef<JFMRunInput>();
        input->characteristic.info=readCharacteristicInfo(n["characteristic"]);
        if(!input->characteristic.info.prefit || !input->characteristic.info.temperatureK
            || !std::isfinite(*input->characteristic.info.temperatureK) || *input->characteristic.info.temperatureK<=0)
            throw std::runtime_error("Frozen campaign model/prefit policy or temperature_K is missing or invalid.");
        const auto settings=readRefreshSettings(n["settings"]);
        if(!settings)throw std::runtime_error("Missing frozen campaign settings.");
        input->settings=*settings;input->artifact=Path(n["artifact"].as<std::string>());
        input->modelRevision=n["model_revision"].as<std::string>();input->buildIdentity=n["build_identity"].as<std::string>();
        input->solverPolicy=n["solver_policy"].as<std::string>();input->rngContract=n["rng_contract"].as<std::string>();
        const int output=n["output"].as<int>();if(output<0 || output>1)throw std::runtime_error("Invalid campaign output policy.");
        input->output=static_cast<JFMCampaignOutput>(output);return input;
    }
    YAML::Node campaignNode(const JFMCampaign& campaign) {
        const auto& d=campaign.definition;YAML::Node n;
        n["id"]=d.id;n["name"]=d.name;n["revision"]=d.revision;n["type"]=static_cast<int>(d.type);
        n["curves"]=d.curves;n["noise_percent"]=d.noisePercent;n["sample_counts"]=d.sampleCounts;n["seeds"]=d.seeds;
        n["settings"]=refreshSettingsNode(d.settings);n["backend"]=static_cast<int>(d.backend);n["output"]=static_cast<int>(d.output);
        n["chunk_size"]=d.chunkSize;n["disk_budget_bytes"]=d.diskBudgetBytes;n["cache_generation"]=d.cacheGeneration;
        n["truth_fixture_revision"]=d.truthFixtureRevision;n["confirmation_family"]=d.confirmationFamily;n["outer_measurements"]=d.outerMeasurements;
        for(const auto& model:d.models) {YAML::Node m;m["id"]=model.modelId;m["revision"]=model.revision;n["models"].push_back(m);}
        for(const auto& cell:campaign.cells) {YAML::Node c;c["id"]=cell.id;c["input"]=campaignInputNode(*cell.input);n["cells"].push_back(c);}
        return n;
    }
    Ref<const JFMCampaign> readCampaign(const YAML::Node& n) {
        auto campaign=CreateRef<JFMCampaign>();auto& d=campaign->definition;
        d.id=n["id"].as<std::string>();d.name=n["name"].as<std::string>();d.revision=n["revision"].as<std::uint64_t>();
        const int type=n["type"].as<int>(),backend=n["backend"].as<int>(),output=n["output"].as<int>();
        if(type<0 || type>2 || backend<0 || backend>1 || output<0 || output>1)throw std::runtime_error("Invalid campaign enums.");
        d.type=static_cast<JFMCampaignType>(type);d.backend=static_cast<JFMCampaignBackend>(backend);d.output=static_cast<JFMCampaignOutput>(output);
        d.curves=n["curves"].as<std::vector<CharacteristicId>>();d.noisePercent=n["noise_percent"].as<std::vector<double>>();
        d.sampleCounts=n["sample_counts"].as<std::vector<int>>();d.seeds=n["seeds"].as<std::vector<std::uint32_t>>();
        const auto settings=readRefreshSettings(n["settings"]);if(!settings)throw std::runtime_error("Missing campaign settings.");d.settings=*settings;
        d.truthFixtureRevision=readOr<std::string>(n,"truth_fixture_revision",{});d.confirmationFamily=readOr<std::string>(n,"confirmation_family",{});
        d.outerMeasurements=readOr<std::uint64_t>(n,"outer_measurements",0);
        d.chunkSize=readOr<int>(n,"chunk_size",256);d.diskBudgetBytes=readOr<std::uint64_t>(n,"disk_budget_bytes",1024ULL*1024*1024);
        d.cacheGeneration=readOr<std::uint64_t>(n,"cache_generation",0);
        if(d.chunkSize<1 || d.chunkSize>1048576 || !d.diskBudgetBytes)throw std::runtime_error("Invalid campaign storage limits.");
        for(const auto& m:n["models"])d.models.push_back({m["id"].as<std::string>(),m["revision"].as<std::string>()});
        for(const auto& c:n["cells"])campaign->cells.push_back({c["id"].as<std::string>(),readCampaignInput(c["input"])});
        return campaign;
    }
    YAML::Node chunkNode(const JFMChunkRecord& c) {
        YAML::Node n;n["work_id"]=c.workId;n["first_sample_id"]=c.firstSampleId;n["count"]=c.count;
        n["artifact"]=c.artifact.Utf8();n["committed"]=c.committed;n["backend"]=c.backend;n["content_hash"]=c.contentHash;return n;
    }
    JFMChunkRecord readChunk(const YAML::Node& n) {
        JFMChunkRecord c;c.workId=readOr<std::string>(n,"work_id",{});
        c.firstSampleId=readOr<std::uint64_t>(n,"first_sample_id",0);c.count=readOr<std::uint64_t>(n,"count",0);
        c.artifact=Path(readOr<std::string>(n,"artifact",{}));c.committed=readOr<bool>(n,"committed",false);
        c.backend=readOr<std::string>(n,"backend",{});c.contentHash=readOr<std::string>(n,"content_hash",{});return c;
    }
    YAML::Node analysisRunNode(const JFMRunRecord& r) {
        YAML::Node n;n["id"]=r.id;n["attempt_id"]=r.attemptId;n["campaign_id"]=r.campaignId;n["cell_id"]=r.cellId;n["work_id"]=r.workId;
        n["created_utc"]=r.createdUtc;n["finished_utc"]=r.finishedUtc;n["status"]=static_cast<int>(r.status);
        n["attempted"]=r.attempted;n["durable"]=r.durable;n["error"]=r.error;n["reused_point_run_id"]=r.reusedPointRunId;
        if(r.prefit)n["prefit"]=prefitStateNode(*r.prefit);
        if(r.pointFit)n["point_fit"]=fitStateNode(*r.pointFit);
        n["summary"]=monteCarloStateNode(r.summary);
        n["chunk"]=chunkNode(r.chunk);
        for(const auto& c:r.chunks)n["chunks"].push_back(chunkNode(c));
        n["live_checkpoint_directory"]=r.liveCheckpointDirectory.Utf8();n["checkpoint_directory"]=r.checkpointDirectory.Utf8();n["chunk_size"]=r.chunkSize;
        n["disk_budget_bytes"]=r.diskBudgetBytes;n["cache_generation"]=r.cacheGeneration;
        n["reused_population_run_id"]=r.reusedPopulationRunId;
        return n;
    }
    Ref<const JFMRunRecord> readAnalysisRun(const YAML::Node& n,const JFMProject& project) {
        auto r=CreateRef<JFMRunRecord>();r->id=n["id"].as<std::string>();r->attemptId=n["attempt_id"].as<std::string>();
        r->campaignId=n["campaign_id"].as<std::string>();r->cellId=n["cell_id"].as<std::string>();r->workId=n["work_id"].as<std::string>();
        r->createdUtc=n["created_utc"].as<std::string>();r->finishedUtc=n["finished_utc"].as<std::string>();
        const int status=n["status"].as<int>();if(status<0 || status>static_cast<int>(JFMRunStatus::Interrupted))throw std::runtime_error("Invalid Run state.");
        r->status=static_cast<JFMRunStatus>(status);
        if(!JFMRunFinished(r->status)) {r->status=JFMRunStatus::Interrupted;r->error="Execution interrupted; resume verifies committed chunks before continuing this Attempt.";}
        else r->error=readOr<std::string>(n,"error",{});
        r->attempted=n["attempted"].as<int>();r->durable=n["durable"].as<int>();r->reusedPointRunId=readOr<std::string>(n,"reused_point_run_id",{});
        if(auto prefit=readPrefitState(n["prefit"]))r->prefit=CreateRef<const JFMPrefitState>(std::move(*prefit));
        if(auto fit=readFitState(n["point_fit"]))r->pointFit=CreateRef<const JFMFitState>(std::move(*fit));
        if(auto summary=readMonteCarloState(n["summary"]))r->summary=std::move(*summary);
        r->chunk=readChunk(n["chunk"]);
        for(const auto& c:n["chunks"])r->chunks.push_back(readChunk(c));
        r->checkpointDirectory=Path(readOr<std::string>(n,"checkpoint_directory",{}));
        r->liveCheckpointDirectory=Path(readOr<std::string>(n,"live_checkpoint_directory",{}));
        r->chunkSize=readOr<int>(n,"chunk_size",256);r->diskBudgetBytes=readOr<std::uint64_t>(n,"disk_budget_bytes",1024ULL*1024*1024);
        r->cacheGeneration=readOr<std::uint64_t>(n,"cache_generation",0);
        r->reusedPopulationRunId=readOr<std::string>(n,"reused_population_run_id",{});
        if(r->chunkSize<1 || r->chunkSize>1048576 || !r->diskBudgetBytes)throw std::runtime_error("Invalid Run storage limits.");
        for(const auto& c:project.campaigns)if(c->definition.id==r->campaignId)
            for(const auto& cell:c->cells)if(cell.id==r->cellId)r->input=cell.input;
        if(!r->input)throw std::runtime_error("Run references an absent campaign cell.");
        return r;
    }

	YAML::Node JFMProjectYamlSerializer::ToNode(const JFMProject &project)
	{
		YAML::Node node(YAML::NodeType::Map);
		node["schema_version"] = JFMProjectSchemaVersion;
		YAML::Node projectNode(YAML::NodeType::Map);
		projectNode["id"] = project.id;
		projectNode["name"] = project.name;
		projectNode["metadata"] = stringMapNode(project.metadata);
		node["project"] = projectNode;
        if(!project.importHistory.empty()) {
            nlohmann::json history=nlohmann::json::array();for(const auto& record:project.importHistory)history.push_back(ImportEdge::Record(record));
            node["import_history_json"]=history.dump();
        }

		YAML::Node characteristicsNode(YAML::NodeType::Sequence);
		for (const JFMCharacteristicInfo &characteristic : project.characteristics)
			characteristicsNode.push_back(characteristicInfoNode(characteristic));
		node["characteristics"] = characteristicsNode;

		YAML::Node groupsNode(YAML::NodeType::Sequence);
		for (const JFMGroup &group : project.groups)
		{
			YAML::Node groupNode(YAML::NodeType::Map);
			groupNode["id"] = group.id;
			groupNode["name"] = group.name;
			groupNode["parent_id"] = group.parentId;
			groupNode["metadata"] = stringMapNode(group.metadata);
			groupsNode.push_back(groupNode);
		}
		node["groups"] = groupsNode;

		YAML::Node seriesNode(YAML::NodeType::Sequence);
		for (const JFMSeries &series : project.series)
		{
			YAML::Node seriesItemNode(YAML::NodeType::Map);
			seriesItemNode["id"] = series.id;
			seriesItemNode["name"] = series.name;
			seriesItemNode["group_id"] = series.groupId;
			seriesItemNode["metadata"] = stringMapNode(series.metadata);
			YAML::Node membersNode(YAML::NodeType::Sequence);
			for (const CharacteristicId &characteristicId : series.characteristicIds)
				membersNode.push_back(characteristicId);
			seriesItemNode["characteristics"] = membersNode;
			seriesNode.push_back(seriesItemNode);
		}
		node["series"] = seriesNode;

		YAML::Node fitRunsNode(YAML::NodeType::Sequence);
		for (const JFMFitRun &run : project.fitRuns)
		{
			YAML::Node fitRunNode(YAML::NodeType::Map);
			fitRunNode["id"] = run.id;
			fitRunNode["name"] = run.name;
			fitRunNode["status"] = run.status;
			fitRunsNode.push_back(fitRunNode);
		}
		node["fit_runs"] = fitRunsNode;

		YAML::Node monteCarloRunsNode(YAML::NodeType::Sequence);
		for (const JFMMonteCarloRun &run : project.monteCarloRuns)
		{
			YAML::Node monteCarloRunNode(YAML::NodeType::Map);
			monteCarloRunNode["id"] = run.id;
			monteCarloRunNode["name"] = run.name;
			monteCarloRunNode["status"] = run.status;
			monteCarloRunsNode.push_back(monteCarloRunNode);
		}
		node["monte_carlo_runs"] = monteCarloRunsNode;

		YAML::Node derivedAnalysesNode(YAML::NodeType::Sequence);
		for (const JFMDerivedAnalysis &analysis : project.derivedAnalyses)
		{
			YAML::Node analysisNode(YAML::NodeType::Map);
			analysisNode["id"] = analysis.id;
			analysisNode["name"] = analysis.name;
			analysisNode["status"] = analysis.status;
			derivedAnalysesNode.push_back(analysisNode);
		}
		node["derived_analyses"] = derivedAnalysesNode;

		YAML::Node scriptsNode(YAML::NodeType::Sequence);
		for (const JFMScriptInfo &script : project.scripts)
		{
			YAML::Node scriptNode(YAML::NodeType::Map);
			scriptNode["id"] = script.id;
			scriptNode["name"] = script.name;
			scriptNode["path"] = script.path.Utf8();
			scriptNode["enabled"] = script.enabled;
			scriptNode["reload_count"] = script.reloadCount;
			scriptsNode.push_back(scriptNode);
		}
		node["scripts"] = scriptsNode;

		YAML::Node groupingsNode(YAML::NodeType::Sequence);
		for (const JFMGroupingDefinition &grouping : project.groupings)
		{
			YAML::Node groupingNode(YAML::NodeType::Map);
			groupingNode["id"] = grouping.id;
			groupingNode["name"] = grouping.name;
			groupingNode["source_series"] = grouping.sourceSeriesIds;
			groupingNode["metadata_key"] = grouping.metadataKey;
			groupingNode["mode"] = groupingModeName(grouping.mode);
			groupingNode["numeric_step"] = grouping.numericStep;
			groupingNode["include_missing"] = grouping.includeMissing;
			groupingsNode.push_back(groupingNode);
		}
        for(const auto& campaign:project.campaigns)node["campaigns"].push_back(campaignNode(*campaign));
        for(const auto& run:project.analysisRuns)node["analysis_runs"].push_back(analysisRunNode(*run));
		node["groupings"] = groupingsNode;
		WriteJFMRuntimeProject(node,project);
		return node;
	}

	Result<std::string> JFMProjectYamlSerializer::Serialize(const JFMProject &project)
	{
		try
		{
			YAML::Emitter out;
			out << ToNode(project);

			if (!out.good())
				return makeYamlError("Project serialization failed.", out.GetLastError());
			return std::string(out.c_str());
		}
		catch (const std::exception &error)
		{
			return makeYamlError("Project serialization failed.", error.what());
		}
	}

	Result<JFMProject> JFMProjectYamlSerializer::Deserialize(const std::string &text)
	{
		try { return FromNode(YAML::Load(text)); }
		catch (const std::exception &error) { return makeYamlError("Project load failed.", error.what()); }
	}

	Result<JFMProject> JFMProjectYamlSerializer::FromNode(const YAML::Node &root)
	{
		try
		{
			if (!root || !root.IsMap())
				return makeYamlError("Project load failed.", "Root YAML node is not a map.");

			const int sourceSchemaVersion = readOr<int>(root, "schema_version", 1);
			if (sourceSchemaVersion < 1 || sourceSchemaVersion > JFMProjectSchemaVersion)
				return makeYamlError("Unsupported JFM project schema.", "Schema version " + std::to_string(sourceSchemaVersion) + " is not supported.");

			JFMProject project;
			project.schemaVersion = JFMProjectSchemaVersion;
			ReadJFMRuntimeProject(root,project);

			const YAML::Node projectNode = root["project"];
			project.id = readOr<std::string>(projectNode, "id", "jfm-project");
			project.name = readOr<std::string>(projectNode, "name", "Untitled JFM Project");
			project.metadata = readStringMap(projectNode["metadata"]);
            if(root["import_history_json"])for(const auto& record:nlohmann::json::parse(root["import_history_json"].as<std::string>()))project.importHistory.push_back(ImportEdge::Record(record));

			for (const YAML::Node &characteristicNode : root["characteristics"])
				project.characteristics.push_back(readCharacteristicInfo(characteristicNode));

			for (const YAML::Node &groupNode : root["groups"])
			{
				JFMGroup group{
					readOr<std::string>(groupNode, "id", {}),
					readOr<std::string>(groupNode, "name", "Group"),
					readOr<std::string>(groupNode, "parent_id", {})};
				group.metadata = readStringMap(groupNode["metadata"]);
				project.groups.push_back(std::move(group));
			}

			for (const YAML::Node &seriesNode : root["series"])
			{
				JFMSeries series;
				series.id = readOr<std::string>(seriesNode, "id", {});
				series.name = readOr<std::string>(seriesNode, "name", "Series");
				series.groupId = readOr<std::string>(seriesNode, "group_id", {});
				series.metadata = readStringMap(seriesNode["metadata"]);
				for (const YAML::Node &characteristicNode : seriesNode["characteristics"])
				{
					if (characteristicNode.IsScalar())
						series.characteristicIds.push_back(legacyIdFromText(characteristicNode.as<std::string>()));
					else
					{
						JFMCharacteristicInfo characteristic = readCharacteristicInfo(characteristicNode);
						series.characteristicIds.push_back(characteristic.id);
						project.characteristics.push_back(std::move(characteristic));
					}
				}
				project.series.push_back(std::move(series));
			}

			for (const YAML::Node &runNode : root["fit_runs"])
				project.fitRuns.push_back(JFMFitRun{readOr<std::string>(runNode, "id", {}), readOr<std::string>(runNode, "name", {}), readOr<std::string>(runNode, "status", "not_started")});

			for (const YAML::Node &runNode : root["monte_carlo_runs"])
				project.monteCarloRuns.push_back(JFMMonteCarloRun{readOr<std::string>(runNode, "id", {}), readOr<std::string>(runNode, "name", {}), readOr<std::string>(runNode, "status", "not_started")});

			for (const YAML::Node &analysisNode : root["derived_analyses"])
				project.derivedAnalyses.push_back(JFMDerivedAnalysis{readOr<std::string>(analysisNode, "id", {}), readOr<std::string>(analysisNode, "name", {}), readOr<std::string>(analysisNode, "status", "not_started")});

			for (const YAML::Node &scriptNode : root["scripts"])
			{
				project.scripts.push_back(JFMScriptInfo{
					readOr<std::string>(scriptNode, "id", {}),
					readOr<std::string>(scriptNode, "name", {}),
					Path::FromResolved(std::filesystem::u8path(readOr<std::string>(scriptNode, "path", {}))),
					readOr<bool>(scriptNode, "enabled", true),
					readOr<std::size_t>(scriptNode, "reload_count", 0)});
			}

			for (const YAML::Node &groupingNode : root["groupings"])
			{
				JFMGroupingDefinition grouping;
				grouping.id = readOr<std::string>(groupingNode, "id", {});
				grouping.name = readOr<std::string>(groupingNode, "name", "Grouping");
				if (groupingNode["source_series"])
					grouping.sourceSeriesIds = groupingNode["source_series"].as<std::vector<std::string>>();
				grouping.metadataKey = readOr<std::string>(groupingNode, "metadata_key", "temperature_K");
				grouping.mode = readGroupingMode(groupingNode);
				grouping.numericStep = readOr<double>(groupingNode, "numeric_step", 1.0);
				grouping.includeMissing = readOr<bool>(groupingNode, "include_missing", true);
				project.groupings.push_back(std::move(grouping));
			}

            for(const auto& n:root["campaigns"])project.campaigns.push_back(readCampaign(n));
            for(const auto& n:root["analysis_runs"])project.analysisRuns.push_back(readAnalysisRun(n,project));
			if (project.series.empty())
				project.series.push_back(JFMSeries{"series-1", "Series 1", {}, {}});
			return project;
		}
		catch (const std::exception &error)
		{
			return makeYamlError("Project load failed.", error.what());
		}
	}
} // namespace SST::Prototypes::JFM
