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
    for(auto& column:table.columns)column.values=std::vector<double>{1,2,3};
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
    table.columns[0].values=std::vector<double>{1,2,3};table.columns[1].values=std::vector<double>{2,4,6};table.columns[2].values=std::vector<double>{1,1,1};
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
