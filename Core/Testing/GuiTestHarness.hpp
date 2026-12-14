#pragma once
#include <filesystem>
#include <functional>
struct ImGuiTestEngine;
struct ImGuiTestContext;
namespace SST { class Application; }
namespace SST::GuiTests {
// Register tests against the real application after its normal setup has completed.
int Run(int argc, char** argv, const std::function<void(Application&)>& setup,
        const std::function<void(ImGuiTestEngine*, Application&)>& registerTests);
void RegisterAppearanceTest(ImGuiTestEngine*, Application&, const char* suite);
void PostSwap();
void FatalError(const char* message);
const std::filesystem::path& EvidenceDirectory();
void RunOnMainThread(ImGuiTestContext*, std::function<void()>);
// Test Engine keys reach ImGui only; global chords use the real Core resolver/command path.
void ExecuteShortcut(ImGuiTestContext*, Application&, const char* chord, const char* expectedCommand);
// One chord (e.g. "Ctrl+W") through the live CoreLayer key path; call twice for a two-part shortcut.
void PressChord(ImGuiTestContext*, Application&, const char* chord, bool textInput = false);
// Every clicked menu/context action needs an observable postcondition, including harmless actions.
void ClickAndCheck(ImGuiTestContext*, const char* path, const std::function<bool()>& reacted, bool menu = true);
}
