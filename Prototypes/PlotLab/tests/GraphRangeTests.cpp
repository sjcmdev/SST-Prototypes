#include "PlotWorkflow.hpp"
#include <gtest/gtest.h>
#include <sst/plotlab/PlotEditing.hpp>
#include <filesystem>
#include <map>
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
    w.RunRange(layer,r.id,true);ASSERT_EQ(w.RangeAnalysis().Wait().stage,AnalysisStage::PreviewReady);ASSERT_EQ(w.PollRange().stage,AnalysisStage::Accepted);
    const auto accepted=w.RangeAnalysis().Status().outputWorksheets;ASSERT_FALSE(accepted.empty());
    std::map<pl::Id,pl::Values> saved;
    for(auto id:accepted)if(p.object(id).name=="Fit report")for(auto col:p.children(id))saved[col]=std::get<pl::Column>(p.object(col).data).values();
    ASSERT_FALSE(saved.empty());const auto depth=undo->GetUndoDepth();
    r.lower=0;r.upper=2;w.SetRange(layer,r);w.RunRange(layer,r.id);w.RangeAnalysis().Wait();w.PollRange();
    EXPECT_EQ(undo->GetUndoDepth(),depth+1);
    for(const auto& [id,values]:saved)EXPECT_EQ(std::get<pl::Column>(p.object(id).data).values(),values);
    w.OpenRangeAnalysis(layer,r.id,curve);EXPECT_EQ(w.panel.Recipe().settings.xTo,r.upper);EXPECT_EQ(w.panel.Recipe().graphCurve,curve);
    w.RunRange(layer,r.id,true);w.RangeAnalysis().Wait();w.PollRange();EXPECT_NE(w.RangeAnalysis().Status().outputWorksheets,accepted);
    for(const auto& [id,values]:saved)EXPECT_EQ(std::get<pl::Column>(p.object(id).data).values(),values);
    auto object=p.object(curve);std::get<pl::Plot>(object.data).mask={0,1,0,0};doc.Execute(p.change("Mask curve",{object}));
    w.RunRange(layer,r.id);w.RangeAnalysis().Wait();w.PollRange();ASSERT_TRUE(w.RangePreview());EXPECT_EQ(w.RangePreview()->items[0].result->skippedPoints,1);
    jobs->Shutdown(true);
}
TEST(QuickFit, NewFunctionsTableAndRangePersistence) {
    auto commands=CreateRef<CommandRegistry>();auto undo=CreateRef<UndoStack>();auto bus=CreateRef<EventBus>();auto jobs=CreateRef<JobSystem>(bus,2);
    Document doc{commands,undo,bus,jobs};auto& p=*doc.project;
    doc.Execute(pl::importTable(p,p.root(),"Quadratic",pl::CsvImporter{}.read("X,Y\ns,V\n0,1\n1,4\n2,9\n3,16\n4,25\n")));
    const auto sheet=p.children(p.children(p.root()).front()).front();const auto columns=p.children(sheet);const auto graph=doc.AddGraph(p.root(),sheet,columns[0],columns[1]);const auto layer=pl::activeLayer(p,graph),curve=p.children(layer).front();
    pl::GraphRange r;r.id=p.reserveId();r.lower=0;r.upper=4;r.curves={curve};r.linearFit=pl::RangeLinearFit{};auto& fit=*r.linearFit;fit.operation=pl::ScientificOperation::PolynomialFit;fit.findXAtY=9;fit.findYAtX=3;
    fit.parameters=pl::defaultAnalysisParameters(pl::AnalysisSettings{.operation=pl::ScientificOperation::PolynomialFit},"s","V");fit.parameters[0].start=1;fit.parameters[0].fixed=true;
    auto& w=doc.Workflow();w.SetRange(layer,r);w.RunRange(layer,r.id,true);w.RangeAnalysis().Wait();ASSERT_EQ(w.PollRange().stage,AnalysisStage::Accepted);
    ASSERT_EQ(w.RangeAnalysis().Status().outputWorksheets.size(),1);const auto report=w.RangeAnalysis().Status().outputWorksheets[0];EXPECT_EQ(std::get<pl::Worksheet>(p.object(report).data).rows.size(),1);
    const auto& result=*w.RangeAnalysis().Status().accepted->items[0].result;ASSERT_TRUE(result.foundX.value);ASSERT_TRUE(result.foundY.value);EXPECT_NEAR(*result.foundX.value,2,1e-5);EXPECT_NEAR(*result.foundY.value,16,1e-5);EXPECT_DOUBLE_EQ(result.parameters[0],1);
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
TEST(Gadgets, TwoFitGadgetsOnOneLayerKeepTheirOwnRunStateAndPersist) {
    // Owner 12-10 #40: several Fit gadgets per layer; each has its own job controller and preview, a save of one leaves the other.
    auto commands=CreateRef<CommandRegistry>();auto undo=CreateRef<UndoStack>();auto bus=CreateRef<EventBus>();auto jobs=CreateRef<JobSystem>(bus,2);
    Document doc{commands,undo,bus,jobs};auto& p=*doc.project;
    doc.Execute(pl::importTable(p,p.root(),"Kink",pl::CsvImporter{}.read("X,Y\ns,V\n0,0\n1,1\n2,2\n3,5\n4,8\n5,11\n")));
    const auto sheet=p.children(p.children(p.root()).front()).front();const auto columns=p.children(sheet);
    const auto graph=doc.AddGraph(p.root(),sheet,columns[0],columns[1]);const auto layer=pl::activeLayer(p,graph),curve=p.children(layer).front();
    auto& w=doc.Workflow();
    pl::GraphRange a;a.id=p.reserveId();a.name="Fit A #1";a.lower=0;a.upper=2;a.curves={curve};a.linearFit=pl::RangeLinearFit{};
    pl::GraphRange b=a;b.id=p.reserveId();b.name="Fit A #2";b.lower=2;b.upper=5;
    w.SetRange(layer,a);w.SetRange(layer,b);
    w.RunRange(layer,a.id);w.RunRange(layer,b.id);
    w.RangeAnalysis(a.id).Wait();w.RangeAnalysis(b.id).Wait();w.PollRange();
    ASSERT_TRUE(w.RangePreview(a.id));ASSERT_TRUE(w.RangePreview(b.id));
    EXPECT_NEAR(w.RangePreview(a.id)->items[0].result->parameters[1],1,1e-10);   // slope of the first segment
    EXPECT_NEAR(w.RangePreview(b.id)->items[0].result->parameters[1],3,1e-10);   // slope of the second segment
    EXPECT_EQ(w.rangeId,b.id);EXPECT_EQ(w.RangePreview()->items[0].result->parameters[1],w.RangePreview(b.id)->items[0].result->parameters[1]);
    w.RunRange(layer,a.id,true);w.RangeAnalysis(a.id).Wait();w.PollRange();
    EXPECT_EQ(w.RangeAnalysis(a.id).Status().stage,AnalysisStage::Accepted);
    EXPECT_NEAR(w.RangePreview(b.id)->items[0].result->parameters[1],3,1e-10);            // B keeps its own result (stale after A's report)
    w.RunRange(layer,b.id,false,false);w.RangeAnalysis(b.id).Wait();w.PollRange();          // quiet refresh of B, the inspector stays on A
    EXPECT_EQ(w.rangeId,a.id);EXPECT_EQ(w.RangeAnalysis(b.id).Status().stage,AnalysisStage::PreviewReady);
    EXPECT_EQ(w.RangeAnalysis(a.id).Status().stage,AnalysisStage::Accepted);
    std::map<pl::Id,pl::Values> saved;                                                         // [Save result] is a snapshot: a later drag of A leaves it
    for(auto report:w.RangeAnalysis(a.id).Status().outputWorksheets)for(auto column:p.children(report))if(std::holds_alternative<pl::Column>(p.object(column).data))saved[column]=std::get<pl::Column>(p.object(column).data).values();
    ASSERT_FALSE(saved.empty());
    auto moved=a;moved.upper=4;w.SetRange(layer,moved);w.RunRange(layer,a.id);w.RangeAnalysis(a.id).Wait();w.PollRange();
    EXPECT_NEAR(w.RangePreview(a.id)->items[0].result->parameters[1],2,1e-10);                  // the live result follows the drag (x 0..4)
    for(const auto& [column,values]:saved)EXPECT_TRUE(std::get<pl::Column>(p.object(column).data).values()==values) << p.object(column).name;
    w.SetRange(layer,a);
    const auto directory=std::filesystem::temp_directory_path()/"plgad6-gadgets";std::filesystem::create_directories(directory);const auto file=directory/"gadgets.plotlab";
    p.save(file);auto restored=pl::Project::load(file);
    EXPECT_EQ(pl::graphRange(restored,layer,a.id),a);EXPECT_EQ(pl::graphRange(restored,layer,b.id),b);
    std::filesystem::remove_all(directory);jobs->Shutdown(true);
}
