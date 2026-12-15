#pragma once
#include <optional>

#include <array>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "Core/Utils/Path.hpp"
#include "Domain/JFMFitSettings.hpp"

namespace SST::Prototypes::JFM
{
	struct JFMColorPreset
	{
		std::string name;
		std::array<float, 4> start = {0.15f, 0.75f, 1.00f, 1.00f};
		std::array<float, 4> end = {1.00f, 0.12f, 0.55f, 1.00f};
	};

	struct JFMUserSettings
	{
		Path defaultImportDirectory;
		Path defaultProjectsDirectory;
		Path defaultScriptsDirectory;
		std::vector<JFMColorPreset> colorPresets;
		std::string defaultColorPresetName;
		bool defaultPlotSemiLog = true;
		bool defaultPlotAutoFit = true;
		bool defaultPlotShowLegend = false;
		float defaultPlotFitPadding = 0.08f;
		std::optional<std::vector<std::string>> rawPlotUnhideTools; // Raw Plot tools shown at the Unhide level; nullopt = panel defaults (plview2)
		bool showPrefitCurves = true;
		std::array<float, 4> prefitCurveColor = {0.20f, 0.85f, 0.36f, 1.00f};
		float prefitCurveLineWeight = 2.0f;
		bool prefitCurvesFitRangeOnly = false;
		bool showFitCurves = true;
		std::array<float, 4> fitCurveColor = {0.12f, 0.58f, 1.00f, 1.00f};
		float fitCurveLineWeight = 2.0f;
		bool fitCurvesFitRangeOnly = false;
		bool showTunedCurves = false;
		std::array<float, 4> tunedCurveColor = {1.00f, 0.48f, 0.06f, 1.00f};
		float tunedCurveLineWeight = 2.0f;
		bool tunedCurvesFitRangeOnly = false;
		bool autoPrefitFitOnRangeChange = false;
		bool autoPrefitOnRangeChange = false;
		bool autoFitOnRangeChange = false;
		float hoveredCurveLineWeight = 3.5f;
		bool autoPlotAfterImport = true;
		JFMFitMonteCarloSettings fitMonteCarlo;
		JFMAutoPrefitSettings autoPrefit;
		std::vector<Path> recentProjects;
	};

	class JFMUserSettingsStore
	{
	public:
		explicit JFMUserSettingsStore(Path configDirectory, Path prototypeRoot = {});

		[[nodiscard]] JFMUserSettings GetSnapshot() const;
		[[nodiscard]] Path GetSettingsPath() const;
		[[nodiscard]] Path GetDefaultImportDirectory() const;
		[[nodiscard]] Path GetDefaultProjectsDirectory() const;
		[[nodiscard]] Path GetDefaultScriptsDirectory() const;
		[[nodiscard]] std::vector<Path> GetRecentProjects() const;

		void Load();
        [[nodiscard]] std::string GetLoadError() const;
		void Save() const;
		void SetDefaultImportDirectory(Path path);
		void SetDefaultProjectsDirectory(Path path);
		void SetDefaultScriptsDirectory(Path path);
		void SetPlotDefaults(bool semiLog, bool autoFit, bool showLegend, float fitPadding);
		void SetRawPlotUnhideTools(std::vector<std::string> ids);
		void SetPrefitCurveDefaults(bool show, std::array<float, 4> color, float lineWeight, bool fitRangeOnly, float hoverLineWeight);
		void SetFitCurveDefaults(bool show, std::array<float, 4> color, float lineWeight, bool fitRangeOnly);
		void SetTunedCurveDefaults(bool show, std::array<float, 4> color, float lineWeight, bool fitRangeOnly);
		void SetAutoPrefitFitOnRangeChange(bool enabled);
		void SetAutoRangeAnalysis(bool prefit, bool fit);
		void SetAutoPlotAfterImport(bool enabled);
		void SetFitMonteCarloSettings(JFMFitMonteCarloSettings settings);
		void SetAutoPrefitSettings(JFMAutoPrefitSettings settings);
		void SetColorPresets(std::vector<JFMColorPreset> presets);
		void SetDefaultColorPreset(std::string presetName);
		void AddRecentProject(Path path);

	private:
		[[nodiscard]] static Path ResolvePrototypeRoot(Path start);
		[[nodiscard]] static JFMUserSettings MakeDefaults(const Path &prototypeRoot);

	private:
		mutable std::mutex m_Mutex;
		Path m_ConfigDirectory;
		Path m_PrototypeRoot;
		JFMUserSettings m_Settings;
        std::string m_LoadError;
	};
} // namespace SST::Prototypes::JFM
