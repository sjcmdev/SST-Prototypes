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
void PostSwap();
void FatalError(const char* message);
// Every clicked menu/context action needs an observable postcondition, including harmless actions.
void ClickAndCheck(ImGuiTestContext*, const char* path, const std::function<bool()>& reacted, bool menu = true);
}
