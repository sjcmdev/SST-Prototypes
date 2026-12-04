#pragma once
#include "Core/Diagnostics/StructuredError.hpp"
#include "Domain/JFMTypes.hpp"

namespace SST::Prototypes::JFM {
inline constexpr const char* JFMCampaignGpuValidationKey="jfm_campaign_gpu_fp64_validation";
inline constexpr const char* JFMCampaignGpuValidationRecord="mrgcamp2/HZB8-N25000-C2-RNGv2/sha256:b9745c2978bfba83fb63109ce15991cb4dd253f48ff0e610ff21a09a1359b9c1";
std::string NewJFMCampaignId(const char* prefix);
std::string JFMCampaignUtcNow();
const std::string& JFMCampaignBuildIdentity();
const char* JFMRunStatusName(JFMRunStatus status);
bool JFMRunFinished(JFMRunStatus status);
std::string JFMCampaignCurrentUnit(const JFMCharacteristicRecord& curve);
// Exact typed comparison: noise also changes the point objective in the legacy engine.
bool JFMSamePointInput(const JFMRunInput& a, const JFMRunInput& b);
bool JFMSamePopulationInput(const JFMRunInput& a, const JFMRunInput& b);
Result<JFMCampaign> PlanJFMCampaign(JFMCampaignDefinition definition,
    const std::vector<JFMCharacteristicRecord>& curves);
}
