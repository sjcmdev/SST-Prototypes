#pragma once
#include "Analysis/JFMCampaign.hpp"
#include "Core/Commands/Command.hpp"
#include "Core/JobSystem/JobSystemTypes.hpp"
#include "Workspace/JFMWorkspaceStore.hpp"

namespace SST { class CommandRegistry; class JobSystem; }
namespace SST::Prototypes::JFM {
#ifdef SST_GUI_TESTS
// Test barrier at a real running chunk boundary, before taking the storage commit lock.
void SetJFMCampaignRunningTestHook(std::function<void(const JFMRunRecord&)> hook);
#endif
inline constexpr const char* JFMCampaignCommandId="jfm.campaign";
enum class JFMCampaignOperation { Preview, Create, Submit, Cancel, Resume, PurgeCache };
struct JFMCampaignRequest {
    JFMCampaignOperation operation=JFMCampaignOperation::Create;
    ProjectHandle project=InvalidProjectHandle;
    JFMCampaignDefinition definition;
    std::string campaignId;
    std::vector<std::string> cellIds, runIds;
};
struct JFMCampaignResponse {
    std::string campaignId;
    std::vector<std::string> runIds;
    Ref<const JFMCampaign> plan;
};
// GUI and Python execute this same Core command; no additional scheduler.
void RegisterJFMCampaignCommand(CommandRegistry& commands, Ref<JobSystem> jobs,
    Ref<JFMWorkspaceStore> store, Path pythonRoot, Path outputRoot);
Result<void> ResumeInterruptedJFMCampaignRuns(CommandRegistry& commands, Ref<JFMWorkspaceStore> store, ProjectHandle project);
// Project/bundle file edges. Paths in a saved manifest are relative to its root.
Result<void> SaveJFMCampaignFiles(JFMProject& project, const Path& root, const Path& sidecar);
Result<void> LoadJFMCampaignFiles(JFMProject& project, const Path& root);
// Read/verify one committed range; recovery never trusts filenames or cached RAM.
Result<JFMMonteCarloResult> ReadJFMCampaignChunk(const JFMChunkRecord& chunk);
Result<void> RecoverJFMCampaignHistory(JFMProject& project, const Path& outputRoot);
Result<void> RecoverJFMCampaignRun(JFMRunRecord& run);
Result<void> PurgeJFMCampaignCacheFiles(const JFMProject& project, const std::string& campaignId);
std::string JFMCampaignArtifactHash(const Path& file);
Result<Ref<const JFMMonteCarloResult>> ReadJFMCampaignSamples(const JFMRunRecord& run, const Path& artifact = {});
Result<void> SaveJFMCampaignRun(const JFMProject& project, const JFMRunRecord& run, const Path& directory);
}
