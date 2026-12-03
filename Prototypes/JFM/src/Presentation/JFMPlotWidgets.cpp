#include "Presentation/JFMPlotWidgets.hpp"
#include "IO/JFMPlotExport.hpp"
namespace SST::Prototypes::JFM {
namespace { WeakRef<JFMPlotDocument> rawPlot; ProjectHandle rawProject=InvalidProjectHandle; }
void SetJFMActiveRawPlot(const Ref<JFMPlotDocument>& doc,ProjectHandle project) { rawPlot=doc;rawProject=project; }
Ref<JFMPlotDocument> JFMActiveRawPlot(ProjectHandle project) {
    const auto doc=rawPlot.lock();return project==rawProject && doc==ActivePlotDocument()?doc:nullptr;
}
void JFMPlotExportControls(JFMPlotDocument& doc) { RenderPlotExportControls(doc,JFMPlotExportDirectory()); }
}
