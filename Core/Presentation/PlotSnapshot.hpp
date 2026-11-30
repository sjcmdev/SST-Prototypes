#pragma once
#include <sst/plotlab/GraphSnapshot.hpp>
#include <array>
namespace SST {
// Extends the engine snapshot with the host's resolved screen layout, without depending on ImPlot.
struct PlotSnapshot:sst::plotlab::GraphSnapshot {
    struct Axis {
        bool enabled=false,vertical=false,opposite=false,log=false,inverted=false,grid=true;
        double min=0,max=1,datum=0;
        std::string label;
        std::vector<sst::ui::plot::PlotViewState::Tick> ticks;
    };
    struct Bar {double x=0,y=0,width=1;int xAxis=0,yAxis=3;std::array<float,4> colour{0,0,0,1};std::string label;};
    struct Annotation {double x=0,y=0;std::string text;};
    std::array<Axis,6> axes;
    std::vector<std::array<int,2>> seriesAxes;
    std::vector<bool> seriesDashed;
    std::vector<Bar> bars;
    std::vector<Annotation> annotations;
    std::array<double,4> plotRect{0,0,0,0},legendRect{0,0,0,0};
    std::string title;
};
}
