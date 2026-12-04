#pragma once
#include "Core/Diagnostics/StructuredError.hpp"
#include "Domain/JFMTypes.hpp"

namespace SST::Prototypes::JFM {
inline constexpr const char* JFMCampaignGpuValidationKey="jfm_campaign_gpu_fp64_validation";
inline constexpr const char* JFMCampaignGpuValidationRecord="jfmgpu1b/HZB16-N25000-RNGv2/sha256:b021e89676af206fcd8a610171acdd0fb3f7e1ad533db00f9a1d3dce2978ce45";
std::string NewJFMCampaignId(const char* prefix);
std::string JFMCampaignUtcNow();
const std::string& JFMCampaignBuildIdentity();
const char* JFMRunStatusName(JFMRunStatus status);
bool JFMRunFinished(JFMRunStatus status);
std::string JFMCampaignCurrentUnit(const JFMCharacteristicRecord& curve);
// Exact typed comparison: noise also changes the point objective in the legacy engine.
bool JFMSamePointInput(const JFMRunInput& a, const JFMRunInput& b);
Result<JFMCampaign> PlanJFMCampaign(JFMCampaignDefinition definition,
    const std::vector<JFMCharacteristicRecord>& curves);
}
