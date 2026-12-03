#pragma once
#include "Core/EventSystem/BusEventSystem/EventBus.hpp"
#include "Core/JobSystem/JobSystemTypes.hpp"
#include "Workspace/JFMWorkspaceStore.hpp"
#include <chrono>
#include <filesystem>

namespace SST::Prototypes::JFM {
using JFMSourceFingerprint = std::array<std::uint64_t, 3>;
JFMSourceFingerprint ReadJFMSourceFingerprint(const Path& path);
struct RefreshRequested final : BusEvent {
    ProjectHandle project = InvalidProjectHandle;
    std::vector<CharacteristicId> ids;
    bool force = false;
};
struct RefreshCompleted final : BusEvent {
    ProjectHandle project = InvalidProjectHandle;
    std::uint64_t revision = 0;
    Ref<JFMProjectStateSnapshot> snapshot;
    std::vector<std::string> warnings;
    std::size_t refreshed = 0, skipped = 0;
};
class JFMRefreshJob final : public IJob {
public:
    JFMRefreshJob(Ref<EventBus> bus, ProjectHandle project, JFMProjectStateSnapshot snapshot,
        std::vector<CharacteristicId> ids, bool force, Path pythonRoot);
    std::string GetName() const override { return "Refresh JFM characteristics"; }
    std::string GetType() const override { return "jfm.refresh"; }
    bool UsesPythonRuntime() const override { return false; }
    void Execute(JobContext& context) override;
private:
    Ref<EventBus> m_Bus;
    ProjectHandle m_Project;
    JFMProjectStateSnapshot m_Snapshot;
    std::vector<CharacteristicId> m_Ids;
    bool m_Force;
    Path m_PythonRoot;
};
// Stat-only polling; hashing and import run in the background job after stability.
struct JFMFileDebounce {
    using Clock = std::chrono::steady_clock;
    std::optional<std::pair<std::uintmax_t, std::filesystem::file_time_type>> observed;
    Clock::time_point changedAt{};
    bool pending = false;
    bool Poll(const Path& path, Clock::time_point now);
};
}
