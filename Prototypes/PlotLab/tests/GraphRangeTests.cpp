#include "PlotWorkflow.hpp"
#include <gtest/gtest.h>
#include <sst/plotlab/PlotEditing.hpp>
#include <filesystem>
#include <fstream>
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
    std::map<pl::Id,pl::Values> saved;
    for(auto id:accepted)if(p.object(id).name=="Fit report")for(auto col:p.children(id))saved[col]=std::get<pl::Column>(p.object(col).data).values();
    ASSERT_FALSE(saved.empty());const auto depth=undo->GetUndoDepth();
    r.lower=0;r.upper=2;w.SetRange(layer,r);w.RunRange(layer,r.id);w.rangeAnalysis.Wait();w.PollRange();
    EXPECT_EQ(undo->GetUndoDepth(),depth+1);
    for(const auto& [id,values]:saved)EXPECT_EQ(std::get<pl::Column>(p.object(id).data).values(),values);
    w.OpenRangeAnalysis(layer,r.id,curve);EXPECT_EQ(w.panel.Recipe().settings.xTo,r.upper);EXPECT_EQ(w.panel.Recipe().graphCurve,curve);
    w.RunRange(layer,r.id,true);w.rangeAnalysis.Wait();w.PollRange();EXPECT_NE(w.rangeAnalysis.Status().outputWorksheets,accepted);
    for(const auto& [id,values]:saved)EXPECT_EQ(std::get<pl::Column>(p.object(id).data).values(),values);
    auto object=p.object(curve);std::get<pl::Plot>(object.data).mask={0,1,0,0};doc.Execute(p.change("Mask curve",{object}));
    w.RunRange(layer,r.id);w.rangeAnalysis.Wait();w.PollRange();ASSERT_TRUE(w.rangePreview);EXPECT_EQ(w.rangePreview->items[0].result->skippedPoints,1);
    jobs->Shutdown(true);
}
TEST(QuickFit, NewFunctionsTableAndRangePersistence) {
    auto commands=CreateRef<CommandRegistry>();auto undo=CreateRef<UndoStack>();auto bus=CreateRef<EventBus>();auto jobs=CreateRef<JobSystem>(bus,2);
    Document doc{commands,undo,bus,jobs};auto& p=*doc.project;
    doc.Execute(pl::importTable(p,p.root(),"Quadratic",pl::CsvImporter{}.read("X,Y\ns,V\n0,1\n1,4\n2,9\n3,16\n4,25\n")));
    const auto sheet=p.children(p.children(p.root()).front()).front();const auto columns=p.children(sheet);const auto graph=doc.AddGraph(p.root(),sheet,columns[0],columns[1]);const auto layer=pl::activeLayer(p,graph),curve=p.children(layer).front();
    pl::GraphRange r;r.id=p.reserveId();r.lower=0;r.upper=4;r.curves={curve};r.linearFit=pl::RangeLinearFit{};auto& fit=*r.linearFit;fit.operation=pl::ScientificOperation::PolynomialFit;fit.findXAtY=9;fit.findYAtX=3;
    fit.parameters=pl::defaultAnalysisParameters(pl::AnalysisSettings{.operation=pl::ScientificOperation::PolynomialFit},"s","V");fit.parameters[0].start=1;fit.parameters[0].fixed=true;
    auto& w=doc.Workflow();w.SetRange(layer,r);w.RunRange(layer,r.id,true);w.rangeAnalysis.Wait();ASSERT_EQ(w.PollRange().stage,AnalysisStage::Accepted);
    ASSERT_EQ(w.rangeAnalysis.Status().outputWorksheets.size(),1);const auto report=w.rangeAnalysis.Status().outputWorksheets[0];EXPECT_EQ(std::get<pl::Worksheet>(p.object(report).data).rows.size(),1);
    const auto& result=*w.rangeAnalysis.Status().accepted->items[0].result;ASSERT_TRUE(result.foundX.value);ASSERT_TRUE(result.foundY.value);EXPECT_NEAR(*result.foundX.value,2,1e-5);EXPECT_NEAR(*result.foundY.value,16,1e-5);EXPECT_DOUBLE_EQ(result.parameters[0],1);
    w.OpenRangeAnalysis(layer,r.id,curve);EXPECT_EQ(w.panel.Recipe().settings.operation,fit.operation);EXPECT_EQ(w.panel.Recipe().settings.findXAtY,9);
    const auto directory=std::filesystem::temp_directory_path()/"plgad3-roundtrip";std::filesystem::create_directories(directory);const auto file=directory/"range.plotlab";
    p.save(file);auto restored=pl::Project::load(file);EXPECT_EQ(pl::graphRange(restored,layer,r.id),r);
    auto recipe=w.panel.Recipe();doc.workflowState.recipe=recipe;SaveWorkflowState(file,doc.workflowState);EXPECT_EQ(LoadWorkflowState(file).recipe,recipe);
    // A real pre-plgad3 range contains only the three captured-axis fields.
    std::ifstream input(file);nlohmann::json legacy;input>>legacy;input.close();
    std::function<void(nlohmann::json&)> strip=[&](auto& node){if(node.is_object() && node.contains("linear_fit")){auto& fit=node["linear_fit"];fit={{"axis_scale",fit["axis_scale"]},{"log_x",fit["log_x"]},{"log_y",fit["log_y"]}};}if(node.is_structured())for(auto& child:node)strip(child);};strip(legacy);
    const auto legacyFile=directory/"legacy.plotlab";{std::ofstream output(legacyFile);output<<legacy;}
    auto old=pl::Project::load(legacyFile);const auto& oldFit=*pl::graphRange(old,layer,r.id).linearFit;EXPECT_FALSE(oldFit.combinedReport);EXPECT_EQ(oldFit.operation,pl::ScientificOperation::LinearFit);EXPECT_TRUE(oldFit.parameters.empty());
    jobs->Shutdown(true);
}
