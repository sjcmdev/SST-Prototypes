#pragma once
#include <implot.h>
#include <implot_internal.h>
namespace SST {
template<class T> void CapturePlotTicks(const ImPlotAxis& axis,T& out) {
    out.clear();
    for(int i=0;i<axis.Ticker.Ticks.Size;++i) {
        const auto& tick=axis.Ticker.Ticks[i];
        if(tick.PlotPos>=axis.Range.Min && tick.PlotPos<=axis.Range.Max)
            out.push_back({tick.PlotPos,tick.ShowLabel && tick.TextOffset>=0?axis.Ticker.GetText(i):"",tick.Major});
    }
}
}
