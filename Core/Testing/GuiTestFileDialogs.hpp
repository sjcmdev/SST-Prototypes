#pragma once
#include "Core/Utils/Path.hpp"
#include <vector>
namespace SST::GuiTests {
// Deterministic answers at the native-dialog edge; no OS dialog is automated by ImGui.
void SetFileDialogAnswers(std::vector<Path> paths);
int FileDialogRequests();
}
