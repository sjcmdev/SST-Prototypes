#pragma once
#include <imgui.h>
#include <vector>
namespace SST {
struct PlotStackView {
    float controlsHeight=0.f;
    bool horizontal=false;
    std::vector<float> weights;
    bool square=true;
    bool operator==(const PlotStackView&) const = default;
};
class PlotPaneStack {
    PlotStackView& view;
    bool& dirty;
    ImVec2 available;
    int index=0,count;
    float extent,controlsMaximum=0,controlsSize=0,fullHeight=0;
    bool controls;
    void BeginPlots();
    void BeginPane();
public:
    PlotPaneStack(PlotStackView& state,const char* id,int count,bool& dirty,float initialSplit=.5f,bool leadingControls=false);
    void Next();
    ~PlotPaneStack();
};
}
