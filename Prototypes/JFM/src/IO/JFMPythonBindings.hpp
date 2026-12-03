#pragma once
#include <nlohmann/json.hpp>
#include <memory>
#include "IO/JFMPlotExport.hpp"
#include <filesystem>
namespace SST { struct PlotExportRequest; }
namespace sst::plotlab { struct GraphSnapshot; }

namespace SST::Prototypes::JFM
{
    class JFMWorkspaceStore;
    // JSON adapters are private to the Python boundary and its contract tests.
    nlohmann::json RunJFMFitRequest(const nlohmann::json &request);
    nlohmann::json RunJFMCampaignRequest(const nlohmann::json &request);
    void ConfigureJFMCampaignServices(Ref<JFMWorkspaceStore> store, Path pythonRoot, Path outputRoot);

	bool RegisterJFMPythonBindings();
} // namespace SST::Prototypes::JFM
