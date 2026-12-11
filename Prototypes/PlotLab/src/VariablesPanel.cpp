#include "VariablesPanel.hpp"
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <imgui.h>
#include <cfloat>
#include <cstring>
#include <string>

namespace SST::Prototypes::PlotLab {
namespace w=sst::ui::widgets;

void VariablesPanel::Apply(const pl::SetVariable& edit) {
    try {
        doc.WorksheetCommand(edit);
        error.clear();
    } catch (const std::exception& failure) {
        error = failure.what();
    }
}

void VariablesPanel::Remove(pl::Id sheet, pl::Id variable) {
    try {
        doc.WorksheetCommand(pl::RemoveVariable{sheet, variable});
        error.clear();
    } catch (const std::exception& failure) {
        error = failure.what();
    }
}

void VariablesPanel::Render() {
    if (!open) return;
    ImGui::SetNextWindowSize({640, 420}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Variables###PlotLabVariables", &open)) { ImGui::End(); return; }
    const auto sheet = doc.activeSheet;
    if (!sheet || !doc.project->objects().contains(sheet) || !std::holds_alternative<pl::Worksheet>(doc.project->object(sheet).data)) {
        ImGui::TextUnformatted("Open a worksheet to see its variables.");
        ImGui::End();
        return;
    }
    const auto& variables = std::get<pl::Worksheet>(doc.project->object(sheet).data).variables;
    if (ImGui::Button("Add")) {
        std::string name = "var" + std::to_string(variables.size() + 1);
        Apply(pl::SetVariable{sheet, 0, name, 0.0, "", ""});
    }
    ImGui::Separator();
    if (ImGui::BeginTable("##variables", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY, {0, 220})) {
        ImGui::TableSetupColumn("Name");
        ImGui::TableSetupColumn("Value");
        ImGui::TableSetupColumn("Unit");
        ImGui::TableSetupColumn("Source");
        ImGui::TableSetupColumn("Used by");
        ImGui::TableHeadersRow();
        for (const auto& variable : variables) {
            ImGui::TableNextRow();
            const std::string id = std::to_string(variable.id);
            ImGui::TableSetColumnIndex(0);
            char name[129] = {};
            std::strncpy(name, variable.name.c_str(), sizeof name - 1);
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputText(("##name" + id).c_str(), name, sizeof name);
            if (ImGui::IsItemDeactivatedAfterEdit() && name != variable.name) {
                Apply(pl::SetVariable{sheet, variable.id, name, variable.value, variable.unit, variable.comment});
            }
            ImGui::TableSetColumnIndex(1);
            if (const auto* number = std::get_if<double>(&variable.value)) {
                // Drag shows the live value; the single Apply happens on release, so one drag is one Undo step.
                double shown = dragging == variable.id ? dragValue : *number;
                ImGui::SetNextItemWidth(-FLT_MIN);
                w::Double(("##value" + id).c_str(), &shown, 1, "%.8g", "Drag; Ctrl+click for exact typing.");
                if (ImGui::IsItemActive()) { dragging = variable.id; dragValue = shown; }
                if (ImGui::IsItemDeactivatedAfterEdit()) {
                    dragging = 0;
                    Apply(pl::SetVariable{sheet, variable.id, variable.name, shown, variable.unit, variable.comment});
                }
            } else {
                ImGui::TextUnformatted(std::get<std::string>(variable.value).c_str());
            }
            ImGui::TableSetColumnIndex(2);
            ImGui::TextUnformatted(variable.unit.c_str());
            ImGui::TableSetColumnIndex(3);
            ImGui::TextUnformatted("manual");
            ImGui::TableSetColumnIndex(4);
            std::string users;
            for (pl::Id column : pl::variableUsers(*doc.project, sheet, variable.id)) users += (users.empty() ? "" : ", ") + doc.project->object(column).name;
            ImGui::TextUnformatted(users.c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton(("Delete##" + id).c_str())) Remove(sheet, variable.id);
        }
        ImGui::EndTable();
    }
    if (!error.empty()) ImGui::TextColored({1, 0.4f, 0.4f, 1}, "%s", error.c_str());

    // Lookup preview: the same function the formulas use; shows how many rows fall within the tolerance.
    ImGui::Separator();
    ImGui::TextUnformatted("Lookup preview");
    std::vector<pl::Id> columns;
    for (pl::Id id : doc.project->children(sheet)) if (std::holds_alternative<pl::Column>(doc.project->object(id).data)) columns.push_back(id);
    if (columns.empty()) { ImGui::TextUnformatted("No columns."); ImGui::End(); return; }
    if (column >= columns.size()) column = 0;
    if (ImGui::BeginCombo("Column##lookup", doc.project->object(columns[column]).name.c_str())) {
        for (std::size_t i = 0; i < columns.size(); ++i)
            if (ImGui::Selectable(doc.project->object(columns[i]).name.c_str(), i == column)) column = i;
        ImGui::EndCombo();
    }
    w::Double("Value x##lookup", &x, 1, "%.8g");
    w::Double("Abs tolerance##lookup", &atol, 0.1, "%.8g");
    w::Double("Rel tolerance##lookup", &rtol, 0.001, "%.8g");
    ImGui::SliderInt("Max results##lookup", &wanted, 0, 50, wanted == 0 ? "all" : "%d");
    try {
        const auto id = columns[column];
        const auto& revision = doc.project->object(id).numericRevision;
        const bool stale = !cache || cache->column != id || cache->revision != revision || cache->x != x || cache->atol != atol || cache->rtol != rtol || cache->wanted != wanted;
        if (stale) {
            cache = Cache{id, revision, x, atol, rtol, wanted, pl::lookupIndexOf(*doc.project, id, x, atol, rtol, static_cast<std::size_t>(wanted))};
        }
        const auto& result = cache->result;
        ImGui::Text("%zu of %zu within tolerance", result.rows.size(), result.total);
        if (result.rows.empty()) ImGui::TextUnformatted("No match.");
        for (std::size_t i = 0; i < result.rows.size(); ++i)
            ImGui::Text("row %zu  value %.8g  distance %.4g", result.rows[i] + 1, result.values[i], result.distances[i]);
    } catch (const std::exception& failure) {
        ImGui::TextColored({1, 0.4f, 0.4f, 1}, "%s", failure.what());
    }
    ImGui::End();
}
}
