#pragma once
#include "Workflow.hpp"
#include "Core/Presentation/Panels/EditorWindow.hpp"
#include <sst/ui/Plot/Editor.hpp>
#include <implot.h>
namespace SST::ScapsLab {
class Panel final : public EditorWindow {
public:
    Panel(Workflow *workflow, int view, bool gallery=false);
    void RenderContent() override;
    bool IsDirty() const override {return view==0 && w->dirty;}
    Workflow *GetWorkflow() const {return w;}
private:
    Workflow *w;
    int view;
    bool absoluteLog=false, placed=false, gallery=false;
    char file[1024]{}, csvFile[1024]="scapslab-ac.csv";
    Json acRequest;
    struct AxesState {
        sst::ui::plot::PlotEditorState editor;
        sst::ui::plot::PlotViewState view;
        sst::ui::plot::PlotSpec spec;
        sst::ui::plot::PreviewMetrics metrics;
        std::optional<sst::ui::plot::Bounds> dataBounds, rightBounds;
        std::optional<std::array<double,2>> referenceBounds;
        sst::plotlab::Id layer=0;
        std::weak_ptr<sst::plotlab::Project> source;
        std::uint64_t dataRevision=0;
        bool dataChanged=false;
        std::vector<sst::ui::plot::SeriesEntryView> entries;
        std::vector<std::array<std::vector<double>,2>> referenceLines;
        std::map<sst::plotlab::Id,bool> secondarySeries;
    };
    std::map<std::string,AxesState> axes;
    AxesState* activeAxes=nullptr;
    void BeginAxes(const char* key,const char* x,const char* y,sst::ui::plot::AxisScale xs=sst::ui::plot::AxisScale::Linear,sst::ui::plot::AxisScale ys=sst::ui::plot::AxisScale::Linear);
    void EndAxes(const char* key);
    void PlotLine(const char* label,const double* x,const double* y,int count,const ImPlotSpec& style={});
    void PlotVerticalLines(const char* label,const double* positions,int count);
    void AC();
    bool Defects(Json &draft,bool interface);
    bool Structure(Json &draft);
    void Preview(bool interface);
    int selectedDefect=0;
    void Send(const Json &request);
    void Results();
    void Devices();
    void Compare();
    const char* drawingGraph="";
    bool BeginGraph(const char*,ImVec2);
    void ApplyGraphView();
    void EndGraph();
};
}

