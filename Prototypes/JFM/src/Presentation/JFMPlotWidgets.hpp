#pragma once
#include "Presentation/JFMPlotDocument.hpp"
#include <sst/plotlab/host/PlotWidgets.hpp>
#include "Events/JFMEvents.hpp"
namespace SST::Prototypes::JFM {
void JFMPlotExportControls(JFMPlotDocument&);
void SetJFMActiveRawPlot(const Ref<JFMPlotDocument>&, ProjectHandle);
Ref<JFMPlotDocument> JFMActiveRawPlot(ProjectHandle);
struct JFMPlotOverlayRequested final : BusEvent {
    ProjectHandle project = InvalidProjectHandle;
    WeakRef<JFMPlotDocument> target;
    std::vector<JFMPlotCurveGroupRequest> groups;
};
}
