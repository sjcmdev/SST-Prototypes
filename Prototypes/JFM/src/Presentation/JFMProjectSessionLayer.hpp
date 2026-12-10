#pragma once
#include "Core/Layer.hpp"
#include "Core/EventSystem/BusEventSystem/EventReceiver.hpp"
#include "Core/EventSystem/BusEventSystem/EventBus.hpp"
#include "Events/JFMEvents.hpp"
#include "Workspace/JFMWorkspaceStore.hpp"
#include "Presentation/Panels/WindowWorkspace.hpp"
#include <map>
#include <optional>
#include <set>

namespace SST::Prototypes::JFM {
    class JFMProjectSessionLayer final : public Layer, public EventReceiver {
        Ref<JFMWorkspaceStore> store;
        Ref<WindowWorkspace> windows;
        std::map<std::string, ProjectWindowSession> saving;
        std::optional<Path> opening;
        ProjectHandle openingProject = InvalidProjectHandle;
        bool waitingForData = false;
        bool waitingForPlot = false;
        std::set<ProjectHandle> sessionProjects; // projects whose .windows.json this layer loaded or wrote
        void Saved(const Path& path, ProjectHandle project) {
            const auto item = saving.find(path.Utf8());
            if (item == saving.end()) return;
            const auto result = windows->SaveProjectSession(path.Native(), item->second);
            saving.erase(item);
            if (result) sessionProjects.insert(project == InvalidProjectHandle ? store->GetActiveProjectHandle() : project);
            if (!result) {
                if (project == InvalidProjectHandle) project = store->GetActiveProjectHandle();
                store->MarkProjectUnsaved(project);
                store->SetStatusMessage(project, result.Error().userMessage + ": " + result.Error().technicalDetails);
            }
        }
    public:
        JFMProjectSessionLayer(Ref<JFMWorkspaceStore> store, Ref<WindowWorkspace> windows, Ref<EventBus> bus)
            : Layer("JFM project window session"), store(std::move(store)), windows(std::move(windows)) {
            AddSubscription(bus->Subscribe<ProjectSaveRequested>([this](const auto& e) { saving[e.path.Utf8()] = this->windows->CaptureProjectSession(); }));
            AddSubscription(bus->Subscribe<ProjectBundleSaveRequested>([this](const auto& e) { saving[e.path.Utf8()] = this->windows->CaptureProjectSession(); }));
            AddSubscription(bus->Subscribe<ProjectSaveCompleted>([this](const auto& e) { Saved(e.path, e.project); }, EventPriority::Low));
            AddSubscription(bus->Subscribe<ProjectBundleSaveCompleted>([this](const auto& e) { Saved(e.path, e.project); }, EventPriority::Low));
            AddSubscription(bus->Subscribe<ProjectSaveFailed>([this](const auto& e) { saving.erase(e.path.Utf8()); }));
            AddSubscription(bus->Subscribe<ProjectBundleSaveFailed>([this](const auto& e) { saving.erase(e.path.Utf8()); }));
            AddSubscription(bus->Subscribe<ProjectLoadCompleted>([this](const auto& e) { opening = e.path; openingProject = this->store->GetActiveProjectHandle(); waitingForData = true; waitingForPlot = false; }));
            AddSubscription(bus->Subscribe<ProjectBundleLoadCompleted>([this](const auto& e) { opening = e.path; openingProject = this->store->GetActiveProjectHandle(); waitingForData = waitingForPlot = false; }));
            AddSubscription(bus->Subscribe<ProjectDataMaterializationCompleted>([this](const auto& e) {
                if (e.project == openingProject) { waitingForData = false; waitingForPlot = !e.characteristics.empty(); }
            }));
            // The IO handler queues its default PlotRequested for the next EventBus pass.
            AddSubscription(bus->Subscribe<PlotRequested>([this](const auto& e) { if (e.project == openingProject) waitingForPlot = false; }));
        }
        void OnImGuiRender() override {
            BindActiveSession();
            if (!opening || waitingForData || waitingForPlot || store->GetActiveProjectHandle() != openingProject) return;
            const auto result = windows->LoadProjectSession(opening->Native()); opening.reset();
            if (!result) store->SetStatusMessage(result.Error().userMessage + ": " + result.Error().technicalDetails);
            else sessionProjects.insert(openingProject);
        }
        // OWN1210_50: window moves reach the active project's .windows.json live; a new, transient or other project
        // unbinds it, so no layout is ever written into a project that is not on screen.
        void BindActiveSession() {
            std::filesystem::path bound;
            const auto active = store->GetActiveProjectHandle();
            if (!opening && sessionProjects.contains(active))
                if (const auto path = store->GetProjectPath(active)) bound = path->Native();
            if (windows->BoundProjectSession() != bound) windows->BindProjectSession(bound);
        }
    };
}
