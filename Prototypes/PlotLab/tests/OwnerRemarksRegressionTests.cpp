#include "PlotLabDocument.hpp"
#include "WorksheetPython.hpp"
#include "Core/ScientificRuntime/Python/PythonInterpreter.hpp"
#include <gtest/gtest.h>
#include <fstream>
#include <sst/plotlab/PlotEditing.hpp>
#include <sst/plotlab/GraphTemplates.hpp>
#include <limits>

using namespace SST;
using namespace SST::Prototypes::PlotLab;
namespace {
class OwnerRemarksNativeIO : public testing::Test {
protected:
    std::filesystem::path directory;
    void SetUp() override {
        directory=std::filesystem::temp_directory_path()/"plui2-native-io";
        std::filesystem::create_directories(directory);
    }
    void TearDown() override { std::error_code error;std::filesystem::remove_all(directory,error); }
    std::filesystem::path Preset() const { return directory/"recipe.plotimport.json"; }
    void Write(const char* text) { std::ofstream out(Preset(),std::ios::binary);out<<text;ASSERT_TRUE(out.good()); }
};
TEST_F(OwnerRemarksNativeIO, PL29RecoveryRetainsUnsavedImportAndScriptWithoutStartingPython) {
    const bool pythonBefore=PythonInterpreter::IsRuntimeInitialized();
    auto bus=CreateRef<EventBus>();
    Document document(CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),bus);
    pl::ImportRecipe recipe;recipe.name="IV measurements";recipe.options.delimiter=';';recipe.options.decimal=',';
    recipe.mapping.push_back({"Voltage","Voltage","V",pl::Role::X,true,true});
    recipe.hooks[0].source="def hook(data, context, settings): return data";
    document.importPresets.emplace(recipe.name,recipe);document.importPresetsDirty=true;
    document.importUi.open=true;document.importUi.recipe=recipe;document.importUi.paths={directory/"source.csv"};
    const auto script=document.SaveScript("Draft","original");document.scriptDrafts[script]="unsaved source";
    document.scriptParameterDrafts[script]={{"gain",3}};
    const auto depth=document.undo->GetUndoDepth(),revision=document.project->revision();
    const auto destination=directory/"recovery.plotlab";
    auto save=document.RecoverySnapshot();save(Path::FromResolved(destination));
    EXPECT_EQ(PythonInterpreter::IsRuntimeInitialized(),pythonBefore);
    EXPECT_EQ(document.undo->GetUndoDepth(),depth);EXPECT_EQ(document.project->revision(),revision);
    EXPECT_TRUE(document.path.empty());EXPECT_TRUE(document.Dirty());
    const auto restored=pl::Project::load(destination);
    const auto& draft=std::get<pl::Script>(restored.object(script).data);
    EXPECT_EQ(draft.source,"unsaved source");EXPECT_EQ(draft.parameters.at("gain"),3);
    const auto sidecars=LoadProjectSidecars(destination);
    ASSERT_EQ(sidecars.presets.size(),1u);EXPECT_EQ(sidecars.presets.at(recipe.name),recipe);
    EXPECT_TRUE(sidecars.ui.open);EXPECT_EQ(sidecars.ui.recipe,recipe);
    EXPECT_EQ(sidecars.ui.paths,document.importUi.paths);
}
TEST_F(OwnerRemarksNativeIO, PL29ReadsExistingPythonPresetSchemaAndPreservesHooks) {
    Write(R"({"format":"sst.plotlab.imports","version":1,"presets":{"IV":{"name":"IV","delimiter":";","decimal":",","header":1,"units_row":2,"preamble_lines":3,"timeout_s":2.5,"mapping":[{"source":"U","name":"Voltage","units":"V","role":1,"required":true,"numeric":true}],"hooks":{"pre_parse":{"source":"def hook(data, context, settings): return data","reference":"user","version":"2","numbers":{"gain":3.5},"strings":{"mode":"raw"}}}}}})");
    const auto loaded=LoadImportPresets(Preset());ASSERT_EQ(loaded.size(),1u);
    const auto& recipe=loaded.at("IV");EXPECT_EQ(recipe.options.delimiter,';');EXPECT_EQ(recipe.options.decimal,',');
    EXPECT_EQ(recipe.preambleLines,3u);ASSERT_EQ(recipe.mapping.size(),1u);EXPECT_EQ(recipe.mapping[0].role,pl::Role::X);
    EXPECT_EQ(recipe.hooks[0].numbers.at("gain"),3.5);EXPECT_EQ(recipe.hooks[0].reference,"user");
    SaveImportPresets(Preset(),loaded);EXPECT_EQ(LoadImportPresets(Preset()),loaded);
}
TEST_F(OwnerRemarksNativeIO, PL29RejectsDuplicateRecipeFields) {
    Write(R"({"format":"sst.plotlab.imports","version":1,"presets":{"IV":{"name":"IV","name":"different"}}})");
    EXPECT_THROW(LoadImportPresets(Preset()),std::exception);
}
TEST_F(OwnerRemarksNativeIO, PL29RejectsFractionalEnumAndWrongTypesWithoutChangingOutputs) {
    Write(R"({"format":"sst.plotlab.imports","version":1,"presets":{"IV":{"name":"IV","header":1.5}}})");
    ImportUiState ui;ui.open=true;ui.recipe.name="preserved";ImportRecipes history;
    EXPECT_THROW(LoadImportPresets(Preset(),&ui,&history),std::exception);
    EXPECT_TRUE(ui.open);EXPECT_EQ(ui.recipe.name,"preserved");EXPECT_TRUE(history.empty());
}
TEST_F(OwnerRemarksNativeIO, PL29RejectsNonfiniteHookSettings) {
    Write(R"({"format":"sst.plotlab.imports","version":1,"presets":{"IV":{"name":"IV","hooks":{"pre_parse":{"numbers":{"gain":1e999}}}}}})");
    EXPECT_THROW(LoadImportPresets(Preset()),std::exception);
}
}

TEST(OwnerRemarksGraphState, PL39DetailsMergeAppliesFillWithoutOverwritingConcurrentStyle) {
    plot::PlotAppearance before,after=before,current=before;
    current.style.lineWidthPt=7;
    after.style.fillUnderCurve=true;after.style.fillToSeries="42";after.style.fillColor={.2f,.4f,.6f,1};
    const auto merged=std::get<plot::PlotAppearance>(plot::MergeDetailsValue(current,before,after));
    EXPECT_TRUE(merged.style.fillUnderCurve);EXPECT_EQ(merged.style.fillToSeries,"42");
    EXPECT_EQ(merged.style.fillColor,after.style.fillColor);EXPECT_EQ(merged.style.lineWidthPt,7);
    const auto reverted=std::get<plot::PlotAppearance>(plot::MergeDetailsValue(merged,after,before));
    EXPECT_FALSE(reverted.style.fillUnderCurve);EXPECT_TRUE(reverted.style.fillToSeries.empty());
    EXPECT_EQ(reverted.style.lineWidthPt,7);
}
TEST(OwnerRemarksGraphState, PL39RejectsNonfiniteFillColourAtTypedBoundary) {
    plot::SeriesStyle style;style.fillColor[0]=std::numeric_limits<float>::quiet_NaN();
    EXPECT_THROW(plot::ValidateSeriesStyle(style),std::invalid_argument);
}

TEST(OwnerRemarksGraphState, PL42LegendCodesNumberPlotsWithoutFillAndErrorOverlays) {
    plot::SeriesEntryView first,second,overlay;
    first.id="First###11";second.id="Second###22";overlay.id="##fill:11";overlay.style.legend=false;
    const std::vector<plot::SeriesEntryView> entries{overlay,first,overlay,second};
    plot::LegendSpec legend;legend.text=R"(\l(2) %(2))";
    const auto resolved=plot::ResolveLegendEntries(legend,entries.data(),entries.size());
    ASSERT_EQ(resolved.size(),1u);EXPECT_EQ(resolved[0].id,"Second###22");
}
TEST(OwnerRemarksGraphState, PL42LegendNameContainingCodeIsNotRecursivelyExpanded) {
    plot::SeriesEntryView entry;entry.id="%(1)###11";
    plot::LegendSpec legend;legend.text=R"(\l(1) %(1))";
    const auto resolved=plot::ResolveLegendEntries(legend,&entry,1);
    ASSERT_EQ(resolved.size(),1u);EXPECT_EQ(resolved[0].id,"%(1)###11");
}

TEST(OwnerRemarksGraphState, PL39RemovingFillTargetDisablesDependentFillInTheSameUndo) {
    auto bus=CreateRef<EventBus>();auto undo=CreateRef<UndoStack>();Document doc(CreateRef<CommandRegistry>(),undo,bus);
    pl::Table table;table.names={"X","Y","Other"};table.columns.resize(3);
    table.columns[0].role=pl::Role::X;table.columns[1].role=table.columns[2].role=pl::Role::Y;
    for(auto& column:table.columns)column.values()=std::vector<double>{1,2,3};
    doc.Execute(pl::importTable(*doc.project,doc.project->root(),"Fill",table));
    const auto book=doc.project->children(doc.project->root()).front(),sheet=doc.project->children(book).front();const auto columns=doc.project->children(sheet);
    const auto graph=doc.PlotColumns(sheet,{columns[1],columns[2]},plot::SeriesKind::Line),layer=pl::activeLayer(*doc.project,graph);const auto plots=doc.project->children(layer);
    plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Style;edit.series={std::to_string(plots[0])};edit.style=doc.project->series(plots[0]).style;edit.style.fillUnderCurve=true;edit.style.fillToSeries=std::to_string(plots[1]);
    doc.Execute(pl::editPlot(*doc.project,layer,edit));const auto depth=undo->GetUndoDepth();doc.Delete(plots[1]);
    EXPECT_EQ(undo->GetUndoDepth(),depth+1);EXPECT_FALSE(doc.project->series(plots[0]).style.fillUnderCurve);EXPECT_TRUE(doc.project->series(plots[0]).style.fillToSeries.empty());
    ASSERT_TRUE(undo->Undo());EXPECT_TRUE(doc.project->series(plots[0]).style.fillUnderCurve);EXPECT_EQ(doc.project->series(plots[0]).style.fillToSeries,std::to_string(plots[1]));
}

TEST_F(OwnerRemarksNativeIO, PL39FillTargetsFollowInsetAndSavedTemplateCopies) {
    auto bus=CreateRef<EventBus>();Document doc(CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),bus);auto& p=*doc.project;
    pl::Table table;table.names={"X","Y","Other"};table.columns.resize(3);
    table.columns[0].role=pl::Role::X;table.columns[1].role=table.columns[2].role=pl::Role::Y;
    table.columns[0].values()=std::vector<double>{1,2,3};table.columns[1].values()=std::vector<double>{2,4,6};table.columns[2].values()=std::vector<double>{1,1,1};
    doc.Execute(pl::importTable(p,p.root(),"Fill",table));const auto sheet=p.children(p.children(p.root()).front()).front();const auto columns=p.children(sheet);
    const auto graph=doc.PlotColumns(sheet,{columns[1],columns[2]},plot::SeriesKind::Line),layer=pl::activeLayer(p,graph);const auto plots=p.children(layer);
    plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Style;edit.series={std::to_string(plots[0])};edit.style=p.series(plots[0]).style;edit.style.fillUnderCurve=true;edit.style.fillToSeries=std::to_string(plots[1]);doc.Execute(pl::editPlot(p,layer,edit));
    doc.Execute(pl::duplicateLayer(p,layer,"Inset",{.5,.5,.4,.4}));
    for(auto copied:p.children(graph))if(copied!=layer){const auto curves=p.children(copied);ASSERT_EQ(curves.size(),2u);EXPECT_EQ(p.series(curves[0]).style.fillToSeries,std::to_string(curves[1]));EXPECT_NE(curves[1],plots[1]);}
    const auto formatted=doc.PlotColumns(sheet,{columns[1],columns[2]},plot::SeriesKind::Line);
    doc.Execute(pl::pasteFormat(p,pl::getFormat(p,graph),{formatted},plot::FormatScope::All));
    auto captured=pl::captureGraphTemplate(p,graph);const auto file=directory/"fill.plottemplate";pl::saveGraphTemplate(captured,file);const auto saved=pl::loadGraphTemplate(file);
    auto invalid=saved;invalid.layers.front().series.front().style.fillToSeries="missing";EXPECT_THROW(pl::validateGraphTemplate(invalid),std::invalid_argument);
    doc.Execute(saved.instantiate(p,p.root(),sheet,{},{}));
    for(auto copied:p.children(p.root()))if(copied!=graph && std::holds_alternative<pl::Graph>(p.object(copied).data)) {
        for(auto copiedLayer:p.children(copied)){const auto curves=p.children(copiedLayer);ASSERT_EQ(curves.size(),2u);EXPECT_EQ(p.series(curves[0]).style.fillToSeries,std::to_string(curves[1]));EXPECT_NE(curves[1],plots[1]);}
        EXPECT_NO_THROW(doc.SnapshotGraph(copied));
    }
    EXPECT_NO_THROW(doc.SnapshotGraph(graph));
}

TEST(OwnerRemarksGraphState, PL39DefaultsDoNotRetainGraphScopedFillTargets) {
    struct Restore {plot::PlotDefaults value;~Restore(){plot::SetDefaultPlotDefaults(std::move(value));}} restore{plot::DefaultPlotDefaults()};
    auto defaults=plot::DefaultPlotDefaults();defaults.style.fillUnderCurve=true;defaults.style.fillToSeries="old-curve";defaults.roleStyles["fill"]=defaults.style;
    plot::SetDefaultPlotDefaults(defaults);const auto& saved=plot::DefaultPlotDefaults();
    EXPECT_TRUE(saved.style.fillUnderCurve);EXPECT_TRUE(saved.style.fillToSeries.empty());EXPECT_TRUE(saved.roleStyles.at("fill").fillToSeries.empty());
}

namespace {
struct ColumnPairingCase : testing::Test {
    Ref<UndoStack> undo=CreateRef<UndoStack>();
    Document doc{CreateRef<CommandRegistry>(),undo,CreateRef<EventBus>()};
    pl::Id sheet=0;
    std::vector<pl::Id> columns;
    void Import(std::initializer_list<pl::Role> roles) {
        pl::Table table;std::size_t n=0;
        for(auto role:roles) {
            table.names.push_back("C"+std::to_string(++n));pl::Column c;c.role=role;
            if(role==pl::Role::Label)c.values()=std::vector<std::string>{"one","two","three"};
            else c.values()=std::vector<double>{1,2,3};
            table.columns.push_back(std::move(c));
        }
        doc.Execute(pl::importTable(*doc.project,doc.project->root(),"Pairing",table));
        sheet=doc.project->children(doc.project->children(doc.project->root()).back()).front();columns=doc.project->children(sheet);
    }
};
}
TEST_F(ColumnPairingCase, COL_01_XGroups) {
    Import({pl::Role::X,pl::Role::Y,pl::Role::Y,pl::Role::X,pl::Role::Y});auto& p=*doc.project;
    const auto depth=undo->GetUndoDepth();const auto graph=doc.PlotColumns(sheet,columns,plot::SeriesKind::LineScatter);
    const auto curves=p.children(pl::activeLayer(p,graph));ASSERT_EQ(curves.size(),3u);
    EXPECT_EQ(std::get<pl::Plot>(p.object(curves[0]).data).x,columns[0]);
    EXPECT_EQ(std::get<pl::Plot>(p.object(curves[1]).data).x,columns[0]);
    EXPECT_EQ(std::get<pl::Plot>(p.object(curves[2]).data).x,columns[3]);EXPECT_EQ(undo->GetUndoDepth(),depth+1);
    auto t=pl::captureGraphTemplate(p,graph);auto mapping=pl::mapGraphTemplate(p,sheet,t);ASSERT_TRUE(mapping.valid());
    doc.Execute(t.instantiate(p,p.root(),sheet,mapping.columns,{}));const auto copied=p.children(p.root()).back();
    const auto copiedCurves=p.children(pl::activeLayer(p,copied));ASSERT_EQ(copiedCurves.size(),3u);
    for(std::size_t i=0;i<curves.size();++i)EXPECT_EQ(std::get<pl::Plot>(p.object(copiedCurves[i]).data).x,std::get<pl::Plot>(p.object(curves[i]).data).x);
    plot::ColumnMapping explicitPair{columns[4]};explicitPair.x=columns[0];
    doc.Rename(columns[0],"Stable X");
    pl::ColumnBatch reorder{sheet,{columns[0]},pl::ColumnBatchAction::Last};doc.Execute(p.worksheetEdit(reorder));
    auto paired=pl::resolvePlotColumns(p,sheet,{columns[4]},plot::SeriesKind::Line,{explicitPair});ASSERT_TRUE(paired.valid());EXPECT_EQ(paired.series[0].x,columns[0]);
    const auto folder=doc.Create(p.root(),0,"Moved book");doc.MoveObjects({p.object(sheet).parent},folder);
    paired=pl::resolvePlotColumns(p,sheet,{columns[4]},plot::SeriesKind::Line,{explicitPair});ASSERT_TRUE(paired.valid());EXPECT_EQ(paired.series[0].x,columns[0]);
}
TEST_F(ColumnPairingCase, COL_02_RolesErrorsRow) {
    Import({pl::Role::Y,pl::Role::YError,pl::Role::XError,pl::Role::Label,pl::Role::Disregard,pl::Role::Z});auto& p=*doc.project;
    auto paired=pl::resolvePlotColumns(p,sheet,columns);ASSERT_TRUE(paired.valid());ASSERT_EQ(paired.series.size(),1u);
    EXPECT_EQ(paired.series[0].x,0u);EXPECT_EQ(paired.series[0].y,columns[0]);EXPECT_EQ(paired.series[0].yError,columns[1]);
    EXPECT_EQ(paired.series[0].xError,columns[2]);EXPECT_EQ(paired.series[0].label,columns[3]);EXPECT_EQ(paired.series[0].z,0u);
    paired=pl::resolvePlotColumns(p,sheet,columns,plot::SeriesKind::Scatter3D);ASSERT_TRUE(paired.valid());EXPECT_EQ(paired.series[0].z,columns[5]);
    const auto extra=doc.AddColumn(sheet);paired=pl::resolvePlotColumns(p,sheet,{columns[0],extra});EXPECT_FALSE(paired.valid());ASSERT_EQ(paired.issues.size(),2u);
    auto error=p.object(columns[1]);std::get<pl::Column>(error.data).errorOf=columns[0];doc.Execute(p.change("Bind errors",{error}));
    paired=pl::resolvePlotColumns(p,sheet,{columns[0],extra});ASSERT_TRUE(paired.valid());EXPECT_EQ(paired.series[0].yError,columns[1]);EXPECT_EQ(paired.series[1].yError,0u);
    std::get<pl::Column>(error.data).errorOf=0;doc.Execute(p.change("Unbind errors",{error}));
    plot::ColumnMapping a{columns[0]},b{extra};a.yError=columns[1];b.yError=0;
    paired=pl::resolvePlotColumns(p,sheet,{extra,columns[0]},plot::SeriesKind::Line,{a,b});ASSERT_TRUE(paired.valid());EXPECT_EQ(paired.series[0].yError,columns[1]);EXPECT_EQ(paired.series[1].yError,0u);
    a.x=999999;EXPECT_FALSE(pl::resolvePlotColumns(p,sheet,{columns[0]},plot::SeriesKind::Line,{a}).valid());
    a.x=0;auto snapshot=p.operationSnapshot();const auto revision=p.revision();
    const auto graph=doc.PlotColumns(sheet,{columns[0]},plot::SeriesKind::Line,0,0,0,{a});const auto curve=p.children(pl::activeLayer(p,graph)).front();EXPECT_EQ(p.series(curve).data.x[2],3.);
    EXPECT_GT(p.revision(),revision);EXPECT_EQ(snapshot->children(sheet).size(),columns.size()+1);
    const auto t=pl::captureGraphTemplate(p,graph);const auto addedX=doc.AddColumn(sheet);
    pl::ColumnSettings settings;settings.column=addedX;settings.role=pl::Role::X;doc.Execute(p.worksheetEdit(settings));
    doc.Execute(p.worksheetEdit(pl::ColumnBatch{sheet,{addedX},pl::ColumnBatchAction::First}));
    const auto mapping=pl::mapGraphTemplate(p,sheet,t);ASSERT_TRUE(mapping.valid());doc.Execute(t.instantiate(p,p.root(),sheet,mapping.columns,{}));
    const auto copied=p.children(p.root()).back();EXPECT_EQ(std::get<pl::Plot>(p.object(p.children(pl::activeLayer(p,copied)).front()).data).x,addedX);
}
TEST_F(ColumnPairingCase, COL_03_DropOneUndo) {
    Import({pl::Role::X,pl::Role::Y,pl::Role::Y,pl::Role::X,pl::Role::Y});auto& p=*doc.project;
    const auto graph=doc.AddGraph(p.root(),sheet,columns[0],columns[1]),layer=pl::activeLayer(p,graph);
    const auto before=p.children(layer);const auto depth=undo->GetUndoDepth();plot::PlotEdit edit;edit.kind=plot::PlotEditKind::AddColumns;edit.worksheet=sheet;edit.columns=columns;
    doc.EditPlot(layer,edit);EXPECT_EQ(undo->GetUndoDepth(),depth+1);const auto curves=p.children(layer);ASSERT_EQ(curves.size(),before.size()+3);
    EXPECT_EQ(std::get<pl::Plot>(p.object(curves.back()).data).x,columns[3]);
    ASSERT_TRUE(undo->Undo());EXPECT_EQ(p.children(layer),before);ASSERT_TRUE(undo->Redo());EXPECT_EQ(p.children(layer),curves);
    edit.columns={columns[0]};const auto revision=p.revision();EXPECT_THROW(doc.EditPlot(layer,edit),std::exception);EXPECT_EQ(p.revision(),revision);
    edit.columns={columns[1],graph};EXPECT_THROW(doc.EditPlot(layer,edit),std::exception);EXPECT_EQ(p.revision(),revision);
    static PythonInterpreter runtime;ASSERT_TRUE(runtime.Start());InstallWorksheetPython();
    PythonRequest request;request.worksheet=sheet;
    request.source="project.by_id("+std::to_string(layer)+").add_columns("+std::to_string(sheet)+", ["+std::to_string(columns[4])+", "+std::to_string(columns[3])+"])";
    const auto pythonDepth=undo->GetUndoDepth();const auto result=doc.WaitPython(doc.SubmitPython(request));ASSERT_TRUE(result.ok)<<result.error;
    EXPECT_EQ(undo->GetUndoDepth(),pythonDepth+1);ASSERT_EQ(p.children(layer).size(),curves.size()+1);
    EXPECT_EQ(std::get<pl::Plot>(p.object(p.children(layer).back()).data).x,columns[3]);ASSERT_TRUE(undo->Undo());EXPECT_EQ(p.children(layer),curves);
}

TEST_F(ColumnPairingCase, DRG_01_MultiSheetPairs) {
    Import({pl::Role::X,pl::Role::Y,pl::Role::Y,pl::Role::X,pl::Role::Y});auto& p=*doc.project;
    const auto firstSheet=sheet;const auto first=columns;
    Import({pl::Role::X,pl::Role::Y});const auto secondSheet=sheet;const auto second=columns;
    Import({pl::Role::Y});const auto thirdSheet=sheet;const auto third=columns;
    auto movedSheet=p.object(thirdSheet);movedSheet.parent=p.object(secondSheet).parent;doc.Execute(p.change("Move sheet fixture",{movedSheet}));
    p.selectColumns({third[0],second[1],first[4],first[0],first[1]});
    const auto* data=std::get<std::vector<double>>(std::get<pl::Column>(p.object(first[1]).data).values()).data();
    const auto depth=undo->GetUndoDepth();pl::ColumnDrop request{p.id(),p.selectedColumns()};
    const auto graph=doc.DropColumns(request),layer=pl::activeLayer(p,graph);const auto curves=p.children(layer);
    ASSERT_EQ(curves.size(),4u);EXPECT_EQ(undo->GetUndoDepth(),depth+1);
    const std::vector<pl::Id> xs{first[0],first[3],second[0],0},ys{first[1],first[4],second[1],third[0]};
    for(std::size_t n=0;n<curves.size();++n) {const auto& plot=std::get<pl::Plot>(p.object(curves[n]).data);EXPECT_EQ(plot.x,xs[n]);EXPECT_EQ(plot.y,ys[n]);}
    EXPECT_EQ(std::get<pl::Plot>(p.object(curves[0]).data).worksheet,firstSheet);
    EXPECT_EQ(std::get<pl::Plot>(p.object(curves[2]).data).worksheet,secondSheet);
    EXPECT_EQ(std::get<pl::Plot>(p.object(curves[3]).data).worksheet,thirdSheet);
    EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(p.object(first[1]).data).values()).data(),data);
    ASSERT_TRUE(undo->Undo());EXPECT_FALSE(p.objects().contains(graph));ASSERT_TRUE(undo->Redo());EXPECT_EQ(p.children(layer),curves);
    doc.Rename(first[1],"Stable Y");doc.Execute(p.worksheetEdit(pl::ColumnBatch{firstSheet,{first[0]},pl::ColumnBatchAction::Last}));
    const auto folder=doc.Create(p.root(),0,"Moved sources");doc.MoveObjects({p.object(firstSheet).parent},folder);
    plot::ColumnMapping mapping{first[1]};mapping.x=first[0];request.mappings={mapping};
    const auto stable=doc.DropColumns(request);bool found=false;
    for(auto id:p.children(pl::activeLayer(p,stable))) {const auto& plot=std::get<pl::Plot>(p.object(id).data);if(plot.y==first[1]){EXPECT_EQ(plot.x,first[0]);found=true;}}
    EXPECT_TRUE(found);
}
TEST_F(ColumnPairingCase, DRG_02_TargetLayerUndo) {
    Import({pl::Role::X,pl::Role::Y});auto& p=*doc.project;
    const auto graph=doc.AddGraph(p.root(),sheet,columns[0],columns[1]),first=pl::activeLayer(p,graph);
    const auto second=doc.AddLayer(graph,"Target");const auto initial=p.children(first);const auto depth=undo->GetUndoDepth();
    pl::ColumnDrop request{p.id(),columns,pl::ColumnDropTarget::ExistingLayer,graph,second};
    EXPECT_EQ(doc.DropColumns(request),graph);const auto curves=p.children(second);ASSERT_EQ(curves.size(),1u);
    EXPECT_EQ(p.children(first),initial);EXPECT_EQ(undo->GetUndoDepth(),depth+1);
    ASSERT_TRUE(undo->Undo());EXPECT_TRUE(p.children(second).empty());ASSERT_TRUE(undo->Redo());EXPECT_EQ(p.children(second),curves);
    request.target=pl::ColumnDropTarget::NewLayer;const auto layers=p.children(graph);const auto beforeNew=undo->GetUndoDepth();
    doc.DropColumns(request);const auto added=pl::activeLayer(p,graph);EXPECT_NE(added,second);EXPECT_EQ(p.children(graph).size(),layers.size()+1);
    EXPECT_EQ(undo->GetUndoDepth(),beforeNew+1);ASSERT_TRUE(undo->Undo());EXPECT_EQ(p.children(graph),layers);EXPECT_EQ(pl::activeLayer(p,graph),second);
    ASSERT_TRUE(undo->Redo());EXPECT_EQ(pl::activeLayer(p,graph),added);EXPECT_EQ(p.children(added).size(),1u);
    static PythonInterpreter runtime;ASSERT_TRUE(runtime.Start());InstallWorksheetPython();PythonRequest python;python.worksheet=sheet;
    python.source="project.select_columns([project.by_id("+std::to_string(columns[1])+")]); project.drop_columns(layer=project.by_id("+std::to_string(second)+"))";
    const auto pythonDepth=undo->GetUndoDepth();const auto result=doc.WaitPython(doc.SubmitPython(python));ASSERT_TRUE(result.ok)<<result.error;
    EXPECT_EQ(undo->GetUndoDepth(),pythonDepth+1);EXPECT_EQ(p.children(second).size(),2u);ASSERT_TRUE(undo->Undo());EXPECT_EQ(p.children(second),curves);
}
TEST_F(ColumnPairingCase, DRG_03_RejectForeignProjectUnits) {
    Import({pl::Role::X,pl::Role::Y});auto& p=*doc.project;
    const auto graph=doc.AddGraph(p.root(),sheet,columns[0],columns[1]),layer=pl::activeLayer(p,graph);
    pl::Project foreign("Foreign");pl::ColumnDrop request{foreign.id(),columns,pl::ColumnDropTarget::ExistingLayer,graph,layer};
    auto revision=p.revision();auto depth=undo->GetUndoDepth();
    auto pairing=pl::resolveColumnDrop(p,request);ASSERT_FALSE(pairing.valid());EXPECT_NE(pairing.issues.front().message.find("another project"),std::string::npos);
    EXPECT_THROW(doc.DropColumns(request),std::invalid_argument);EXPECT_EQ(p.revision(),revision);EXPECT_EQ(undo->GetUndoDepth(),depth);
    request.project=p.id();const auto source=doc.AddColumn(sheet);doc.SetValues(source,std::vector<double>{3,2,1});request.columns={source};
    pl::ColumnSettings units;units.column=source;units.units="A";doc.Execute(p.worksheetEdit(units));
    revision=p.revision();depth=undo->GetUndoDepth();pairing=pl::resolveColumnDrop(p,request);ASSERT_FALSE(pairing.valid());EXPECT_NE(pairing.issues.front().message.find("Y units"),std::string::npos);
    EXPECT_THROW(doc.DropColumns(request),std::invalid_argument);EXPECT_EQ(p.revision(),revision);EXPECT_EQ(undo->GetUndoDepth(),depth);
    request.target=pl::ColumnDropTarget::NewLayer;EXPECT_NO_THROW(doc.DropColumns(request));
    const auto target=pl::activeLayer(p,graph);EXPECT_EQ(std::get<pl::Layer>(p.object(target).data).spec.y.unit,"A");
    request.target=pl::ColumnDropTarget::ExistingLayer;request.layer=target;units.units="mA";doc.Execute(p.worksheetEdit(units));
    revision=p.revision();depth=undo->GetUndoDepth();EXPECT_THROW(doc.DropColumns(request),std::invalid_argument);EXPECT_EQ(p.revision(),revision);EXPECT_EQ(undo->GetUndoDepth(),depth);
    request.target=pl::ColumnDropTarget::NewGraph;request.columns.push_back(9999999);EXPECT_THROW(doc.DropColumns(request),std::invalid_argument);EXPECT_EQ(p.revision(),revision);
}
