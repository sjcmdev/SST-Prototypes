#pragma once
#include "Core/Diagnostics/StructuredError.hpp"
#include "Domain/JFMTypes.hpp"

namespace SST::Prototypes::JFM {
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
