#include "IO/JFMPlotExport.hpp"
namespace SST::Prototypes::JFM {
Path JFMPlotExportDirectory() { return PlotExportDirectory(); }
void ConfigureJFMPlotServices(WeakRef<CommandRegistry> c, WeakRef<JobSystem> j) { ConfigurePlotExportServices(c,j); }
Result<JobSnapshot> JFMPlotExportStatus(JobId id) { return PlotExportStatus(id); }
Result<JobId> ExportJFMPlot(std::shared_ptr<const sst::plotlab::GraphSnapshot> s, const std::string& p, const std::string& f, double dpi, std::optional<JFMPlotSize> z) { return ExportPlot(std::move(s),p,f,dpi,z); }
}
