#include "Presentation/JFMPlotWidgets.hpp"
#include "sst/plotlab/host/ImPlotCapture.hpp"
#include "IO/JFMPlotExport.hpp"
namespace SST::Prototypes::JFM {
void JFMPlotExportControls(JFMPlotDocument& doc) { RenderPlotExportControls(doc,JFMPlotExportDirectory()); }
}
