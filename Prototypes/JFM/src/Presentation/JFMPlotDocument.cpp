#include "Presentation/JFMPlotDocument.hpp"
#include "Core/PlotExport/PlotEditing.hpp"
#include "Presentation/JFMFitMonteCarloWidgets.hpp"
#include "Analysis/JFMMonteCarloStatistics.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <tuple>
#include <implot.h>
#include <implot_internal.h>
#include <cstdio>

namespace SST::Prototypes::JFM {
    namespace plot = sst::ui::plot;
    plot::Bounds PopulateJFMMonteCarloPlot(JFMPlotDocument &doc, const JFMMonteCarloScatterStatistics &statistics,
        const JFMMonteCarloScatterPlotOptions &options, const std::string &xLabel, const std::string &yLabel)
    {
        if (statistics.points.empty()) throw std::invalid_argument("No accepted Monte Carlo samples");
        std::array<std::vector<double>, 5> x, y;
        auto first = statistics.points.front();
        plot::Bounds bounds{first.x,first.x,first.y,first.y};
        for (const auto &point : statistics.points) {
            const auto group = std::min<std::size_t>(point.sigmaClass, 4);
            x[group].push_back(point.x); y[group].push_back(point.y);
            bounds.minX = std::min(bounds.minX, point.x); bounds.maxX = std::max(bounds.maxX, point.x);
            bounds.minY = std::min(bounds.minY, point.y); bounds.maxY = std::max(bounds.maxY, point.y);
        }
        doc.BeginFrame();
        const auto &labels = JFMSigmaLabels;
        for (int group = 4; group >= 0; --group) {
            plot::SeriesStyle style;
            style.color = style.markerFill = style.markerOutline = options.sigmaColors[group];
            style.marker = static_cast<plot::Marker>(1 + std::clamp(options.marker, 0, 5));
            style.markerSizePt = 0.75f;
            style.lineWidthPt = 0.35f;
            doc.SetSeries({labels[group], {x[group].data(), y[group].data(), x[group].size()},
                plot::SeriesKind::Scatter, style, options.showSigmaClasses[group] && !x[group].empty()});
        }
        plot::PlotSpec spec; spec.x.label = xLabel; spec.y.label = yLabel;
        spec.legend.outside = true;spec.padding=options.zoomOut;
        doc.EndFrame(spec);
        auto padded = [&](double lo, double hi) {
            // Physical values can be far below one ampere; never impose an absolute span.
            const double span = hi > lo ? hi-lo : (lo != 0 ? std::abs(lo)*0.1 : 1.0);
            const double padding = span * (hi > lo ? options.zoomOut : std::max(options.zoomOut, 0.5f));
            return std::pair{lo-padding, hi+padding};
        };
        const auto [minX, maxX] = padded(bounds.minX, bounds.maxX);
        const auto [minY, maxY] = padded(bounds.minY, bounds.maxY);
        return {minX, maxX, minY, maxY};
    }

}

