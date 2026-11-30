#pragma once
#include <sst/plotlab/GraphSnapshot.hpp>
#include "Core/JobSystem/JobSystemTypes.hpp"
#include "Core/Diagnostics/StructuredError.hpp"
#include "Core/Utils/Memory.hpp"
#include "Core/Utils/Path.hpp"
namespace SST { class CommandRegistry; class JobSystem; }
namespace SST
{
    Path PlotExportDirectory();
    void ConfigurePlotExportServices(WeakRef<CommandRegistry>, WeakRef<JobSystem>);
    struct PlotSize { double widthMm, heightMm; };
    Result<JobSnapshot> PlotExportStatus(JobId id);
    Result<JobId> ExportPlot(std::shared_ptr<const sst::plotlab::GraphSnapshot>, const std::string &path,
                               const std::string &format, double dpi, std::optional<PlotSize> size = {});
}
