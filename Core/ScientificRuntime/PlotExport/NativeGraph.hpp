#pragma once
#include "GraphExportUi.hpp"
#include <map>

namespace SST {
struct NativeGraphState {
    sst::ui::plot::Bounds ranges{0,1,0,1};
    int flags=0,xFlags=0,yFlags=0,xScale=0,yScale=0,legendFlags=0,legendLocation=0;
    std::map<std::string,bool> visibility;
    bool saved=false,restored=false,applyVisibility=false;
};
// Native ImPlot hosts keep their domain rendering, menus and typed session state.
void RestoreNativeGraph(const char*,NativeGraphState&);
// After domain axis setup and before submitting data; update scales when domain controls change.
void ApplyNativeGraphState(NativeGraphState&);
using NativeSnapshotSource=std::function<std::shared_ptr<sst::plotlab::GraphSnapshot>(std::array<double,2>)>;
// Called only while materializing an explicit publication export.
void AppendNativeSeries(sst::plotlab::GraphSnapshot&, const sst::ui::plot::SeriesEntryView&, bool absoluteY = false);
void NativeGraphContext(const char*,NativeGraphState&,GraphExportSource,NativeSnapshotSource,std::function<void()> changed={});
sst::ui::plot::ExportOptions DefaultGraphExportSettings();
}
