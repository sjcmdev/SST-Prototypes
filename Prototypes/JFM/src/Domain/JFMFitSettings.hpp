#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>
namespace SST::Prototypes::JFM {
	struct JFMParameterSolverSetting
	{
		double minimum = 0.0;
		double maximum = 1.0;
		bool monteCarloFree = true;
        bool operator==(const JFMParameterSolverSetting&) const = default;
	};

	struct JFMMonteCarloParameterPair
	{
		std::string x;
		std::string y;

		[[nodiscard]] bool operator==(const JFMMonteCarloParameterPair &) const = default;
	};

	struct JFMAutoPrefitSettings
	{
		// Width of the moving window used by the auto model/range selection's
		// residual statistics and weights (docs/model-detection.md §6.2):
		// window_size = odd(clamp(round(residualWindowFraction * pointCount),
		// residualWindowMinPoints, residualWindowMaxPoints)).
		double residualWindowFraction = 0.05;
		int residualWindowMinPoints = 5;
		int residualWindowMaxPoints = 21;
	};

	struct JFMFitMonteCarloSettings
	{
		std::string fitMethod = "lm";
        std::string recoveryStrategy = "single_start";
        std::string objectiveMode = "auto";
        double objectiveSwitchK = 3.0;
        double sigmaAbsolute = 0.0; // Instrument floor; zero generates relative noise, with an observed 1e-4 median floor for estimator weights only when the fitted current changes sign (else relative weights).
		int fitMaxIterations = 2500;
		double fitReducedChiSquaredTolerance = 1.0;
		int monteCarloSamples = 512;
		int monteCarloMaxIterations = 1500;
		bool autoCalibrateGpuSimplexIterations = true;
		int simplexCalibrationRuns = 100;
		int simplexCalibrationExtraIterations = 50;
		double monteCarloNoisePercent = 1.0;
		double monteCarloStartPerturbationPercent = 5.0;
		std::uint32_t monteCarloSeed = 42;
		bool preferGpu = true;
        bool useCpuWithGpu = true;
		bool saveSamples = true;
		int savedSampleLimit = 0;
		std::array<std::array<float, 4>, 5> sigmaColors = {{
			{1.00f, 0.12156863f, 0.07843137f, 1.00f},
			{1.00f, 0.90196078f, 0.05882353f, 1.00f},
			{0.00f, 1.00f, 0.90980392f, 1.00f},
            {0.65f, 0.45f, 0.85f, 1.0f}, {0.65f, 0.65f, 0.65f, 1.0f}}};
		std::array<bool, 5> showSigmaClasses = {true, true, true, true, true};
		std::array<bool, 3> showSigmaEllipses = {false, false, false};
		float scatterZoomOut = 0.08f;
		std::vector<JFMMonteCarloParameterPair> defaultParameterPairs = {{"A", "I0"}, {"Rs", "Rsh"}};
		std::unordered_map<std::string, JFMParameterSolverSetting> parameters;
        bool operator==(const JFMFitMonteCarloSettings&) const = default;
	};

}
