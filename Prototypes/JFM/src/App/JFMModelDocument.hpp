#pragma once
#include "Analysis/JFMModelFormula.hpp"
#include "Analysis/JFMModelNodes.hpp"
#include "IO/JFMRuntimeJobs.hpp"
#include "Workspace/JFMWorkspaceStore.hpp"
#include "Core/Layer.hpp"
#include <map>

namespace SST::Prototypes::JFM {
struct JFMModelPreview {
    std::shared_ptr<const JFMRuntimeRevision> revision;
    CharacteristicId characteristic = InvalidCharacteristicId;
    std::vector<double> voltage, current;
    std::string runId;
    bool coarse = false;
};
struct JFMModelCompilation {
    std::shared_ptr<const JFMRuntimeRevision> revision;
    std::shared_ptr<const JFMModelPreview> preview;
    std::optional<JFMModelDiagnostic> diagnostic;
    std::optional<std::string> formulaText;
    double compileMs = 0;
    std::uint64_t semanticHash = 0;
    std::thread::id worker;
};
class JFMModelCompileSlot {
    mutable std::mutex mutex;
    std::uint64_t generation = 0;
    std::shared_ptr<const JFMModelCompilation> result;
public:
    std::uint64_t Invalidate();
    void Publish(std::uint64_t, std::shared_ptr<const JFMModelCompilation>);
    std::shared_ptr<const JFMModelCompilation> Snapshot() const;
};
struct JFMModelSession {
    std::optional<JFMModelDraft> draft;
    std::uint64_t projectRevision = 0;
    std::uint64_t observedRevision = 0;
    std::shared_ptr<const JFMRuntimeRevision> valid;
    std::shared_ptr<const JFMModelPreview> preview, reference;
    std::shared_ptr<JFMModelCompileSlot> compile = std::make_shared<JFMModelCompileSlot>();
    std::shared_ptr<JFMRuntimeSlot> run = std::make_shared<JFMRuntimeSlot>();
    std::shared_ptr<const JFMModelCompilation> completion;
    std::shared_ptr<const JFMRuntimeResult> result;
    std::shared_ptr<const JFMRuntimeRevision> runRevision;
    Ref<const JFMCharacteristicData> data;
    CharacteristicId characteristic = InvalidCharacteristicId;
    double temperatureK = 300;
    JobId compileJob = 0, runJob = 0;
    std::string viewedRun, status;
    std::optional<JFMModelDiagnostic> nodeDiagnostic;
    bool compiling = false;
    bool runBusy = false;
    bool gesture = false;
    bool refineAfterCompile = false;
};
struct JFMModelEdit {
    ProjectHandle project = InvalidProjectHandle;
    std::optional<JFMModelDraft> draft;
    std::uint64_t gesture = 0;
};
// Shared by both authoring views. Tick also runs while their panels are hidden.
class JFMUserSettingsStore;
class JFMModelDocuments final {
    Ref<JFMWorkspaceStore> store;
    Ref<JobSystem> jobs;
    Ref<CommandRegistry> commands;
    Ref<JFMUserSettingsStore> settings;
    std::map<ProjectHandle, JFMModelSession> sessions;
    std::uint64_t nextGesture = 0;
    void Schedule(ProjectHandle, JFMModelSession&, bool compile);
public:
    JFMModelDocuments(Ref<JFMWorkspaceStore>, Ref<JobSystem>, Ref<CommandRegistry>, Ref<JFMUserSettingsStore> = {});
    ~JFMModelDocuments();
    void OnUpdate(float);
    JFMModelSession& Session(ProjectHandle);
    std::uint64_t NextGesture() { return ++nextGesture; }
    Result<void> Edit(JFMModelEdit);
    Result<void> EditNode(ProjectHandle, const JFMNodeEdit&, std::uint64_t gesture);
    Result<void> Run(ProjectHandle, bool monteCarlo);
    void Cancel(ProjectHandle);
    void ViewRun(ProjectHandle, const std::string&);
    void BackToLive(ProjectHandle);
    void RefinePreview(ProjectHandle);
};
}
