#include "PlotWorkflow.hpp"
#include <gtest/gtest.h>
#include <sst/plotlab/PlotEditing.hpp>
#include <filesystem>
#include <nlohmann/json.hpp>
using namespace SST;
using namespace SST::Prototypes::PlotLab;
TEST(QuickFit, RangeUndoExactSaveAndReportsStayIndependent) {
    auto commands=CreateRef<CommandRegistry>();auto undo=CreateRef<UndoStack>();auto bus=CreateRef<EventBus>();auto jobs=CreateRef<JobSystem>(bus,2);
    Document doc{commands,undo,bus,jobs};auto& p=*doc.project;
    doc.Execute(pl::importTable(p,p.root(),"Line",pl::CsvImporter{}.read("X,Y\nV,A\n0,2\n1,5\n2,8\n3,11\n")));
    auto sheet=p.children(p.children(p.root()).front()).front();auto columns=p.children(sheet);
    auto graph=doc.AddGraph(p.root(),sheet,columns[0],columns[1]);auto layer=pl::activeLayer(p,graph),curve=p.children(layer).front();
    auto& w=doc.Workflow();pl::GraphRange r;r.id=p.reserveId();r.lower=0;r.upper=3;r.curves={curve};r.linearFit=pl::RangeLinearFit{};
    w.SetRange(layer,r);undo->Clear();doc.pythonHistory.clear();
    r.lower=.5;w.SetRange(layer,r,123,false);r.lower=1;w.SetRange(layer,r,123,true);
    EXPECT_EQ(undo->GetUndoDepth(),1);EXPECT_EQ(doc.pythonHistory.size(),1);
    ASSERT_TRUE(undo->Undo());EXPECT_DOUBLE_EQ(pl::graphRange(p,layer,r.id).lower,0);ASSERT_TRUE(undo->Redo());
    w.RunRange(layer,r.id,true);ASSERT_EQ(w.rangeAnalysis.Wait().stage,AnalysisStage::PreviewReady);ASSERT_EQ(w.PollRange().stage,AnalysisStage::Accepted);
    const auto accepted=w.rangeAnalysis.Status().outputWorksheets;ASSERT_FALSE(accepted.empty());
    std::map<pl::Id,std::vector<double>> saved;
    for(auto id:accepted)if(p.object(id).name=="Fit report")for(auto col:p.children(id))saved[col]=std::get<std::vector<double>>(std::get<pl::Column>(p.object(col).data).values);
    ASSERT_FALSE(saved.empty());const auto depth=undo->GetUndoDepth();
    r.lower=0;r.upper=2;w.SetRange(layer,r);w.RunRange(layer,r.id);w.rangeAnalysis.Wait();w.PollRange();
    EXPECT_EQ(undo->GetUndoDepth(),depth+1);
    for(const auto& [id,values]:saved)EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(p.object(id).data).values),values);
    w.OpenRangeAnalysis(layer,r.id,curve);EXPECT_EQ(w.panel.Recipe().settings.xTo,r.upper);EXPECT_EQ(w.panel.Recipe().graphCurve,curve);
    w.RunRange(layer,r.id,true);w.rangeAnalysis.Wait();w.PollRange();EXPECT_NE(w.rangeAnalysis.Status().outputWorksheets,accepted);
    for(const auto& [id,values]:saved)EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(p.object(id).data).values),values);
    auto object=p.object(curve);std::get<pl::Plot>(object.data).mask={0,1,0,0};doc.Execute(p.change("Mask curve",{object}));
    w.RunRange(layer,r.id);w.rangeAnalysis.Wait();w.PollRange();ASSERT_TRUE(w.rangePreview);EXPECT_EQ(w.rangePreview->items[0].result->skippedPoints,1);
    jobs->Shutdown(true);
}
