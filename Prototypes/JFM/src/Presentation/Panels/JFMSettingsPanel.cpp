#include "Core/dspch.hpp"

#include "Presentation/Panels/JFMSettingsPanel.hpp"

#include "Core/Platform/NativeFileDialog.hpp"

#include <cstddef>
#include <cstdio>
#include <imgui.h>
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <string>
#include <utility>

namespace SST::Prototypes::JFM
{
	JFMSettingsPanel::JFMSettingsPanel(Ref<JFMUserSettingsStore> settings)
		: EditorWindow("jfm.settings", "JFM Settings", false, {.duplicable = true, .kind = PanelKind::Tool, .home = DockZone::Bottom}), m_Settings(std::move(settings))
	{
	}

	WindowDuplicate JFMSettingsPanel::Duplicate() const
	{
		return {CreateRef<JFMSettingsPanel>(*this), {}};
	}

	void JFMSettingsPanel::RenderContent()
	{
		if (m_Settings == nullptr)
			return;

		const auto loadError=m_Settings->GetLoadError();
        if(!loadError.empty()) ImGui::TextWrapped("%s",loadError.c_str());
        const JFMUserSettings settings = m_Settings->GetSnapshot();
		ImGui::SeparatorText("JFM Paths");
		renderPathRow("Import directory", settings.defaultImportDirectory, &JFMUserSettingsStore::SetDefaultImportDirectory);
		renderPathRow("Projects directory", settings.defaultProjectsDirectory, &JFMUserSettingsStore::SetDefaultProjectsDirectory);
		renderPathRow("Scripts directory", settings.defaultScriptsDirectory, &JFMUserSettingsStore::SetDefaultScriptsDirectory);
		renderPlotDefaults(settings);
		renderNumericSettings(settings);
		renderColorPresets(settings);
	}

	void JFMSettingsPanel::renderPathRow(const char *label, const Path &path, void (JFMUserSettingsStore::*setter)(Path))
	{
		ImGui::TextUnformatted(label);
		ImGui::SameLine(160.0f);
		ImGui::TextWrapped("%s", path.Utf8().c_str());
		ImGui::SameLine();
		if (ImGui::Button(("...##" + std::string(label)).c_str()))
		{
			if (std::vector<Path> paths = PickFoldersDialog(false, path); !paths.empty() && m_Settings != nullptr)
				((*m_Settings).*setter)(paths.front());
		}
	}

	void JFMSettingsPanel::renderPlotDefaults(JFMUserSettings settings)
	{
		ImGui::SeparatorText("JFM Plot Defaults");
		if (!m_PlotDraftInitialized)
		{
			m_DefaultPlotSemiLog = settings.defaultPlotSemiLog;
			m_DefaultPlotAutoFit = settings.defaultPlotAutoFit;
			m_DefaultPlotShowLegend = settings.defaultPlotShowLegend;
			m_DefaultPlotFitPadding = settings.defaultPlotFitPadding;
			m_ShowPrefitCurves = settings.showPrefitCurves;
			m_PrefitCurveColor = settings.prefitCurveColor;
			m_PrefitCurveLineWeight = settings.prefitCurveLineWeight;
			m_PrefitCurvesFitRangeOnly = settings.prefitCurvesFitRangeOnly;
			m_HoveredCurveLineWeight = settings.hoveredCurveLineWeight;
			m_PlotDraftInitialized = true;
		}
		bool changed = false;
		changed |= sst::ui::widgets::Checkbox("Semi-log by default", &m_DefaultPlotSemiLog);
		changed |= sst::ui::widgets::Checkbox("Auto fit by default", &m_DefaultPlotAutoFit);
		changed |= sst::ui::widgets::Checkbox("Show legend by default", &m_DefaultPlotShowLegend);
		sst::ui::widgets::SliderFloat("Default scroll out", &m_DefaultPlotFitPadding, 0.0f, 0.5f, "%.2f");
		const bool fitPaddingCommitted = ImGui::IsItemDeactivatedAfterEdit();
		bool autoPlot = settings.autoPlotAfterImport;
		if (sst::ui::widgets::Checkbox("Plot after import by default", &autoPlot))
			m_Settings->SetAutoPlotAfterImport(autoPlot);
		if (changed)
			m_Settings->SetPlotDefaults(m_DefaultPlotSemiLog, m_DefaultPlotAutoFit, m_DefaultPlotShowLegend, m_DefaultPlotFitPadding);
		if (fitPaddingCommitted)
			m_Settings->SetPlotDefaults(m_DefaultPlotSemiLog, m_DefaultPlotAutoFit, m_DefaultPlotShowLegend, m_DefaultPlotFitPadding);

		ImGui::SeparatorText("Prefit curves");
		bool prefitChanged = false;
		prefitChanged |= sst::ui::widgets::Checkbox("Show prefit curves", &m_ShowPrefitCurves);
		prefitChanged |= sst::ui::widgets::Checkbox("Show only in fit range", &m_PrefitCurvesFitRangeOnly);
		if (sst::ui::widgets::BeginLabelledRow("Prefit curve color"))
			(void)ImGui::ColorEdit4("##prefit_color", m_PrefitCurveColor.data(), ImGuiColorEditFlags_NoInputs);
		const bool prefitColorCommitted = ImGui::IsItemDeactivatedAfterEdit();
		sst::ui::widgets::EndLabelledRow();
		sst::ui::widgets::SliderFloat("Prefit curve thickness", &m_PrefitCurveLineWeight, 0.5f, 8.0f, "%.1f");
		const bool prefitWeightCommitted = ImGui::IsItemDeactivatedAfterEdit();
		sst::ui::widgets::SliderFloat("Hovered curve thickness", &m_HoveredCurveLineWeight, 0.5f, 10.0f, "%.1f");
		const bool hoverWeightCommitted = ImGui::IsItemDeactivatedAfterEdit();
		if (prefitChanged || prefitColorCommitted || prefitWeightCommitted || hoverWeightCommitted)
			m_Settings->SetPrefitCurveDefaults(m_ShowPrefitCurves, m_PrefitCurveColor, m_PrefitCurveLineWeight, m_PrefitCurvesFitRangeOnly, m_HoveredCurveLineWeight);
	}

	void JFMSettingsPanel::renderNumericSettings(JFMUserSettings settings)
	{
		ImGui::SeparatorText("JFM Numeric");
		JFMFitMonteCarloSettings solver = settings.fitMonteCarlo;
		bool changed = false;
		ImGui::TextWrapped("Convergence requires the projected gradient and relative objective/step criteria.");
		changed |= sst::ui::widgets::Checkbox("Auto-calibrate GPU simplex iterations", &solver.autoCalibrateGpuSimplexIterations);
		changed |= sst::ui::widgets::Int("Simplex calibration runs", &solver.simplexCalibrationRuns);
		changed |= sst::ui::widgets::Int("Simplex calibration margin", &solver.simplexCalibrationExtraIterations);
		if (changed)
			m_Settings->SetFitMonteCarloSettings(std::move(solver));

		ImGui::SeparatorText("JFM Auto Prefit");
		JFMAutoPrefitSettings autoPrefit = settings.autoPrefit;
		bool autoPrefitChanged = false;
		autoPrefitChanged |= sst::ui::widgets::Double("Residual window fraction", &autoPrefit.residualWindowFraction, 0.01, "%.3f");
		autoPrefitChanged |= sst::ui::widgets::Int("Residual window min points", &autoPrefit.residualWindowMinPoints);
		autoPrefitChanged |= sst::ui::widgets::Int("Residual window max points", &autoPrefit.residualWindowMaxPoints);
		if (autoPrefitChanged)
			m_Settings->SetAutoPrefitSettings(autoPrefit);
	}

	void JFMSettingsPanel::renderColorPresets(JFMUserSettings settings)
	{
		ImGui::SeparatorText("JFM Color Presets");
		std::vector<JFMColorPreset> presets = settings.colorPresets;
		const char *defaultName = settings.defaultColorPresetName.empty() ? "<none>" : settings.defaultColorPresetName.c_str();
		if (sst::ui::widgets::BeginCombo("Default preset", defaultName))
		{
			for (const JFMColorPreset &preset : presets)
			{
				ImGui::ColorButton(("##default_start_" + preset.name).c_str(), ImVec4(preset.start[0], preset.start[1], preset.start[2], preset.start[3]));
				ImGui::SameLine();
				ImGui::ColorButton(("##default_end_" + preset.name).c_str(), ImVec4(preset.end[0], preset.end[1], preset.end[2], preset.end[3]));
				ImGui::SameLine();
				if (ImGui::Selectable(preset.name.c_str(), preset.name == settings.defaultColorPresetName))
					m_Settings->SetDefaultColorPreset(preset.name);
			}
			sst::ui::widgets::EndCombo();
		}
		for (std::size_t index = 0; index < presets.size();)
		{
			ImGui::PushID(static_cast<int>(index));
			ImGui::ColorButton("##start", ImVec4(presets[index].start[0], presets[index].start[1], presets[index].start[2], presets[index].start[3]));
			ImGui::SameLine();
			ImGui::ColorButton("##end", ImVec4(presets[index].end[0], presets[index].end[1], presets[index].end[2], presets[index].end[3]));
			ImGui::SameLine();
			ImGui::TextUnformatted(presets[index].name.c_str());
			ImGui::SameLine();
			if (ImGui::SmallButton("Remove"))
			{
				presets.erase(presets.begin() + static_cast<std::ptrdiff_t>(index));
				m_Settings->SetColorPresets(presets);
				ImGui::PopID();
				continue;
			}
			ImGui::PopID();
			++index;
		}

		ImGui::Separator();
		if (m_NewPresetName[0] == '\0')
			std::snprintf(m_NewPresetName.data(), m_NewPresetName.size(), "%s", "Custom");
		sst::ui::widgets::Text("Preset name", m_NewPresetName.data(), m_NewPresetName.size());
		if (sst::ui::widgets::BeginLabelledRow("Start color"))
            ImGui::ColorEdit4("##start_color", m_NewPresetStart.data(), ImGuiColorEditFlags_NoInputs);
        sst::ui::widgets::EndLabelledRow();
        if (sst::ui::widgets::BeginLabelledRow("End color"))
            ImGui::ColorEdit4("##end_color", m_NewPresetEnd.data(), ImGuiColorEditFlags_NoInputs);
        sst::ui::widgets::EndLabelledRow();
		if (ImGui::Button("Add preset"))
		{
			JFMColorPreset preset;
			preset.name = m_NewPresetName.data();
			preset.start = m_NewPresetStart;
			preset.end = m_NewPresetEnd;
			presets.push_back(std::move(preset));
			m_Settings->SetColorPresets(std::move(presets));
		}
	}
} // namespace SST::Prototypes::JFM
