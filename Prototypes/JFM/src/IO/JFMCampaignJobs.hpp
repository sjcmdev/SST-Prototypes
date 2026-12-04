#pragma once
#include "Analysis/JFMCampaign.hpp"
#include "Core/Commands/Command.hpp"
#include "Core/JobSystem/JobSystemTypes.hpp"
#include "Workspace/JFMWorkspaceStore.hpp"

namespace SST { class CommandRegistry; class JobSystem; }
namespace SST::Prototypes::JFM {
inline constexpr const char* JFMCampaignCommandId="jfm.campaign";
enum class JFMCampaignOperation { Preview, Create, Submit, Cancel };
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
// Project/bundle file edges. Paths in a saved manifest are relative to its root.
Result<void> SaveJFMCampaignFiles(JFMProject& project, const Path& root, const Path& sidecar);
Result<void> LoadJFMCampaignFiles(JFMProject& project, const Path& root);
std::string JFMCampaignArtifactHash(const Path& file);
Result<Ref<const JFMMonteCarloResult>> ReadJFMCampaignSamples(const JFMRunRecord& run, const Path& artifact = {});
Result<void> SaveJFMCampaignRun(const JFMProject& project, const JFMRunRecord& run, const Path& directory);
}
