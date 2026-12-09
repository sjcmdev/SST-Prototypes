#include "PlotPythonHistory.hpp"
#include "Core/ScientificRuntime/Python/PythonInterpreter.hpp"
#include <sst/plotlab/PlotEditing.hpp>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

using namespace SST;
using namespace SST::Prototypes::PlotLab;
extern PythonInterpreter& TestPython();
namespace {
auto Content(const pl::Project& p) {
    // Independent persisted document oracle; revision counters are monotonic across Undo.
    auto objects=nlohmann::json::parse(p.toJson()).at("objects");
    for(auto& object:objects)object.erase("revision");
    return objects;
}
}

TEST(PlotPythonParity, EveryDocumentPlotEditReplaysItsStateAndUndo) {
    ASSERT_TRUE(TestPython().Start());
    using K=plot::PlotEditKind;
    for(std::size_t n=0;n<PlotPythonOperations.size();++n) {
        const auto& entry=PlotPythonOperations[n];SCOPED_TRACE(entry.operation);
        if(*entry.uiOnly)continue;
        auto commands=CreateRef<CommandRegistry>();auto undo=CreateRef<UndoStack>();auto bus=CreateRef<EventBus>();
        Document doc(commands,undo,bus);
        doc.Execute(pl::importTable(*doc.project,doc.project->root(),"Book",pl::CsvImporter{}.read("X,Y\n1,2\n2,4\n3,6\n")));
        const auto book=doc.project->children(doc.project->root()).front(),sheet=doc.project->children(book).front();
        const auto columns=doc.project->children(sheet);const auto graph=doc.AddGraph(doc.project->root(),sheet,columns[0],columns[1]);
        const auto layer=doc.project->children(graph).front();const auto first=doc.project->children(layer).front();
        const auto second=doc.AddSeries(graph,sheet,columns[0],columns[1]);
        doc.Execute(pl::createLayer(*doc.project,graph,"Second",{}));const auto other=doc.project->children(graph).back();
        auto settings=doc.project->object(layer);auto& data=std::get<pl::Layer>(settings.data);
        data.spec.annotations.push_back({1,2,"Before"});
        doc.Execute(doc.project->change("Fixture",{settings}));
        plot::PlotEdit grouping;grouping.kind=K::Group;grouping.series={std::to_string(first),std::to_string(second)};grouping.text="Group";doc.EditPlot(layer,grouping);
        doc.project->setAutoRecompute(false);doc.pythonHistory.clear();undo->Clear();
        plot::PlotEdit edit;edit.kind=static_cast<K>(n);edit.series={std::to_string(first)};
        edit.style=doc.project->series(first).style;
        switch(edit.kind) {
        case K::Axis: {auto a=std::get<pl::Layer>(doc.project->object(layer).data).spec.y;a.label="Current";a.title.text="Current";edit.side=plot::AxisSide::Left;edit.axis=a;break;}
        case K::Legend:edit.legend=std::get<pl::Layer>(doc.project->object(layer).data).spec.legend;edit.legend.visible=false;edit.legend.text="Measured";edit.legend.reverse=true;edit.legend.horizontal=true;break;
        case K::Style:edit.style.color={1,0,0,1};edit.style.connect=plot::ConnectMode::StepHorizontalCenter;edit.style.dropLines.vertical.enabled=true;edit.style.dropLines.vertical.target=plot::DropTarget::Value;edit.style.dropLines.vertical.value=2;
            edit.style.labels.enabled=true;edit.style.labels.source=plot::DataLabelSource::X;edit.style.labels.text.suffix=" V";edit.style.labels.offsetPt={1,2};break;
        case K::GroupStyle:edit.style.lineWidthPt=3;break;
        case K::Visibility:edit.visible=false;break;
        case K::Rename:edit.text="300 K";break;
        case K::Move:edit.offset=1;break;
        case K::Remove:break;
        case K::Rescale:edit.bounds=plot::Bounds{0,4,0,8};break;
        case K::GroupColors:edit.palette={{1,0,0,1},{0,0,1,1}};break;
        case K::Kind:edit.seriesKind=plot::SeriesKind::Scatter;break;
        case K::Errors:edit.yError=columns[1];break;
        case K::Group:edit.text="Other group";break;
        case K::Transfer:edit.targetLayer=other;break;
        case K::IndependentStyle:edit.visible=true;break;
        case K::Frame:case K::LayerFrame:edit.frame={.1f,.1f,.8f,.8f};break;
        case K::ReorderLayer:edit.targetLayer=other;break;
        case K::LayoutLock:edit.visible=true;break;
        case K::Details: {const auto context=pl::describePlotDetails(*doc.project,layer);auto page=context.page;page.widthMm=95;edit.details.push_back({graph,context.page,page});break;}
        case K::Format: {auto f=pl::getFormat(*doc.project,first);f.series.front().color={0,0,1,1};edit.format=std::make_shared<const plot::PlotFormat>(std::move(f));edit.formatTargets={first};break;}
        case K::Palette:case K::PaletteDefault:edit.palette={{1,0,0,1},{0,0,1,1}};break;
        case K::AddColumns:edit.worksheet=sheet;edit.columns={columns[1]};break;
        case K::Annotation:edit.offset=0;edit.annotation={2,3,"After"};break;
        case K::Place:edit.series={std::to_string(second)};edit.beforeSeries=first;break;
        case K::GroupRules: {pl::GroupRules rules;rules.increment=pl::GroupIncrement::Nested;rules.symbols={plot::Marker::Square,plot::Marker::Up};edit.text="Group";edit.groupRules=rules;break;}
        default:FAIL()<<"New operation needs a runnable Python counterpart: "<<entry.operation;
        }
        const auto before=Content(*doc.project);
        auto baseline=doc.project->operationSnapshot();
        const auto script=PlotHistory(*doc.project,layer,edit);ASSERT_FALSE(script.empty());
        ASSERT_NO_THROW(doc.EditPlot(layer,edit));
        const auto expected=Content(*doc.project);ASSERT_NE(expected,before);
        ASSERT_TRUE(undo->Undo());EXPECT_EQ(Content(*doc.project),before);
        ASSERT_TRUE(undo->Redo());EXPECT_EQ(Content(*doc.project),expected);
        // A separate main document: worker proposals must publish through the real runtime.
        auto pyCommands=CreateRef<CommandRegistry>();auto pyUndo=CreateRef<UndoStack>();
        Document python(pyCommands,pyUndo,CreateRef<EventBus>());python.Open(Ref<pl::Project>(baseline.release()),{});
        PythonRequest request;request.worksheet=sheet;request.source=script;
        const auto result=python.WaitPython(python.SubmitPython(request));
        ASSERT_TRUE(result.ok)<<result.error<<"\n"<<script;
        EXPECT_EQ(Content(*python.project),expected)<<script;
        ASSERT_EQ(pyUndo->GetUndoDepth(),1u);
        ASSERT_TRUE(pyUndo->Undo());EXPECT_EQ(Content(*python.project),before);
        ASSERT_TRUE(pyUndo->Redo());EXPECT_EQ(Content(*python.project),expected);
    }
}

TEST(PlotPythonParity, RecorderCatchesNativeApplyUndoRedoAndRejectedMutations) {
    pl::Project project;
    auto worker=project.operationSnapshot();
    std::vector<pl::Operation> operations;worker->setOperationRecorder([&](pl::Operation op){operations.push_back(std::move(op));});
    const auto id=worker->reserveId();auto operation=worker->change("Create",{{id,worker->root(),"Folder",0,pl::Folder{}}});
    operation.apply(*worker);operation.undo(*worker);operation.apply(*worker);
    ASSERT_EQ(operations.size(),3u);
    project.acceptScriptSnapshot(*worker);
    for(auto& op:operations)op.apply(project);
    EXPECT_EQ(Content(project),Content(*worker));
    for(auto it=operations.rbegin();it!=operations.rend();++it)it->undo(project);
    EXPECT_FALSE(project.objects().contains(id));
    EXPECT_THROW(operation.apply(*worker),std::invalid_argument);
    EXPECT_EQ(operations.size(),3u);
}

TEST(PlotPythonParity, ObjectOperationsHistoryReplaysStateAndUndo) {
    ASSERT_TRUE(TestPython().Start());
    for(std::size_t n=0;n<PlotPythonObjectOperations.size();++n) {
        SCOPED_TRACE(PlotPythonObjectOperations[n].operation);
        auto undo=CreateRef<UndoStack>();Document doc(CreateRef<CommandRegistry>(),undo,CreateRef<EventBus>());
        doc.Execute(pl::importTable(*doc.project,doc.project->root(),"Book",pl::CsvImporter{}.read("X,Y\n1,2\n2,4\n3,6\n")));
        const auto book=doc.project->children(doc.project->root()).front(),sheet=doc.project->children(book).front();
        const auto columns=doc.project->children(sheet);const auto graph=doc.AddGraph(doc.project->root(),sheet,columns[0],columns[1]);
        const auto layer=doc.project->children(graph).front();
        doc.Execute(pl::createLayer(*doc.project,graph,"Second",{}));const auto other=doc.project->children(graph).back();
        doc.project->setAutoRecompute(false);doc.pythonHistory.clear();undo->Clear();
        const auto before=Content(*doc.project);auto baseline=doc.project->operationSnapshot();
        switch(n) {
        case 0:doc.PlotColumns(sheet,{columns[1]},plot::SeriesKind::LineScatter,0,columns[0],0);break;
        case 1:doc.PlotColumns(sheet,{columns[1]},plot::SeriesKind::Line,graph,columns[0],0);break;
        case 2:doc.AddLayer(graph,"Overlay");break;
        case 3:doc.ArrangeLayers(graph,2,false,false);break;
        case 4:doc.Rename(graph,"Figure");break;
        case 5:doc.Rename(layer,"Main");break;
        case 6:doc.Delete(graph);break;
        case 7:doc.Delete(other);break;
        default:FAIL()<<"New object operation needs a runnable replay case";
        }
        const auto expected=Content(*doc.project);ASSERT_NE(expected,before);
        ASSERT_TRUE(undo->Undo());EXPECT_EQ(Content(*doc.project),before);
        ASSERT_TRUE(undo->Redo());EXPECT_EQ(Content(*doc.project),expected);
        std::string source;for(const auto& line:doc.pythonHistory)source+=line+"\n";ASSERT_FALSE(source.empty());
        auto pyUndo=CreateRef<UndoStack>();Document python(CreateRef<CommandRegistry>(),pyUndo,CreateRef<EventBus>());
        python.Open(Ref<pl::Project>(baseline.release()),{});
        PythonRequest request;request.worksheet=sheet;request.source=source;
        const auto result=python.WaitPython(python.SubmitPython(request));ASSERT_TRUE(result.ok)<<result.error<<"\n"<<source;
        EXPECT_EQ(Content(*python.project),expected)<<source;
        ASSERT_EQ(pyUndo->GetUndoDepth(),1u);
        ASSERT_TRUE(pyUndo->Undo());EXPECT_EQ(Content(*python.project),before);
        ASSERT_TRUE(pyUndo->Redo());EXPECT_EQ(Content(*python.project),expected);
    }
}

TEST(PlotPythonParity, HiddenLogCurveKeepsExplicitRangeWhenAddingLayer) {
    pl::Project project;
    const auto graph=project.reserveId(),layer=project.reserveId();
    pl::Layer settings;settings.spec.x.scale=plot::AxisScale::Log10;settings.spec.x.range=std::array<double,2>{1,10};
    project.change("Fixture",{{graph,project.root(),"Graph",0,pl::Graph{}},{layer,graph,"Layer",0,settings}}).apply(project);
    auto add=pl::createOverlayLayer(project,graph,"Overlay");add.apply(project);
    const auto view=pl::resolveLayerView(project,layer);
    ASSERT_TRUE(view.viewport);EXPECT_EQ(view.viewport->minX,1);EXPECT_EQ(view.viewport->maxX,10);
}
