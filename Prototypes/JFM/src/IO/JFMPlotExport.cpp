#include "IO/JFMPlotExport.hpp"
namespace SST::Prototypes::JFM {
Path JFMPlotExportDirectory() { return PlotExportDirectory(); }
void ConfigureJFMPlotServices(WeakRef<CommandRegistry> c, WeakRef<JobSystem> j) { ConfigurePlotExportServices(c,j); }
Result<JobSnapshot> JFMPlotExportStatus(JobId id) {
    auto result=PlotExportStatus(id);
    if (!result) { auto error=result.Error();error.code="jfm.plot.validation";return error; }
    return result;
}
Result<JobId> ExportJFMPlot(std::shared_ptr<const sst::plotlab::GraphSnapshot> s, const std::string& p, const std::string& f, double dpi, std::optional<JFMPlotSize> z) {
    auto result=ExportPlot(std::move(s),p,f,dpi,z);
    if (!result) { auto error=result.Error();error.code=error.category==ErrorCategory::Validation?"jfm.plot.validation":"jfm.plot.export_failed";return error; }
    return result;
}
}
