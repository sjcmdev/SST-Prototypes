#include "Core/dspch.hpp"

#include "Presentation/Panels/JFMOverviewPanel.hpp"

#include <imgui.h>
#include "Presentation/JFMLightWidgets.hpp"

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
        ImGui::Separator();
		const std::string status = m_Store != nullptr ? m_Store->GetStatusMessage() : std::string{};
		ImGui::TextWrapped("%s", status.c_str());

	}
} // namespace SST::Prototypes::JFM
