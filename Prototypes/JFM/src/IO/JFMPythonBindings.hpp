#pragma once
#include <nlohmann/json.hpp>
#include <memory>
#include "IO/JFMPlotExport.hpp"
#include "IO/JFMCampaignJobs.hpp"
#include <filesystem>
#include "Domain/JFMTypes.hpp"
#include "App/JFMUserSettings.hpp"
#include "Core/Diagnostics/StructuredError.hpp"
namespace SST { struct PlotExportRequest; }
namespace sst::plotlab { struct GraphSnapshot; }

namespace SST::Prototypes::JFM
{
    class JFMWorkspaceStore;
    struct JFMHeadlessFitResult {
        JFMFitState fit;
        JFMMonteCarloState monteCarlo;
        Ref<const JFMMonteCarloResult> samples;
        ProjectHandle project = InvalidProjectHandle;
        CharacteristicId characteristic = InvalidCharacteristicId;
        JobId job = 0, exportJob = 0;
        bool exportOk = true;
        std::optional<StructuredError> error, saveError, exportError;
    };
    Result<JFMHeadlessFitResult> RunJFMTypedFit(JFMCharacteristicRecord record, const JFMFitMonteCarloSettings& settings,
        const Path& outputDirectory = {}, const Path& exportDirectory = {});
    // Explicit legacy/interchange codecs; embedded Python calls the typed functions directly.
    Result<JFMCampaignResponse> RunJFMTypedCampaign(JFMCampaignRequest request);
    nlohmann::json RunJFMFitRequest(const nlohmann::json &request);
    nlohmann::json RunJFMCampaignRequest(const nlohmann::json &request);
    void ConfigureJFMCampaignServices(Ref<JFMWorkspaceStore> store, Path pythonRoot, Path outputRoot);

	bool RegisterJFMPythonBindings();
} // namespace SST::Prototypes::JFM
