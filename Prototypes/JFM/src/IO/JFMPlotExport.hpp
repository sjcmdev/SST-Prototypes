#pragma once
#include "sst/plotlab/host/PlotExportJobs.hpp"
namespace SST::Prototypes::JFM {
using JFMPlotSize = SST::PlotSize;
Path JFMPlotExportDirectory();
void ConfigureJFMPlotServices(WeakRef<CommandRegistry>, WeakRef<JobSystem>);
Result<JobSnapshot> JFMPlotExportStatus(JobId);
Result<JobId> ExportJFMPlot(std::shared_ptr<const sst::plotlab::GraphSnapshot>, const std::string&, const std::string&, double, std::optional<JFMPlotSize> = {});
}
