#include "Core/dspch.hpp"

#include "Presentation/Panels/JFMOverviewPanel.hpp"

#include <imgui.h>
#include "Presentation/JFMLightWidgets.hpp"
#include "Analysis/JFMLightSeries.hpp"

namespace SST::Prototypes::JFM
{

	std::size_t countCharacteristics(const JFMProject &project)
	{
		return project.characteristics.size();
	}
	

	JFMOverviewPanel::JFMOverviewPanel(Ref<JFMWorkspaceStore> store, std::string title, bool visibleByDefault)
		: EditorWindow("jfm.overview", std::move(title), visibleByDefault, {.duplicable = true, .kind = PanelKind::Document, .home = DockZone::Main}), m_Store(std::move(store))
	{
	}

	WindowDuplicate JFMOverviewPanel::Duplicate() const
	{
		return {CreateRef<JFMOverviewPanel>(*this), {}};
	}

	void JFMOverviewPanel::RenderContent()
	{
		const JFMProject project = m_Store != nullptr ? m_Store->GetProjectSnapshot() : JFMProject{};
		const auto projectPath = m_Store != nullptr ? m_Store->GetProjectPath() : std::optional<Path>{};
		const auto selected = m_Store != nullptr ? m_Store->GetSelectedCharacteristicRecord() : std::optional<JFMCharacteristicRecord>{};

		ImGui::TextUnformatted(project.name.c_str());
		ImGui::Separator();
		ImGui::Text("Series: %zu", project.series.size());
		ImGui::Text("Characteristics: %zu", countCharacteristics(project));
		ImGui::Text("Fit runs: %zu", project.fitRuns.size());
		ImGui::Text("MC runs: %zu", project.monteCarloRuns.size());
		ImGui::Text("Project file: %s", projectPath ? projectPath->Utf8().c_str() : "<unsaved>");
		ImGui::Spacing();
		if (selected)
		{
			ImGui::Text("Selected: %s", selected->info.name.c_str());
			ImGui::Text("Points: %zu", selected->data ? selected->data->voltage.size() : 0);
			ImGui::Text("Temperature: %s",
			            selected->info.temperatureK ? std::to_string(*selected->info.temperatureK).c_str() : "<missing>");
			ImGui::Text("Source: %s", selected->info.sourcePath.Utf8().c_str());
		}
		else
		{
			ImGui::TextDisabled("No characteristic selected");
		}

		        if (selected) RenderJFMLightMetrics(*selected);
        if (m_Store && ImGui::CollapsingHeader("Light characteristics")) {
            if (ImGui::BeginTable("##light_characteristics", 13, ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollX)) {
                for (auto name : {"Name", "Voc data [V]", "Voc model [V]", "Isc data [A]", "Isc model [A]", "Pmax data [W]", "Pmax model [W]", "Vmp data [V]", "Vmp model [V]", "Imp data [A]", "Imp model [A]", "FF data", "FF model"}) ImGui::TableSetupColumn(name);
                ImGui::TableHeadersRow();
                for (const auto &info : project.characteristics) {
                    const auto record = m_Store->FindCharacteristicRecord({m_Store->GetActiveProjectHandle(), info.id});
                    if (!record || !record->data) continue;
                    const auto data = AnalyzeJFMLight(*record->data); if (!data) continue;
                    const auto model = AnalyzeJFMModelLight(*record);
                    ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(info.name.c_str());
                    for (int source=0; source<2; ++source) {
                        const auto &m = source == 0 ? data : model;

                        const double values[] = {m ? m->vocV : 0, m ? m->iscA : 0, m ? m->pmaxW : 0, m ? m->vmpV : 0, m ? m->impA : 0, m ? m->ff : 0};
                        for (int n=0; n<6; ++n) { ImGui::TableSetColumnIndex(1+2*n+source); if (m) ImGui::Text("%.7g", values[n]); else ImGui::TextDisabled("n/a"); }
                    }
                }
                ImGui::EndTable();
            }
        }
        if (m_Store && ImGui::CollapsingHeader("Light series and hysteresis")) RenderLightSeries(project);
        ImGui::Separator();
		const std::string status = m_Store != nullptr ? m_Store->GetStatusMessage() : std::string{};
		ImGui::TextWrapped("%s", status.c_str());

	}
	bool JFMOverviewPanel::RestoreViewState(const std::any &state)
	{
		if (!state.has_value()) return true;
		const auto *variable = std::any_cast<std::string>(&state);
		if (!variable) return false;
		m_SeriesVariable = *variable;
		return true;
	}

	std::string JFMOverviewPanel::EncodeViewState(const std::any &state) const
	{
		const auto *variable = std::any_cast<std::string>(&state);
		return variable ? *variable : std::string{};
	}

	// ponytail: recomputed every frame while the header is open (same as the light table above); cache by project revision if projects grow past ~1000 curves.
	void JFMOverviewPanel::RenderLightSeries(const JFMProject &project)
	{
		std::vector<JFMCharacteristicRecord> records;
		for (const auto &info : project.characteristics)
			if (auto record = m_Store->FindCharacteristicRecord({m_Store->GetActiveProjectHandle(), info.id})) records.push_back(std::move(*record));
		const auto variables = JFMLightSeriesVariables(records);
		if (m_SeriesVariable.empty() && !variables.empty())
			for (const char *guess : {"suns", "intensity", "irradiance", "light"})
				if (std::find(variables.begin(), variables.end(), guess) != variables.end()) { m_SeriesVariable = guess; break; }
		ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted("Intensity variable"); ImGui::SameLine();
		ImGui::SetNextItemWidth(220);
		if (ImGui::BeginCombo("##series_variable", m_SeriesVariable.empty() ? "<choose>" : m_SeriesVariable.c_str())) {
			for (const auto &key : variables) if (ImGui::Selectable(key.c_str(), key == m_SeriesVariable)) m_SeriesVariable = key;
			ImGui::EndCombo();
		}
		ImGui::SameLine(); ImGui::TextDisabled("(metadata key with a number in at least 3 light curves; unit free)");
		if (!m_SeriesVariable.empty()) {
			// Scope = one JFM series and one sweep direction (resultsui1, 12-09): the whole project would fit n and alpha
			// across different devices and across forward/reverse sweeps.
			const auto inSeries = [&](const JFMSeries &s, const JFMCharacteristicRecord &r) {
				return std::find(s.characteristicIds.begin(), s.characteristicIds.end(), r.info.id) != s.characteristicIds.end() && JFMNumericMetadata(r.info, m_SeriesVariable);
			};
			std::vector<const JFMSeries *> scopes;
			for (const auto &s : project.series)
				if (std::any_of(records.begin(), records.end(), [&](const auto &r) { return inSeries(s, r); })) scopes.push_back(&s);
			std::vector<JFMCharacteristicRecord> scoped;
			if (scopes.empty()) ImGui::TextDisabled("Light series: no JFM series holds curves with a numeric %s", m_SeriesVariable.c_str());
			else {
				auto scope = std::find_if(scopes.begin(), scopes.end(), [&](const auto *s) { return s->id == m_LightSeriesId; });
				if (scope == scopes.end()) { scope = scopes.begin(); m_LightSeriesId = (*scope)->id; }
				ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted("Series"); ImGui::SameLine();
				ImGui::SetNextItemWidth(220);
				if (ImGui::BeginCombo("##light_series_scope", (*scope)->name.c_str())) {
					for (const auto *s : scopes) if (ImGui::Selectable((s->name + "##" + s->id).c_str(), s == *scope)) m_LightSeriesId = s->id;
					ImGui::EndCombo();
				}
				std::vector<std::string> directions;
				for (const auto &r : records)
					if (inSeries(**scope, r)) {
						scoped.push_back(r);
						if (std::find(directions.begin(), directions.end(), r.info.sweep.direction) == directions.end()) directions.push_back(r.info.sweep.direction);
					}
				if (std::find(directions.begin(), directions.end(), m_LightDirection) == directions.end()) m_LightDirection = directions.front();
				if (directions.size() > 1) {
					ImGui::SameLine(); ImGui::TextUnformatted("Sweep"); ImGui::SameLine();
					ImGui::SetNextItemWidth(140);
					if (ImGui::BeginCombo("##light_series_sweep", m_LightDirection.c_str())) {
						for (const auto &d : directions) if (ImGui::Selectable(d.c_str(), d == m_LightDirection)) m_LightDirection = d;
						ImGui::EndCombo();
					}
				}
				std::erase_if(scoped, [&](const auto &r) { return r.info.sweep.direction != m_LightDirection; });
			}
			const auto series = AnalyzeJFMLightSeries(scoped, m_SeriesVariable);
			if (const auto &fit = series.vocLnX) {
				ImGui::Text("Voc vs ln X: slope %.5g \u00b1 %.2g V, R\u00b2 %.6f, %d curves", fit->slope, fit->slopeStd, fit->rSquared, fit->count);
				if (series.ideality) ImGui::Text("Ideality n = %.4g \u00b1 %.2g at T = %.2f K", *series.ideality, *series.idealityStd, *series.temperatureK);
				else ImGui::TextDisabled("Ideality n: needs one common temperature (within 1 K) on every curve");
			} else ImGui::TextDisabled("Voc vs ln X: needs at least 3 light curves with a positive %s", m_SeriesVariable.c_str());
			if (const auto &fit = series.lnIscLnX)
				ImGui::Text("|Isc| = b X^alpha: alpha = %.4g \u00b1 %.2g, R\u00b2 %.6f", fit->slope, fit->slopeStd, fit->rSquared);
			if (!series.points.empty() && ImGui::BeginTable("##light_series", 7, ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollX)) {
				for (auto name : {"Name", "X", "T [K]", "Voc [V]", "Isc [A]", "FF", "Sweep"}) ImGui::TableSetupColumn(name);
				ImGui::TableHeadersRow();
				for (const auto &p : series.points) {
					ImGui::TableNextRow();
					ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(p.name.c_str());
					ImGui::TableSetColumnIndex(1); ImGui::Text("%.6g", p.x);
					ImGui::TableSetColumnIndex(2); if (p.temperatureK) ImGui::Text("%.2f", *p.temperatureK); else ImGui::TextDisabled("n/a");
					ImGui::TableSetColumnIndex(3); ImGui::Text("%.6g", p.metrics.vocV);
					ImGui::TableSetColumnIndex(4); ImGui::Text("%.6g", p.metrics.iscA);
					ImGui::TableSetColumnIndex(5); ImGui::Text("%.4f", p.metrics.ff);
					ImGui::TableSetColumnIndex(6); ImGui::TextUnformatted(p.direction.c_str());
				}
				ImGui::EndTable();
			}
		}
		const auto pairs = PairJFMHysteresis(records);
		ImGui::Spacing();
		if (pairs.empty()) { ImGui::TextDisabled("Hysteresis index: no forward/reverse sweep pairs (import with 'split forward/reverse')"); return; }
		ImGui::TextUnformatted("Hysteresis index HI = (Pmax_rev - Pmax_fwd) / Pmax_rev");
		if (ImGui::BeginTable("##hysteresis", 4, ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable)) {
			for (auto name : {"Measurement", "Pmax fwd [W]", "Pmax rev [W]", "HI"}) ImGui::TableSetupColumn(name);
			ImGui::TableHeadersRow();
			for (const auto &pair : pairs) {
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(pair.name.c_str());
				ImGui::TableSetColumnIndex(1); ImGui::Text("%.6g", pair.pmaxForwardW);
				ImGui::TableSetColumnIndex(2); ImGui::Text("%.6g", pair.pmaxReverseW);
				ImGui::TableSetColumnIndex(3); ImGui::Text("%.4f", pair.hysteresisIndex);
			}
			ImGui::EndTable();
		}
	}
} // namespace SST::Prototypes::JFM
