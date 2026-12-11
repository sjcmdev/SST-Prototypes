#include "PlotLabDocument.hpp"
#include "WorksheetPython.hpp"
#include "Core/ScientificRuntime/Python/PythonInterpreter.hpp"
#include <gtest/gtest.h>
#include <fstream>
#include <sst/plotlab/PlotEditing.hpp>
#include <sst/plotlab/GraphTemplates.hpp>
#include <limits>
#include <sst/ui/Plot/CurvePick.hpp>
#include <sst/ui/Plot/Editor.hpp>
#include <sst/ui/Plot/Axis.hpp>
#include <sst/ui/Plot/AxisJson.hpp>
#include <sst/ui/Plot/PlotTools.hpp>
#include <nlohmann/json.hpp>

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
TEST_F(ColumnPairingCase, OWN1211_67_FitColumnWidthIsOneUndoAndPersists) {
    Import({pl::Role::X,pl::Role::Y});auto& p=*doc.project;const auto column=columns[1];
    const auto measure=[](const std::string& text){return 7.0*static_cast<double>(text.size());};
    const double plain=pl::fitColumnWidth(p,column,measure,16.0);
    pl::ColumnSettings settings;settings.column=column;settings.longName="Photocurrent density measured at the reference junction";
    settings.comments="first line\nthe longest comment line of this column is here";doc.WorksheetCommand(settings);
    const double fitted=pl::fitColumnWidth(p,column,measure,16.0);
    EXPECT_GT(fitted,plain);EXPECT_GE(fitted,measure(settings.longName.value())*1.15+16.0);
    EXPECT_GE(fitted,measure(settings.comments.value().substr(settings.comments.value().find('\n')+1))*1.15+16.0);
    const auto depth=undo->GetUndoDepth();
    doc.WorksheetCommand(pl::ColumnWidths{{column},{fitted/2}});
    EXPECT_EQ(undo->GetUndoDepth(),depth+1);EXPECT_EQ(std::get<pl::Column>(p.object(column).data).widthPx,fitted/2);
    const auto file=std::filesystem::temp_directory_path()/"own1211-67-width.plotlab";
    p.save(file);const auto reopened=pl::Project::load(file);std::filesystem::remove(file);
    EXPECT_EQ(std::get<pl::Column>(reopened.object(column).data).widthPx,fitted/2);
    ASSERT_TRUE(undo->Undo());EXPECT_EQ(std::get<pl::Column>(p.object(column).data).widthPx,0.0);
    ASSERT_TRUE(undo->Redo());EXPECT_EQ(std::get<pl::Column>(p.object(column).data).widthPx,fitted/2);
    EXPECT_THROW(doc.WorksheetCommand(pl::ColumnWidths{{column},{-1.0}}),std::invalid_argument);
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

// OWN-01 / OWN-06 regression tests (ownfix2).
TEST(OwnerRemarksPlot, OWN01DefaultLegendIsCompactInsideTopRight) {
    const sst::ui::plot::LegendSpec legend;
    EXPECT_FLOAT_EQ(legend.paddingPt,4.f);
    EXPECT_EQ(legend.position,sst::ui::plot::LegendPosition::TopRight);
    EXPECT_FALSE(legend.outside);
    EXPECT_LT(legend.fill[3],0.f);
    EXPECT_TRUE(legend.frame);
}
TEST(OwnerRemarksPlot, OWN06ClickNearSegmentBetweenPointsSelectsCurve) {
    const float x[]={0.f,100.f},y[]={0.f,0.f};
    sst::ui::plot::PixelCurve curve;curve.x=x;curve.y=y;curve.count=2;
    const sst::ui::plot::PixelCurve curves[]={curve};
    const auto hit=sst::ui::plot::PickCurve(curves,1,50.f,-4.f);
    ASSERT_TRUE(hit.has_value());
    EXPECT_EQ(*hit,0u);
    EXPECT_FALSE(sst::ui::plot::PickCurve(curves,1,50.f,-7.f).has_value());
}
TEST(OwnerRemarksPlot, OWN06HiddenSeriesIsNotPicked) {
    const float x[]={0.f,100.f},y[]={0.f,0.f};
    sst::ui::plot::PixelCurve hidden;hidden.x=x;hidden.y=y;hidden.count=2;hidden.visible=false;
    sst::ui::plot::PixelCurve visible=hidden;visible.visible=true;visible.lineTolerancePx=6;
    const sst::ui::plot::PixelCurve onlyHidden[]={hidden};
    EXPECT_FALSE(sst::ui::plot::PickCurve(onlyHidden,1,50.f,0.f).has_value());
    const sst::ui::plot::PixelCurve both[]={hidden,visible};
    const auto hit=sst::ui::plot::PickCurve(both,2,50.f,0.f);
    ASSERT_TRUE(hit.has_value());
    EXPECT_EQ(*hit,1u);
}
TEST(OwnerRemarksPlot, OWN06NearestCurveWins) {
    const float xa[]={0.f,100.f},ya[]={0.f,0.f};
    const float xb[]={0.f,100.f},yb[]={3.f,3.f};
    sst::ui::plot::PixelCurve a;a.x=xa;a.y=ya;a.count=2;
    sst::ui::plot::PixelCurve b;b.x=xb;b.y=yb;b.count=2;
    const sst::ui::plot::PixelCurve curves[]={a,b};
    const auto hit=sst::ui::plot::PickCurve(curves,2,50.f,2.f);
    ASSERT_TRUE(hit.has_value());
    EXPECT_EQ(*hit,1u);
}
TEST(OwnerRemarksPlot, OWN06SymbolHitUsesSymbolToleranceAndGapBreaksSegments) {
    const float x[]={0.f,50.f,100.f},y[]={0.f,std::numeric_limits<float>::quiet_NaN(),0.f};
    sst::ui::plot::PixelCurve curve;curve.x=x;curve.y=y;curve.count=3;curve.drawsLine=false;curve.drawsSymbols=true;curve.symbolTolerancePx=7;
    const sst::ui::plot::PixelCurve curves[]={curve};
    EXPECT_TRUE(sst::ui::plot::PickCurve(curves,1,0.f,6.f).has_value());
    EXPECT_FALSE(sst::ui::plot::PickCurve(curves,1,50.f,2.f).has_value());
    curve.drawsLine=true;curve.drawsSymbols=false;curve.lineTolerancePx=6;
    const sst::ui::plot::PixelCurve lineOnly[]={curve};
    EXPECT_FALSE(sst::ui::plot::PickCurve(lineOnly,1,50.f,0.f).has_value());
}

// OWN-03 / OWN-02 / OWN-13 regression tests (ownfix2): axis editor button mapping, same options, title independence.
TEST(OwnerRemarksAxisEditor, OWN03TopButtonEditsTopAxis) {
    using sst::ui::plot::AxisSide;
    EXPECT_EQ(sst::ui::plot::AxisForButton(0),AxisSide::Bottom);
    EXPECT_EQ(sst::ui::plot::AxisForButton(1),AxisSide::Left);
    EXPECT_EQ(sst::ui::plot::AxisForButton(2),AxisSide::Top);
    EXPECT_EQ(sst::ui::plot::AxisForButton(3),AxisSide::Right);
    EXPECT_THROW(sst::ui::plot::AxisForButton(4),std::invalid_argument);
    EXPECT_THROW(sst::ui::plot::AxisForButton(-1),std::invalid_argument);
    EXPECT_EQ(sst::ui::plot::OppositeAxis(AxisSide::Bottom),AxisSide::Top);
    EXPECT_EQ(sst::ui::plot::OppositeAxis(AxisSide::Top),AxisSide::Bottom);
    EXPECT_EQ(sst::ui::plot::OppositeAxis(AxisSide::Left),AxisSide::Right);
    EXPECT_EQ(sst::ui::plot::OppositeAxis(AxisSide::Right),AxisSide::Left);
}
TEST(OwnerRemarksAxisEditor, OWN02SameOptionsCopiesAllPageFields) {
    using namespace sst::ui::plot;
    AxisSpec source;
    source.scale=AxisScale::Log10;source.grid=false;source.minorGrid=true;source.lineVisible=false;source.lineWidthPt=2.5f;
    source.ticks.mode=TickMode::Step;source.ticks.step=3;source.ticks.minorCount=5;source.ticks.lengthPt=9;source.ticks.direction=TickDirection::In;
    source.ticks.color={1,0,0,1};source.ticks.anchor=.5;source.ticks.separateMinorStyle=true;
    source.labels.decimals=4;source.labels.prefix="p";source.labels.rotationDeg=45;source.labels.fontSizePt=11;
    source.title.fontSizePt=13;source.title.offsetPt=4;source.title.fontFamily="Times";
    source.gridStyle=LineStyle::Dashed;source.gridWidthPt=1.5f;
    source.range=std::array<double,2>{1,100};source.rescale=RescaleMode::Fixed;source.reverse=true;
    source.lineColor={0,1,0,1};source.rugVisible=true;source.breaks={{2,3}};source.specialTicks={7};
    source.referenceLines={4};source.rescaleMargin=.2;source.arrow=true;source.oppositeLine=true;
    AxisSpec destination;destination.label="Own label";destination.unit="V";destination.title.text="Own title";destination.visible=false;
    AxisSpec expected=source;expected.label="Own label";expected.unit="V";expected.title.text="Own title";expected.visible=false;
    const auto result=ApplySameOptions(source,destination);
    EXPECT_TRUE(result==expected);
    EXPECT_EQ(result.ticks.minorCount,5u);
    EXPECT_EQ(result.title.fontFamily,"Times");
    EXPECT_EQ(result.labels.prefix,"p");
}
TEST(OwnerRemarksAxisEditor, OWN13TitleHiddenOnOneAxisSurvivesSameOptions) {
    using namespace sst::ui::plot;
    AxisSpec bottom;bottom.label="V";bottom.title.text="Voltage";bottom.title.fontSizePt=12;
    AxisSpec top;top.label="";top.title.text="";top.title.fontSizePt=8;
    const auto copied=ApplySameOptions(bottom,top);
    EXPECT_TRUE(copied.title.text.empty());
    EXPECT_TRUE(copied.label.empty());
    EXPECT_FLOAT_EQ(copied.title.fontSizePt,12.f);
}
TEST(OwnerRemarksAxisEditor, OWN13ShowTitleDefaultsTrueRoundTripsAndKeepsDestinationValue) {
    using namespace sst::ui::plot;
    AxisSpec source,destination;destination.title.show=false;
    EXPECT_TRUE(source.title.show);
    EXPECT_FALSE(ApplySameOptions(source,destination).title.show);
    EXPECT_TRUE(ApplySameOptions(destination,source).title.show);
    auto json=AxisToJson(destination);EXPECT_FALSE(AxisFromJson(json).title.show);
    const auto at=json.find("\"show\":false");ASSERT_NE(at,std::string::npos);json.replace(at,12,"\"unused\":0"); // Missing key keeps the default.
    EXPECT_TRUE(AxisFromJson(json).title.show);
    AxisSpec copy=source;copy.title.show=false;EXPECT_FALSE(copy==source);
}
TEST(OwnerRemarksPlot, OWN11cSymbolsAboveLineDefaultsFalseAndComparesInStyle) {
    sst::ui::plot::SeriesStyle a,b;EXPECT_FALSE(a.symbolsAboveLine);b.symbolsAboveLine=true;EXPECT_FALSE(a==b);
}
TEST(OwnerRemarksGraphState, OWN12DeleteGraphUndoRestoresIt) {
    auto bus=CreateRef<EventBus>();auto undo=CreateRef<UndoStack>();Document doc(CreateRef<CommandRegistry>(),undo,bus);
    pl::Table table;table.names={"X","Y"};table.columns.resize(2);
    table.columns[0].role=pl::Role::X;table.columns[1].role=pl::Role::Y;
    for(auto& column:table.columns)column.values()=std::vector<double>{1,2,3};
    doc.Execute(pl::importTable(*doc.project,doc.project->root(),"Graph",table));
    const auto sheet=doc.project->children(doc.project->children(doc.project->root()).front()).front();const auto columns=doc.project->children(sheet);
    const auto graph=doc.PlotColumns(sheet,{columns[1]},plot::SeriesKind::Line);
    ASSERT_TRUE(doc.project->objects().contains(graph));const auto depth=undo->GetUndoDepth();
    doc.DeleteObjects({graph});
    EXPECT_FALSE(doc.project->objects().contains(graph));EXPECT_EQ(undo->GetUndoDepth(),depth+1);
    ASSERT_TRUE(undo->Undo());EXPECT_TRUE(doc.project->objects().contains(graph));
    EXPECT_TRUE(std::holds_alternative<pl::Graph>(doc.project->object(graph).data));
}
TEST(OwnerRemarksGraphState, OWN11bSwitchingBackToSingleDropsPerPointMapping) {
    auto bus=CreateRef<EventBus>();auto undo=CreateRef<UndoStack>();Document doc(CreateRef<CommandRegistry>(),undo,bus);
    pl::Table table;table.names={"X","Y"};table.columns.resize(2);
    table.columns[0].role=pl::Role::X;table.columns[1].role=pl::Role::Y;
    for(auto& column:table.columns)column.values()=std::vector<double>{1,2,3};
    doc.Execute(pl::importTable(*doc.project,doc.project->root(),"Colours",table));
    const auto sheet=doc.project->children(doc.project->children(doc.project->root()).front()).front();const auto columns=doc.project->children(sheet);
    const auto graph=doc.PlotColumns(sheet,{columns[1]},plot::SeriesKind::LineScatter),layer=pl::activeLayer(*doc.project,graph);const auto curve=doc.project->children(layer).front();
    auto edit=[&](plot::PointColorSpec spec){
        plot::PlotEdit e;e.kind=plot::PlotEditKind::Style;e.series={std::to_string(curve)};e.style=doc.project->series(curve).style;e.style.pointColors[1]=std::move(spec);
        doc.Execute(pl::editPlot(*doc.project,layer,e));
    };
    plot::PointColorSpec mapped;mapped.mode=plot::PointColorMode::Increment;mapped.name="Viridis";mapped.colors={{1,0,0,1},{0,1,0,1}};mapped.start=2;
    edit(mapped);EXPECT_EQ(doc.project->series(curve).style.pointColors[1].mode,plot::PointColorMode::Increment);
    mapped.mode=plot::PointColorMode::Single; // The UI only flips the mode; the engine must forget the mapping.
    edit(mapped);
    const auto& after=doc.project->series(curve).style.pointColors[1];
    EXPECT_EQ(after.mode,plot::PointColorMode::Single);EXPECT_TRUE(after.colors.empty());EXPECT_EQ(after.column,0u);
}

TEST(OwnerRemarks, OWN15InlineTitleEditProducesOneAxisEditAndKeepsOldValueForUndo) {
    sst::ui::plot::PlotSpec spec;spec.x.label="Voltage";
    sst::ui::plot::InlineTextTarget target;target.side=sst::ui::plot::AxisSide::Bottom;target.text="Voltage";
    EXPECT_FALSE(sst::ui::plot::InlineTextEdit(spec,target,"Voltage").has_value());
    const auto edit=sst::ui::plot::InlineTextEdit(spec,target,"Bias");
    ASSERT_TRUE(edit.has_value());
    EXPECT_EQ(edit->kind,sst::ui::plot::PlotEditKind::Axis);EXPECT_EQ(edit->side,sst::ui::plot::AxisSide::Bottom);
    EXPECT_EQ(edit->axis->title.text,"Bias");EXPECT_EQ(edit->axisBefore->title.text,"");
    target.side=sst::ui::plot::AxisSide::Top;EXPECT_FALSE(sst::ui::plot::InlineTextEdit(spec,target,"x").has_value()); // No top axis.
}
TEST(OwnerRemarks, OWN15InlineAnnotationEditKeepsPositionAndRejectsStaleIndex) {
    sst::ui::plot::PlotSpec spec;spec.annotations={{.1,.8,"Fit",true}};
    sst::ui::plot::InlineTextTarget target;target.annotation=true;target.index=0;target.text="Fit";
    const auto edit=sst::ui::plot::InlineTextEdit(spec,target,"Fit parameters");
    ASSERT_TRUE(edit.has_value());EXPECT_EQ(edit->kind,sst::ui::plot::PlotEditKind::Annotation);
    EXPECT_EQ(edit->offset,0);EXPECT_EQ(edit->annotation.text,"Fit parameters");EXPECT_DOUBLE_EQ(edit->annotation.x,.1);
    target.index=3;EXPECT_FALSE(sst::ui::plot::InlineTextEdit(spec,target,"x").has_value());
}

// OWN-14: Tools toolbar maths and graphic objects (Tools toolbar view changes are one undoable Rescale edit).
namespace {
struct ToolsFixture {
    Ref<UndoStack> undo=CreateRef<UndoStack>();Document doc{CreateRef<CommandRegistry>(),undo,CreateRef<EventBus>()};
    pl::Id graph=0,layer=0;
    ToolsFixture() {
        pl::Table table;table.names={"X","Y"};table.columns.resize(2);
        table.columns[0].role=pl::Role::X;table.columns[1].role=pl::Role::Y;
        for(auto& column:table.columns)column.values()=std::vector<double>{1,2,3};
        doc.Execute(pl::importTable(*doc.project,doc.project->root(),"Tools",table));
        const auto sheet=doc.project->children(doc.project->children(doc.project->root()).front()).front();const auto columns=doc.project->children(sheet);
        graph=doc.PlotColumns(sheet,{columns[1]},plot::SeriesKind::Line,0,columns[0]);layer=pl::activeLayer(*doc.project,graph);
    }
    const plot::PlotSpec& Spec() {return std::get<pl::Layer>(doc.project->object(layer).data).spec;}
    void Edit(const plot::PlotEdit& edit) {doc.Execute(pl::editPlot(*doc.project,layer,edit));}
    void Append(plot::Annotation::Kind kind,const std::string& text="") {
        plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Annotation;edit.annotationAppend=true;
        edit.annotation.kind=kind;edit.annotation.text=text;edit.annotation.x=1;edit.annotation.y=2;edit.annotation.x2=2.5;edit.annotation.y2=5;Edit(edit);
    }
};
}
TEST(OwnerRemarksTools, OWN14ZoomBoxSetsRangesAsOneUndoableViewChange) {
    ToolsFixture f;const auto depth=f.undo->GetUndoDepth();
    const auto box=plot::ZoomBoxBounds(2.5,5,1.5,3);ASSERT_TRUE(box.has_value());
    EXPECT_DOUBLE_EQ(box->minX,1.5);EXPECT_DOUBLE_EQ(box->maxX,2.5);EXPECT_DOUBLE_EQ(box->minY,3);EXPECT_DOUBLE_EQ(box->maxY,5);
    plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Rescale;edit.bounds=*box;f.Edit(edit);
    ASSERT_TRUE(f.Spec().x.range.has_value());
    EXPECT_DOUBLE_EQ((*f.Spec().x.range)[0],1.5);EXPECT_DOUBLE_EQ((*f.Spec().x.range)[1],2.5);EXPECT_DOUBLE_EQ((*f.Spec().y.range)[0],3);EXPECT_DOUBLE_EQ((*f.Spec().y.range)[1],5);
    EXPECT_EQ(f.undo->GetUndoDepth(),depth+1);
    ASSERT_TRUE(f.undo->Undo());EXPECT_EQ(f.undo->GetUndoDepth(),depth);
    EXPECT_FALSE(plot::ZoomBoxBounds(1,1,1,2).has_value());
}
TEST(OwnerRemarksTools, OWN14ZoomOutWidensViewAroundCentreOnLinearAndLogAxes) {
    plot::PlotSpec spec;const plot::Bounds view{2,4,10,1000};
    auto linear=plot::ZoomedBounds(view,spec.x,spec.y,2);ASSERT_TRUE(linear.has_value());
    EXPECT_DOUBLE_EQ(linear->minX,1);EXPECT_DOUBLE_EQ(linear->maxX,5);
    spec.y.scale=plot::AxisScale::Log10;
    auto logarithmic=plot::ZoomedBounds(view,spec.x,spec.y,2);ASSERT_TRUE(logarithmic.has_value());
    EXPECT_NEAR(logarithmic->minY,1,1e-9);EXPECT_NEAR(logarithmic->maxY,10000,1e-6); // Decades double, not the linear span.
}
TEST(OwnerRemarksTools, OWN14PanShiftsBothRangesByViewFractions) {
    plot::PlotSpec spec;const plot::Bounds view{0,10,0,100};
    auto moved=plot::ZoomedBounds(view,spec.x,spec.y,1,.25,-.5);ASSERT_TRUE(moved.has_value());
    EXPECT_DOUBLE_EQ(moved->minX,2.5);EXPECT_DOUBLE_EQ(moved->maxX,12.5);EXPECT_DOUBLE_EQ(moved->minY,-50);EXPECT_DOUBLE_EQ(moved->maxY,50);
    ToolsFixture f;plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Rescale;edit.bounds=*moved;const auto depth=f.undo->GetUndoDepth();f.Edit(edit);
    EXPECT_DOUBLE_EQ((*f.Spec().x.range)[0],2.5);EXPECT_EQ(f.undo->GetUndoDepth(),depth+1);
}
TEST(OwnerRemarksTools, OWN14ScreenReaderMapsPixelsToDataOnLinearAndLogAxes) {
    plot::AxisSpec linear,logarithmic;logarithmic.scale=plot::AxisScale::Log10;
    EXPECT_DOUBLE_EQ(plot::PixelToData(linear,0,10,150,100,200),5);
    EXPECT_NEAR(plot::PixelToData(logarithmic,1,1000,150,100,200),std::pow(10,1.5),1e-9);   // Mid-pixel is the geometric mean.
    EXPECT_NEAR(plot::PixelToData(logarithmic,1,1000,200,100,200),1000,1e-9);
    EXPECT_NEAR(plot::PixelToData(linear,0,10,100,200,100),10,1e-12);                       // Reversed pixel order (inverted axis).
}
TEST(OwnerRemarksTools, OWN14TextLineArrowRectangleCreateAndEachUndoes) {
    ToolsFixture f;const auto depth=f.undo->GetUndoDepth();
    f.Append(plot::Annotation::Kind::Text,"Note");f.Append(plot::Annotation::Kind::Line);f.Append(plot::Annotation::Kind::Arrow);f.Append(plot::Annotation::Kind::Rectangle);
    ASSERT_EQ(f.Spec().annotations.size(),4u);EXPECT_EQ(f.undo->GetUndoDepth(),depth+4);
    EXPECT_EQ(f.Spec().annotations[2].kind,plot::Annotation::Kind::Arrow);EXPECT_DOUBLE_EQ(f.Spec().annotations[3].x2,2.5);
    for(std::size_t n=4;n-->0;){ASSERT_TRUE(f.undo->Undo());EXPECT_EQ(f.Spec().annotations.size(),n);}
}
TEST(OwnerRemarksTools, OWN14MoveAndDeleteGraphicObjectAreUndoable) {
    ToolsFixture f;f.Append(plot::Annotation::Kind::Line);const auto depth=f.undo->GetUndoDepth();
    plot::PlotEdit move;move.kind=plot::PlotEditKind::Annotation;move.offset=0;move.annotation=f.Spec().annotations[0];move.annotation.x+=1;move.annotation.x2+=1;f.Edit(move);
    EXPECT_DOUBLE_EQ(f.Spec().annotations[0].x,2);EXPECT_DOUBLE_EQ(f.Spec().annotations[0].x2,3.5);
    plot::PlotEdit remove;remove.kind=plot::PlotEditKind::Annotation;remove.annotationRemove=true;remove.offset=0;f.Edit(remove);
    EXPECT_TRUE(f.Spec().annotations.empty());EXPECT_EQ(f.undo->GetUndoDepth(),depth+2);
    ASSERT_TRUE(f.undo->Undo());ASSERT_EQ(f.Spec().annotations.size(),1u);ASSERT_TRUE(f.undo->Undo());EXPECT_DOUBLE_EQ(f.Spec().annotations[0].x,1);
    remove.offset=5;EXPECT_ANY_THROW(f.Edit(remove));
}
TEST(OwnerRemarksTools, OWN14FreshTextToolCommitsOnlyNonEmptyText) {
    sst::ui::plot::PlotSpec spec;spec.annotations={{.1,.8,"Fit",true}};
    sst::ui::plot::InlineTextTarget target;target.annotation=true;target.fresh=true;target.index=1;target.note.x=2;target.note.y=3;
    EXPECT_FALSE(sst::ui::plot::InlineTextEdit(spec,target,"").has_value()); // Esc / empty: no annotation is left behind.
    const auto edit=sst::ui::plot::InlineTextEdit(spec,target,"Peak");
    ASSERT_TRUE(edit.has_value());EXPECT_TRUE(edit->annotationAppend);EXPECT_EQ(edit->annotation.text,"Peak");EXPECT_DOUBLE_EQ(edit->annotation.x,2);
}
TEST(OwnerRemarksTools, OWN14ShapeJsonKeepsTextFormAndRoundTripsShapes) {
    plot::Annotation text{.1,.8,"Fit",true};
    EXPECT_EQ(plot::EncodeAnnotation(text).dump(),R"([0.1,0.8,"Fit",true])"); // Old files and old readers keep working.
    plot::Annotation oldPositionOnly{1,2,"a"};EXPECT_EQ(plot::EncodeAnnotation(oldPositionOnly).size(),3u);
    plot::Annotation arrow;arrow.kind=plot::Annotation::Kind::Arrow;arrow.x=1;arrow.y=2;arrow.x2=3;arrow.y2=4;arrow.widthPt=2;arrow.color={1,0,0,1};
    EXPECT_EQ(plot::DecodeAnnotation(plot::EncodeAnnotation(arrow)),arrow);
    EXPECT_EQ(plot::DecodeAnnotation(nlohmann::json::parse(R"([0.1,0.8,"Fit",true])")),text);
    EXPECT_ANY_THROW(plot::DecodeAnnotation(nlohmann::json::parse(R"([1,2,"",false,{"kind":9,"x2":1,"y2":1,"width":1,"color":[0,0,0,1]}])")));
}

// OWN-31: drawn objects keep colour / width / head style / page anchoring through the edit pipeline, undo and the JSON shared with save and export.
TEST(OwnerRemarksTools, OWN31ObjectPropertiesAreUndoableAndSurviveJson) {
    ToolsFixture f;f.Append(plot::Annotation::Kind::Arrow);const auto depth=f.undo->GetUndoDepth();
    plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Annotation;edit.offset=0;edit.annotation=f.Spec().annotations[0];
    edit.annotation.color={.9f,.1f,.1f,1};edit.annotation.widthPt=3;edit.annotation.head=plot::Annotation::Head::Filled;
    edit.annotation.pageRelative=true;edit.annotation.x=.2;edit.annotation.y=.3;edit.annotation.x2=.6;edit.annotation.y2=.7;f.Edit(edit);
    const auto changed=f.Spec().annotations[0];EXPECT_EQ(f.undo->GetUndoDepth(),depth+1);
    EXPECT_EQ(plot::DecodeAnnotation(plot::EncodeAnnotation(changed)),changed);
    EXPECT_TRUE(plot::DecodeAnnotation(plot::EncodeAnnotation(changed)).pageRelative);
    // Projects saved before head / page existed decode to the old look.
    const auto legacy=plot::DecodeAnnotation(nlohmann::json::parse(R"([1,2,"",false,{"kind":2,"x2":3,"y2":4,"width":1.5,"color":[0,0,0,-1]}])"));
    EXPECT_EQ(legacy.head,plot::Annotation::Head::Open);EXPECT_FALSE(legacy.pageRelative);
    EXPECT_ANY_THROW(plot::DecodeAnnotation(nlohmann::json::parse(R"([1,2,"",false,{"kind":2,"x2":3,"y2":4,"width":1.5,"color":[0,0,0,-1],"head":7}])")));
    ASSERT_TRUE(f.undo->Undo());EXPECT_FALSE(f.Spec().annotations[0].pageRelative);EXPECT_EQ(f.Spec().annotations[0].head,plot::Annotation::Head::Open);
}

TEST(OwnerRemarksGraphState, OWN1210_49MergeGraphCopiesLayersIntoInsetFrameAndUndoes) {
    // Owner 12-10 #49: insert an existing graph into a graph (Origin Merge Graph). Layers, curves and links between them are copied
    // into the target, frames scaled into the inset frame; the source graph stays; one undo step removes the copy.
    auto undo=CreateRef<UndoStack>();Document doc(CreateRef<CommandRegistry>(),undo,CreateRef<EventBus>());auto& p=*doc.project;
    pl::Table table;table.names={"X","Y","Z"};table.columns.resize(3);
    table.columns[0].role=pl::Role::X;table.columns[1].role=table.columns[2].role=pl::Role::Y;
    for(auto& column:table.columns)column.values()=std::vector<double>{1,2,3};
    doc.Execute(pl::importTable(p,p.root(),"Merge",table));const auto sheet=p.children(p.children(p.root()).front()).front();const auto columns=p.children(sheet);
    const auto target=doc.PlotColumns(sheet,{columns[1]},plot::SeriesKind::Line),source=doc.PlotColumns(sheet,{columns[1],columns[2]},plot::SeriesKind::Scatter);
    const auto linked=doc.AddLayer(source,"Layer2");const auto sourceLayers=p.children(source);ASSERT_EQ(sourceLayers.size(),2u);
    const auto targetLayers=p.children(target).size();const auto depth=undo->GetUndoDepth();
    const std::array<double,4> frame{.5,.5,.4,.4};
    doc.Execute(pl::insertGraph(p,target,source,frame));
    EXPECT_EQ(undo->GetUndoDepth(),depth+1);
    const auto layers=p.children(target);ASSERT_EQ(layers.size(),targetLayers+2);
    const auto copy=layers[targetLayers],copyLinked=layers[targetLayers+1];
    EXPECT_EQ(p.children(copy).size(),2u);const auto original=p.children(sourceLayers[0]);for(auto curve:p.children(copy))EXPECT_EQ(std::count(original.begin(),original.end(),curve),0);
    const auto& l=std::get<pl::Layer>(p.object(copy).data);const auto& s=std::get<pl::Layer>(p.object(sourceLayers[0]).data);
    for(int k=0;k<2;++k)EXPECT_NEAR(l.frame[k],frame[k]+s.frame[k]*frame[k+2],1e-12);
    for(int k=2;k<4;++k)EXPECT_NEAR(l.frame[k],s.frame[k]*frame[k],1e-12);
    EXPECT_FALSE(l.active);EXPECT_EQ(std::get<pl::Layer>(p.object(copyLinked).data).sharedX,copy); // the overlay stays linked to the copy, not to the source
    EXPECT_EQ(std::get<pl::Layer>(p.object(linked).data).sharedX,sourceLayers[0]);EXPECT_EQ(p.children(source).size(),2u);
    EXPECT_THROW(pl::insertGraph(p,target,target,frame),std::invalid_argument);
    ASSERT_TRUE(undo->Undo());EXPECT_EQ(p.children(target).size(),targetLayers);EXPECT_TRUE(p.objects().contains(source));
}
