#include "PlotLabDocument.hpp"
#include "PlotLabWorkspace.hpp"
#include <sst/plotlab/PlotEditing.hpp>
#include <sst/plotlab/edges/ViewJson.hpp>
#include "Core/ScientificRuntime/Python/PythonInterpreter.hpp"
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <limits>

using namespace SST;
using namespace SST::Prototypes::PlotLab;
extern PythonInterpreter& TestPython();
namespace {
class ReaderTest:public testing::Test {
protected:
    Ref<UndoStack> undo=CreateRef<UndoStack>();
    Document doc{CreateRef<CommandRegistry>(),undo,CreateRef<EventBus>()};
    pl::Project& p=*doc.project;
    pl::Id sheet=0,graph=0,layer=0,curve=0,x=0,y=0;
    std::vector<pl::Id> rows;
    void SetUp() override {
        doc.Execute(pl::importTable(p,p.root(),"Reader",pl::CsvImporter{}.read("X,Y\ns,V\n4,40\n3,30\n2,20\n1,10\n")));
        sheet=p.children(p.children(p.root()).front()).front();const auto columns=p.children(sheet);x=columns[0];y=columns[1];
        rows=std::get<pl::Worksheet>(p.object(sheet).data).rows;graph=doc.AddGraph(p.root(),sheet,x,y);
        layer=pl::activeLayer(p,graph);curve=p.children(layer).front();undo->Clear();
    }
    void Scale(plot::AxisScale scale) {auto object=p.object(layer);std::get<pl::Layer>(object.data).spec.x.scale=scale;doc.Execute(p.change("Axis",{object}));}
};
TEST_F(ReaderTest, PhysicalDeltaOnLinearLogReciprocalDescendingAndNoUndo) {
    for(auto scale:{plot::AxisScale::Linear,plot::AxisScale::Log10,plot::AxisScale::Reciprocal}) {
        Scale(scale);const auto depth=undo->GetUndoDepth(),revision=p.revision();
        doc.ReaderMode(layer,true,0,true);doc.ReaderPick(layer,curve,rows[0],0);doc.ReaderPick(layer,curve,rows[2],1);
        const auto r=doc.ReaderReadout(layer);
        ASSERT_EQ(r.first.status,pl::ReaderStatus::Ready);ASSERT_TRUE(r.deltaX);ASSERT_TRUE(r.deltaY);
        EXPECT_EQ(*r.deltaX,-2);EXPECT_EQ(*r.deltaY,-20);EXPECT_EQ(r.first.xUnits,"s");EXPECT_EQ(r.first.yUnits,"V");
        EXPECT_EQ(p.selection().rows,std::vector<pl::Id>{rows[2]});EXPECT_EQ(undo->GetUndoDepth(),depth);EXPECT_EQ(p.revision(),revision);
        doc.EndReader();EXPECT_FALSE(doc.graphViews.at(layer).reader.enabled);EXPECT_TRUE(doc.ReaderReadout(layer).deltaX);
    }
}
TEST_F(ReaderTest, HiddenMaskedFilteredGapsAndInvalidLogNeverProduceStaleDelta) {
    doc.ReaderPick(layer,curve,rows[0],0);doc.ReaderPick(layer,curve,rows[1],1);
    doc.graphViews.at(layer).visibility[std::to_string(curve)]=false;EXPECT_EQ(doc.ReaderReadout(layer).first.status,pl::ReaderStatus::Hidden);
    EXPECT_FALSE(doc.ReaderReadout(layer).deltaX);doc.graphViews.at(layer).visibility.clear();
    auto object=p.object(curve);std::get<pl::Plot>(object.data).visible=false;doc.Execute(p.change("Hide",{object}));EXPECT_EQ(doc.ReaderReadout(layer).first.status,pl::ReaderStatus::Hidden);ASSERT_TRUE(undo->Undo());
    doc.SetMasks(y,{true,false,false,false});EXPECT_EQ(doc.ReaderReadout(layer).first.status,pl::ReaderStatus::Masked);
    EXPECT_THROW(doc.ReaderPick(layer,curve,rows[0],1),std::invalid_argument);ASSERT_TRUE(undo->Undo());
    pl::DataRequest filter;filter.action=pl::DataAction::Filter;filter.worksheet=sheet;filter.filters={{x,pl::FilterKind::Range,1,3}};
    EXPECT_FALSE(doc.WorksheetCommand(filter).error);EXPECT_EQ(doc.ReaderReadout(layer).first.status,pl::ReaderStatus::Hidden);ASSERT_TRUE(undo->Undo());
    doc.SetValues(y,std::vector<double>{std::numeric_limits<double>::quiet_NaN(),30,20,10});EXPECT_EQ(doc.ReaderReadout(layer).first.status,pl::ReaderStatus::Gap);ASSERT_TRUE(undo->Undo());
    Scale(plot::AxisScale::Log10);doc.SetValues(x,std::vector<double>{0,3,2,1});EXPECT_EQ(doc.ReaderReadout(layer).first.status,pl::ReaderStatus::Domain);
    EXPECT_FALSE(doc.ReaderReadout(layer).deltaY);
}
TEST_F(ReaderTest, StableIdsSurviveRenameSortLayerReorderSaveReopenAndRemoval) {
    doc.ReaderMode(layer,true,1,true);doc.ReaderPick(layer,curve,rows[0],0);doc.ReaderPick(layer,curve,rows[2],1);
    doc.Rename(curve,"Renamed curve");
    const auto reordered=doc.AddSeries(graph,sheet,x,y);
    plot::PlotEdit place;place.kind=plot::PlotEditKind::Place;place.series={std::to_string(reordered)};place.beforeSeries=curve;doc.EditPlot(layer,place);
    EXPECT_EQ(p.children(layer).front(),reordered);EXPECT_EQ(doc.ReaderReadout(layer).first.curve,curve);
    pl::DataRequest sort;sort.action=pl::DataAction::Sort;sort.worksheet=sheet;sort.keys={{x,false}};
    EXPECT_FALSE(doc.WorksheetCommand(sort).error);
    const auto r=doc.ReaderReadout(layer);EXPECT_EQ(r.first.row,rows[0]);EXPECT_EQ(r.first.x,4);EXPECT_EQ(r.first.name,"Renamed curve");EXPECT_EQ(r.first.rowIndex,3u);
    const auto extra=doc.AddLayer(graph,"Second");const auto other=doc.AddSeries(graph,sheet,x,y);(void)other;
    EXPECT_EQ(std::get<pl::Layer>(p.object(extra).data).spec.background,std::get<pl::Layer>(p.object(layer).data).spec.background);
    // Both cursors belong to one graph and can refer to distinct layers.
    const auto extraCurve=p.children(extra).front();doc.ReaderPick(layer,extraCurve,rows[1],1);EXPECT_EQ(doc.ReaderReadout(layer).second.layer,extra);
    plot::PlotEdit order;order.kind=plot::PlotEditKind::ReorderLayer;order.targetLayer=layer;doc.EditPlot(extra,order);
    EXPECT_EQ(p.children(graph).front(),extra);EXPECT_EQ(doc.ReaderReadout(layer).first.curve,curve);
    const auto path=std::filesystem::temp_directory_path()/"plread1-roundtrip.plotlab";
    doc.Save(path);Document restored{CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),CreateRef<EventBus>()};restored.Open(path);
    const auto loaded=restored.ReaderReadout(layer);EXPECT_EQ(loaded.first.row,rows[0]);EXPECT_EQ(loaded.first.x,4);EXPECT_EQ(loaded.second.layer,extra);ASSERT_TRUE(loaded.deltaX);EXPECT_EQ(*loaded.deltaX,-1);
    EXPECT_EQ(restored.project->selection().rows,std::vector<pl::Id>{rows[1]});EXPECT_EQ(restored.undo->GetUndoDepth(),0u);
    doc.Delete(curve);EXPECT_EQ(doc.ReaderReadout(layer).first.status,pl::ReaderStatus::Missing);EXPECT_FALSE(doc.ReaderReadout(layer).deltaX);ASSERT_TRUE(undo->Undo());EXPECT_EQ(doc.ReaderReadout(layer).first.status,pl::ReaderStatus::Ready);
    const auto encoded=pl::encodeView(doc.graphViews.at(layer));EXPECT_EQ(pl::decodeView(encoded).reader,doc.graphViews.at(layer).reader);
    auto legacy=encoded;legacy.erase("reader");EXPECT_FALSE(pl::decodeView(legacy).reader.Points()[0]);
    auto invalid=encoded;invalid["reader"]["cursor"]=2;EXPECT_THROW(pl::decodeView(invalid),std::invalid_argument);
    invalid=encoded;invalid["reader"]["points"]=nlohmann::json::array();EXPECT_THROW(pl::decodeView(invalid),std::invalid_argument);
    invalid=encoded;invalid["reader"]["points"][0]["row"]=-1;EXPECT_THROW(pl::decodeView(invalid),std::invalid_argument);
}
TEST_F(ReaderTest, LinkedXRequiresKnownMatchingUnitsAndTransformsAcrossGraphs) {
    const auto otherGraph=doc.AddGraph(p.root(),sheet,x,y);const auto target=pl::activeLayer(p,otherGraph);
    EXPECT_TRUE(pl::readerAxesCompatible(p,curve,target));
    auto object=p.object(target);std::get<pl::Layer>(object.data).spec.x.scale=plot::AxisScale::Log10;doc.Execute(p.change("Log target",{object}));EXPECT_FALSE(pl::readerAxesCompatible(p,curve,target));
    Scale(plot::AxisScale::Log10);EXPECT_TRUE(pl::readerAxesCompatible(p,curve,target));
    const auto extra=doc.AddColumn(sheet);doc.SetValues(extra,std::vector<double>{4,3,2,1});
    pl::ColumnSettings settings;settings.column=extra;settings.units="ms";doc.WorksheetCommand(settings);
    const auto targetCurve=p.children(target).front();object=p.object(targetCurve);std::get<pl::Plot>(object.data).x=extra;doc.Execute(p.change("Different units",{object}));EXPECT_FALSE(pl::readerAxesCompatible(p,curve,target));
    settings.units="";doc.WorksheetCommand(settings);settings.column=x;doc.WorksheetCommand(settings);EXPECT_FALSE(pl::readerAxesCompatible(p,curve,target));
    object=p.object(targetCurve);std::get<pl::Plot>(object.data).x=x;doc.Execute(p.change("Same unknown source",{object}));EXPECT_TRUE(pl::readerAxesCompatible(p,curve,target));
    EXPECT_THROW(doc.ReaderMode(layer,true,2),std::invalid_argument);
    EXPECT_THROW(doc.ReaderPick(layer,targetCurve,rows[0],0),std::invalid_argument);
}
TEST_F(ReaderTest, DifferentYUnitsAllowOnlyPhysicalXDelta) {
    const auto extra=doc.AddColumn(sheet);doc.SetValues(extra,std::vector<double>{8,6,4,2});pl::ColumnSettings settings;settings.column=extra;settings.units="A";doc.WorksheetCommand(settings);
    const auto other=doc.AddSeries(graph,sheet,x,extra);doc.ReaderPick(layer,curve,rows[0],0);doc.ReaderPick(layer,other,rows[1],1);
    auto result=doc.ReaderReadout(layer);ASSERT_TRUE(result.deltaX);EXPECT_EQ(*result.deltaX,-1);EXPECT_FALSE(result.deltaY);
}
TEST_F(ReaderTest, DocumentUndoAndWindowRefreshKeepCurrentCursor) {
    auto document=Ref<Document>(&doc,[](Document*){});
    auto session=CreateRef<Session>(document,Ref<JobSystem>{},std::filesystem::path{});WorkspacePanel panel(session);
    doc.ReaderPick(layer,curve,rows[0],0);
    plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Style;edit.series={std::to_string(curve)};edit.style=p.series(curve).style;edit.style.lineWidthPt=3;
    session->plotEditors[layer].pending.push_back(edit);panel.ApplyPlotEdits(graph,layer);ASSERT_EQ(undo->GetUndoDepth(),1u);
    doc.ReaderPick(layer,curve,rows[2],0);ASSERT_TRUE(undo->Undo());EXPECT_EQ(doc.ReaderReadout(layer).first.row,rows[2]);
    ASSERT_TRUE(undo->Redo());EXPECT_EQ(doc.ReaderReadout(layer).first.row,rows[2]);session->RefreshWindows();EXPECT_EQ(doc.ReaderReadout(layer).first.row,rows[2]);
}
TEST_F(ReaderTest, PythonUsesTypedReadoutWithoutSerialization) {
#if DS_PYTHON_CAPI_AVAILABLE
    ASSERT_TRUE(TestPython().Start());InstallWorksheetPython(&doc);
    const auto gil=PythonInterpreter::AcquireRuntimeGil();
    const auto code=std::string("import sst_plotlab as p\nd=p.WorksheetSession(active=True)\nd.reader_mode(")+std::to_string(layer)+", True)\na=d.reader_pick("+std::to_string(layer)+","+std::to_string(curve)+","+std::to_string(rows[0])+")\nb=d.reader_pick("+std::to_string(layer)+","+std::to_string(curve)+","+std::to_string(rows[2])+",cursor=1)\nr=d.reader_readout("+std::to_string(layer)+")\nassert isinstance(r,p.ReaderReadout) and isinstance(a,p.ReaderPoint)\nassert a.status==p.ReaderStatus.Ready and (a.x,a.y,a.x_units,a.y_units)==(4,40,'s','V')\nassert (r.delta_x,r.delta_y)==(-2,-20)\nd.reader_end()\n";
    const auto result=PyRun_SimpleString(code.c_str());PythonInterpreter::ReleaseRuntimeGil(gil);EXPECT_EQ(result,0);
    EXPECT_EQ(doc.ReaderReadout(layer).first.x,4);EXPECT_EQ(undo->GetUndoDepth(),0u);
#else
    FAIL()<<"Embedded Python required";
#endif
}
}
