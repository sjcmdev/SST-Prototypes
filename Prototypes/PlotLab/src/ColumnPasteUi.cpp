#include "PlotLabWorkspace.hpp"
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <imgui.h>

namespace SST::Prototypes::PlotLab {
void WorkspacePanel::BeginPasteSpecial() {
    auto& doc=*state->document;
    columnPaste={doc.columnClipboard,doc.project->selectedColumns()};
    pastePreviewRevision=~std::uint64_t{};pastePreview.clear();pasteError.clear();pasteSpecialOpen=true;
}
void WorkspacePanel::PasteSpecialControls() {
    if(!pasteSpecialOpen)return;
    auto& doc=*state->document;auto& p=*doc.project;
    ImGui::OpenPopup("Paste Special");
    ImGui::SetNextWindowSize({540,0},ImGuiCond_Appearing);
    if(!ImGui::BeginPopupModal("Paste Special",nullptr,ImGuiWindowFlags_AlwaysAutoResize))return;
    ImGui::Text("Source columns: %zu | Target columns: %zu",columnPaste.clipboard?columnPaste.clipboard->size():0,columnPaste.columns.size());
    ImGui::TextWrapped("Targets follow project sheet and column order. Unchecked fields stay unchanged.");
    namespace widgets=sst::ui::widgets;
    auto& fields=columnPaste.fields;
    bool changed=false;
    changed|=widgets::Checkbox("Formula",&fields.formula,"Copy column and cell formulas, including their recalculation settings.");
    changed|=widgets::Checkbox("Comments",&fields.comments,"Copy text even when the Comments header is hidden. Header visibility stays unchanged.");
    changed|=widgets::Checkbox("Units",&fields.units,"Copy the unit label without converting numeric values.");
    changed|=widgets::Checkbox("Long Name",&fields.longName,"Copy the descriptive column label.");
    changed|=widgets::Checkbox("Set As",&fields.role,"Copy the column role. Existing curves keep their stable source IDs.");
    changed|=widgets::Checkbox("Display format",&fields.display,"Copy the display mode and precision without changing data types.");
    ImGui::Separator();
    changed|=widgets::Checkbox("Values",&fields.values,"Replace entire column values; requires matching row counts and data types.");
    changed|=widgets::Checkbox("Keep source links",&columnPaste.keepSourceLinks,"Keep original source IDs. Default: same-position counterparts in each target sheet.");
    if(changed || pastePreviewRevision!=p.revision()) {
        pastePreview.clear();pasteError.clear();pastePreviewRevision=p.revision();
        try {
            auto preview=p.operationSnapshot();auto operation=preview->worksheetEdit(columnPaste);operation.apply(*preview);
            for(auto id:p.orderedColumns(columnPaste.columns)) {
                const auto& node=preview->object(id);const auto& column=std::get<pl::Column>(node.data);
                pastePreview+=p.object(node.parent).name+" / "+node.name+" (#"+std::to_string(id)+")\n";
                if(fields.formula) {
                    const auto show=[&](const pl::Formula& definition) {
                        pastePreview+="  "+definition.expression+"\n";
                        for(auto input:definition.scriptInputs)pastePreview+="  Before Formula -> "+preview->object(input).name+" (#"+std::to_string(input)+")\n";
                        for(const auto& [token,input]:definition.bindings) {
                            const auto& source=preview->object(input);
                            pastePreview+="  "+token+" -> "+preview->object(source.parent).name+" / "+source.name+" (#"+std::to_string(input)+")\n";
                        }
                    };
                    if(column.formula)show(*column.formula);
                    for(const auto& [row,definition]:column.cellFormulas)show(definition);
                    if(!column.formula && column.cellFormulas.empty())pastePreview+="  No formula (clears target formula)\n";
                }
            }
        } catch(const std::exception& e){pasteError=e.what();}
    }
    ImGui::SeparatorText("Preview");
    ImGui::BeginChild("##paste-preview",{510,150},ImGuiChildFlags_Borders);
    if(pasteError.empty())ImGui::TextUnformatted(pastePreview.c_str());else ImGui::TextWrapped("Cannot paste: %s",pasteError.c_str());
    ImGui::EndChild();
    ImGui::BeginDisabled(!pasteError.empty());
    if(ImGui::Button("Apply"))Attempt([&]{doc.WorksheetCommand(columnPaste);pasteSpecialOpen=false;columnPaste={};ImGui::CloseCurrentPopup();});
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("%s",pasteError.empty()?"Apply all targets in one Undo step.":pasteError.c_str());
    ImGui::EndDisabled();ImGui::SameLine();
    if(ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)){pasteSpecialOpen=false;columnPaste={};ImGui::CloseCurrentPopup();}
    ImGui::EndPopup();
}
}
