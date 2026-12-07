#pragma once
#include "Analysis/JFMLightAnalysis.hpp"
#include <imgui.h>

namespace SST::Prototypes::JFM
{
    inline void RenderJFMLightMetrics(const JFMCharacteristicRecord &record)
    {
        if (!record.data) return;
        const auto data = AnalyzeJFMLight(*record.data);
        if (!data) return;
        const auto model = AnalyzeJFMModelLight(record);
        ImGui::SeparatorText("Light characteristic");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Isc and Imp retain measured polarity. Pmax is generated power, FF = Pmax / abs(Voc*Isc). Local linear zero interpolation; local quadratic power refinement. Model n/a: no completed photocurrent fit or no crossing in the measured range.");
        if (ImGui::BeginTable("##light_metrics", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_SizingStretchProp))
        {
            ImGui::TableSetupColumn("Quantity"); ImGui::TableSetupColumn("Data"); ImGui::TableSetupColumn("Model"); ImGui::TableHeadersRow();
            const char *names[] = {"Voc [V]", "Isc [A]", "Pmax [W]", "Vmp [V]", "Imp [A]", "FF"};
            const double values[] = {data->vocV, data->iscA, data->pmaxW, data->vmpV, data->impA, data->ff};
            const double models[] = {model ? model->vocV : 0, model ? model->iscA : 0, model ? model->pmaxW : 0, model ? model->vmpV : 0, model ? model->impA : 0, model ? model->ff : 0};
            for (int n = 0; n < 6; ++n)
            {
                ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(names[n]);
                ImGui::TableSetColumnIndex(1); ImGui::Text("%.7g", values[n]);
                ImGui::TableSetColumnIndex(2); if (model) ImGui::Text("%.7g", models[n]); else ImGui::TextDisabled("n/a");
            }
            ImGui::EndTable();
        }
    }
}
