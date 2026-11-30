#pragma once
#include <imgui.h>
#include <imgui_internal.h>
#include <optional>

namespace SST {
// Visit hidden descendants for collapse-all, then leave each node closed for the next frame.
inline bool TreeNodeWithRequest(const char* id, ImGuiTreeNodeFlags flags, const std::optional<bool>& request) {
    if(request)ImGui::SetNextItemOpen(true);
    const auto storageId=ImGui::GetID(id);
    const bool open=ImGui::TreeNodeEx(id,flags);
    if(request && !*request)ImGui::GetStateStorage()->SetInt(storageId,0);
    return open;
}
inline bool TreeKeyboardFocused() {
    const auto& io=ImGui::GetIO();
    return ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !io.WantTextInput &&
        !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId);
}
inline bool TreeDeletePressed() {
    const auto& io=ImGui::GetIO();
    return TreeKeyboardFocused() && !io.KeyCtrl && !io.KeyAlt && !io.KeyShift && !io.KeySuper &&
        (ImGui::IsKeyPressed(ImGuiKey_Delete,false) || ImGui::IsKeyPressed(ImGuiKey_Backspace,false));
}
}
