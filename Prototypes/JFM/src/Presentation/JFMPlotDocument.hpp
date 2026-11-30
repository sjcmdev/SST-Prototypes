#pragma once
#include "Core/PlotExport/PlotDocument.hpp"
namespace SST::Prototypes::JFM {
    using JFMPlotDocument = SST::PlotDocument;
    struct JFMMonteCarloScatterStatistics;
    struct JFMMonteCarloScatterPlotOptions;
    sst::ui::plot::Bounds PopulateJFMMonteCarloPlot(JFMPlotDocument &,
        const JFMMonteCarloScatterStatistics &, const JFMMonteCarloScatterPlotOptions &,
        const std::string &xLabel, const std::string &yLabel);
}
