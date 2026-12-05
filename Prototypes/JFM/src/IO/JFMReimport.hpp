#pragma once
#include "IO/JFMRefresh.hpp"
#include "IO/JFMPythonImportBridge.hpp"
#include "Core/Commands/Command.hpp"

namespace SST::Prototypes::JFM {
struct JFMReimportItem {
    CharacteristicId id = 0;
    JFMCharacteristicRecord imported;
    JFMSourceFingerprint sourceFingerprint{};
    sst::plotlab::ImportDiff diff;
};
struct JFMReimportPlan {
    ProjectHandle project = 0;
    std::uint64_t revision = 0;
    std::vector<JFMReimportItem> items;
    std::vector<std::string> errors;
};
struct JFMReimportCompleted final : BusEvent { Ref<const JFMReimportPlan> plan; };
class JFMReimportJob final : public IJob {
public:
    JFMReimportJob(Ref<EventBus> bus, ProjectHandle project, JFMProjectStateSnapshot snapshot,
        std::vector<CharacteristicId> ids, Path pythonRoot);
    std::string GetName() const override { return "Preview JFM re-import"; }
    std::string GetType() const override { return "jfm.reimport.preview"; }
    bool UsesPythonRuntime() const override { return false; }
    void Execute(JobContext&) override;
    Ref<const JFMReimportPlan> result;
private:
    Ref<EventBus> bus;
    ProjectHandle project;
    JFMProjectStateSnapshot snapshot;
    std::vector<CharacteristicId> ids;
    Path pythonRoot;
};
Unique<ICommand> CreateJFMReimportCommand(Ref<JFMWorkspaceStore>, Ref<const JFMReimportPlan>,
    bool replaceLocal = false, bool acceptGrid = false, bool asNew = false);
}
