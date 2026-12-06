#include "PlotLabDocument.hpp"
#include "AnalysisJobs.hpp"
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <fstream>
#include <cmath>
#include <set>
#include <cstdlib>
using namespace SST;
using namespace SST::Prototypes::PlotLab;
namespace {
class ImportWorkflowTest : public testing::Test {
protected:
    Ref<CommandRegistry> commands=CreateRef<CommandRegistry>();
    Ref<UndoStack> undo=CreateRef<UndoStack>();
    Document doc{commands,undo,CreateRef<EventBus>()};
    std::filesystem::path folder;
    pl::ImportRecipe recipe;
    void SetUp() override {
        folder=std::filesystem::temp_directory_path()/("plimp1-app-"+std::to_string(doc.project->id()));std::filesystem::create_directories(folder);
        recipe.mapping={{"X","X","V",pl::Role::X},{"Y","Y","A",pl::Role::Y}};
    }
    void TearDown() override {doc.CancelImport();doc.WaitImport();std::filesystem::remove_all(folder);}
    std::filesystem::path file(const char* name,const char* data="X,Y\n[V],[A]\n1,2\n3,4\n") {auto p=folder/name;std::ofstream out(p);out<<data;return p;}
    std::shared_ptr<const ImportResult> preview(std::vector<std::filesystem::path> paths,bool validate=false) {ImportRequest r;r.paths=std::move(paths);r.recipe=recipe;r.validate=validate;doc.ImportCommand(std::move(r));return doc.WaitImport();}
};
}
TEST_F(ImportWorkflowTest, PreviewPublishesNothingAndBatchUsesOneCoreUndo) {
    auto p=preview({file("first.csv"),file("second.csv")});ASSERT_TRUE(p->validated);EXPECT_EQ(doc.project->objects().size(),1u);EXPECT_EQ(undo->GetUndoDepth(),0u);
    doc.CommitImport(p);auto r=doc.WaitImport();ASSERT_EQ(r->items.size(),2u);ASSERT_NE(r->items[0].worksheet,0u);EXPECT_EQ(r->items[0].workbook,r->items[1].workbook);EXPECT_EQ(undo->GetUndoDepth(),1u);EXPECT_EQ(doc.activeSheet,0u);
    const auto sheet=r->items[0].worksheet;EXPECT_EQ(doc.project->children(r->items[0].workbook).size(),2u);
    ASSERT_TRUE(undo->Undo());EXPECT_EQ(doc.project->objects().size(),1u);ASSERT_TRUE(undo->Redo());EXPECT_TRUE(doc.project->objects().contains(sheet));
}
TEST_F(ImportWorkflowTest, AllErrorsListedAndExplicitlyUnselectBadFiles) {
    auto good=file("good.csv"),bad=file("invalid.csv","Frequency,C\n[Hz],[F]\n1,2\n");auto p=preview({good,bad,folder/"missing.csv"});
    ASSERT_EQ(p->items.size(),3u);ASSERT_TRUE(p->items[0].plan->ready());ASSERT_FALSE(p->items[1].plan->ready());ASSERT_FALSE(p->items[2].plan->ready());
    doc.CommitImport(p);auto r=doc.WaitImport();for(const auto& item:r->items)EXPECT_EQ(item.worksheet,0u);EXPECT_EQ(doc.project->objects().size(),1u);EXPECT_EQ(undo->GetUndoDepth(),0u);
    p=preview({good});doc.CommitImport(p);r=doc.WaitImport();ASSERT_NE(r->items[0].worksheet,0u);EXPECT_EQ(undo->GetUndoDepth(),1u);
}
TEST_F(ImportWorkflowTest, BoundedSampleAndErrorAtFileEndRejectWholeBatch) {
    auto good=file("good.csv"),large=file("large.csv");{std::ofstream out(large,std::ios::app);for(int i=0;i<2000;++i)out<<i<<",2\n";out<<"bad,3\n";}
    auto p=preview({good,large});ASSERT_TRUE(p->items[1].plan->ready());EXPECT_FALSE(p->validated);EXPECT_FALSE(p->items[1].plan->fullyValidated);EXPECT_LE(std::get<std::vector<double>>(p->items[1].plan->table->columns[0].values()).size(),512u);
    auto full=preview({good,large},true);EXPECT_FALSE(full->items[1].plan->ready());EXPECT_EQ(doc.project->objects().size(),1u);
    doc.CommitImport(full);auto r=doc.WaitImport();for(const auto& item:r->items)EXPECT_EQ(item.worksheet,0u);EXPECT_EQ(undo->GetUndoDepth(),0u);
}
TEST_F(ImportWorkflowTest, SourceSettingsAndRevisionInvalidatePreparedResult) {
    auto source=file("sample.csv");auto p=preview({source});{std::ofstream out(source,std::ios::app);out<<"5,6\n";}
    doc.CommitImport(p);auto r=doc.WaitImport();ASSERT_FALSE(r->items[0].diagnostics.empty());EXPECT_EQ(r->items[0].diagnostics[0].code,pl::ImportError::Conflict);EXPECT_EQ(doc.project->objects().size(),1u);
    p=preview({source});doc.Create(doc.project->root(),0,"Folder");EXPECT_THROW(doc.CommitImport(p),std::invalid_argument);
    p=preview({source});ImportRequest request;request.paths={source};request.recipe=recipe;request.recipe.version="2";request.publish=true;request.accepted={p->items[0].plan};request.previewProject=p->project;request.previewRevision=p->revision;EXPECT_THROW(doc.ImportCommand(std::move(request)),std::invalid_argument);
}
TEST_F(ImportWorkflowTest, CancellationBeforePublicationPublishesNothing) {
    auto p=preview({file("first.csv"),file("second.csv")});doc.CommitImport(p);doc.CancelImport();auto r=doc.WaitImport();EXPECT_TRUE(r->cancelled);EXPECT_EQ(doc.project->objects().size(),1u);EXPECT_EQ(undo->GetUndoDepth(),0u);EXPECT_EQ(doc.activeSheet,0u);
}
TEST_F(ImportWorkflowTest, StaleProjectDuringCommitPublishesNothing) {
    auto p=preview({file("first.csv"),file("second.csv")});doc.CommitImport(p);doc.Create(doc.project->root(),0,"Unrelated edit");auto count=doc.project->objects().size();auto r=doc.WaitImport();EXPECT_EQ(doc.project->objects().size(),count);EXPECT_EQ(r->items[0].worksheet,0u);ASSERT_FALSE(r->items[0].diagnostics.empty());
}
TEST_F(ImportWorkflowTest, HzbSixteenFilesAllValuesMetadataAndFolderTree) {
    const auto fixture=std::filesystem::path(std::getenv("SST_JFM_GUI_HZB")?std::getenv("SST_JFM_GUI_HZB"):"D:/SJCM/01_SemiconductorStudio/tools/ui-test/testdata/jfm/HZB");
    ASSERT_TRUE(std::filesystem::is_directory(fixture));recipe=pl::hzbImportRecipe();auto p=preview({fixture},true);ASSERT_EQ(p->items.size(),16u);
    std::set<int> temperatures;std::size_t cells=0;
    for(const auto& item:p->items) {
        ASSERT_TRUE(item.plan->ready())<<item.plan->path;const auto& t=*item.plan->table;ASSERT_EQ(t.columns.size(),3u);ASSERT_EQ(t.metadata.size(),3u);
        EXPECT_EQ(std::get<std::string>(*t.metadata[0].value),"HZB25");temperatures.insert(static_cast<int>(std::get<double>(*t.metadata[1].value)));EXPECT_EQ(std::get<std::string>(*t.metadata[2].value),"L0");
        for(const auto& column:t.columns){EXPECT_TRUE(column.units.empty());ASSERT_EQ(std::get<std::vector<double>>(column.values()).size(),301u);}
        std::ifstream source(std::filesystem::u8path(item.plan->path));for(std::size_t row=0;row<301;++row)for(std::size_t column=0;column<3;++column){double expected;ASSERT_TRUE(bool(source>>expected));EXPECT_NEAR(std::get<std::vector<double>>(t.columns[column].values())[row],expected,std::abs(expected)*2e-15);++cells;}
        double extra;EXPECT_FALSE(bool(source>>extra));
    }
    EXPECT_EQ(cells,14448u);EXPECT_EQ(temperatures,(std::set<int>{181,191,201,209,217,227,237,247,257,267,277,286,296,306,321,330}));
    doc.CommitImport(p);auto r=doc.WaitImport();ASSERT_NE(r->items[0].workbook,0u);const auto book=r->items[0].workbook;const auto importedFolder=doc.project->object(book).parent;EXPECT_EQ(doc.project->children(book).size(),1u);EXPECT_EQ(doc.project->children(importedFolder).size(),16u);EXPECT_EQ(doc.project->children(doc.project->root()).size(),1u);EXPECT_EQ(undo->GetUndoDepth(),1u);
    ASSERT_TRUE(undo->Undo());EXPECT_EQ(doc.project->objects().size(),1u);ASSERT_TRUE(undo->Redo());EXPECT_EQ(doc.project->children(importedFolder).size(),16u);
    const auto projectFile=folder/"hzb.plotlab";doc.Save(projectFile);doc.Open(projectFile);auto expected=p->items[0].plan->table->metadata;for(auto& field:expected){const auto* definition=pl::tagDefinition(*doc.project,field.name);ASSERT_NE(definition,nullptr);field.definition=definition->id;}EXPECT_EQ(std::get<pl::Worksheet>(doc.project->object(r->items[0].worksheet).data).importLinks.front().metadata,expected);EXPECT_EQ(doc.ImportRecipeHistory().size(),1u);
}
TEST_F(ImportWorkflowTest, ProfileRoundTripKeepsVersionRulesResolutionsAndUnknownUnits) {
    auto r=pl::hzbImportRecipe();r.name="User HZB";r.version="7";r.resolutions.push_back({"sample.dat","temperature","hzb.temperature","Reviewed filename",{}});
    auto path=folder/"hzb.plotimport.json";SaveImportPresets(path,{{r.name,r}});auto loaded=LoadImportPresets(path);EXPECT_EQ(loaded.at(r.name),r);EXPECT_TRUE(loaded.at(r.name).variables[1].units.empty());
    ImportUiState ui;ui.recipe=r;ui.placement={pl::ImportDestination::AppendRows,42};ui.refreshWorksheet=43;ui.refreshSource=44;SaveImportPresets(path,{{r.name,r}},&ui);ImportUiState restored;LoadImportPresets(path,&restored);EXPECT_EQ(restored.placement.mode,pl::ImportDestination::AppendRows);EXPECT_EQ(restored.placement.worksheet,42);EXPECT_EQ(restored.refreshWorksheet,43);EXPECT_EQ(restored.refreshSource,44);
    nlohmann::json j;{std::ifstream in(path);in>>j;}j["presets"][r.name]["schema_version"]=999;{std::ofstream out(path);out<<j;}EXPECT_THROW(LoadImportPresets(path),std::invalid_argument);
}
TEST_F(ImportWorkflowTest, HeaderConflictRequiresRecordedResolution) {
    recipe=pl::hzbImportRecipe();recipe.preambleLines=1;auto header=recipe.variables[1];header.source=pl::MetadataSource::HeaderKey;header.id="header.T";header.key="T";header.prefix="";header.token=0;recipe.variables.push_back(header);
    const auto path=file("ivd_HZB25_T181_L0.dat","T=190\n1\t2\t3\n");auto p=preview({path});ASSERT_FALSE(p->items[0].plan->ready());EXPECT_EQ(p->items[0].plan->parsedPreview.metadata[1].status,pl::MetadataStatus::Conflict);
    recipe.resolutions.push_back({Path(path).Utf8(),"temperature","hzb.temperature","Reviewed filename against laboratory record",{}});p=preview({path});ASSERT_TRUE(p->items[0].plan->ready());EXPECT_EQ(p->items[0].plan->table->metadata[1].status,pl::MetadataStatus::Confirmed);EXPECT_EQ(std::get<double>(*p->items[0].plan->table->metadata[1].value),181);
}
TEST_F(ImportWorkflowTest, UnicodeHeaderPositionDecimalAndInvalidRules) {
    recipe=pl::hzbImportRecipe();recipe.variables.clear();pl::MetadataRule r;r.id="unicode";r.field="sample";r.delimiter="";r.start=1;r.length=2;recipe.variables={r};
    auto plan=pl::planImport("1\t2\t3\n","/data/\xc4\x85\xce\xb2\xe6\xb8\xac.dat","Unicode",recipe);ASSERT_TRUE(plan.ready());EXPECT_EQ(std::get<std::string>(*plan.table->metadata[0].value),"\xce\xb2\xe6\xb8\xac");
    recipe.variables[0].source=pl::MetadataSource::HeaderPosition;recipe.variables[0].start=0;recipe.variables[0].length=-1;recipe.variables[0].numeric=true;recipe.preambleLines=1;recipe.options.delimiter=';';recipe.options.decimal=',';
    plan=pl::planImport("181,5\n1,2;2,3;3,4\n","sample.dat","Decimal",recipe);ASSERT_TRUE(plan.ready());EXPECT_EQ(std::get<double>(*plan.table->metadata[0].value),181.5);EXPECT_DOUBLE_EQ(std::get<std::vector<double>>(plan.table->columns[0].values())[0],1.2);
    recipe.variables[0].start=-1;EXPECT_FALSE(pl::planImport("181,5\n1;2;3\n","sample.dat","Invalid",recipe).ready());
    recipe.variables.clear();recipe.preambleLines=0;recipe.encoding="Windows-1250";EXPECT_FALSE(pl::planImport("1;2;3\n","sample.dat","Invalid",recipe).ready());
    recipe.encoding="UTF-8";EXPECT_FALSE(pl::planImport("1;2;\xff\n","sample.dat","Invalid",recipe).ready());EXPECT_FALSE(pl::planImport("1;2;inf\n","sample.dat","Invalid",recipe).ready());
}
TEST_F(ImportWorkflowTest, Utf8BomDoesNotHideHeaderMetadataConflict) {
    recipe=pl::hzbImportRecipe();recipe.preambleLines=1;
    auto header=recipe.variables[1];header.source=pl::MetadataSource::HeaderKey;header.id="header.T";header.key="T";header.prefix="";header.token=0;recipe.variables.push_back(header);
    auto p=preview({file("ivd_HZB25_T181_L0.dat","\xef\xbb\xbfT=190\n1\t2\t3\n")});
    ASSERT_FALSE(p->items[0].plan->ready());
    const auto& temperature=p->items[0].plan->parsedPreview.metadata[1];
    EXPECT_EQ(temperature.status,pl::MetadataStatus::Conflict);ASSERT_EQ(temperature.candidates.size(),2u);
    EXPECT_DOUBLE_EQ(std::get<double>(temperature.candidates[1].value),190);
}

TEST_F(ImportWorkflowTest, RefreshNoOpStableIdsAndManualFormulaInvalidation) {
    auto source=file("refresh.csv");doc.CommitImport(preview({source},true));auto imported=doc.WaitImport();const auto sheet=imported->items[0].worksheet;
    const auto columns=doc.project->children(sheet);const auto link=std::get<pl::Worksheet>(doc.project->object(sheet).data).importLinks.front().id;
    const auto graph=doc.AddGraph(doc.project->root(),sheet,columns[0],columns[1]);
    const auto depth=undo->GetUndoDepth(),revision=doc.project->revision();doc.RefreshImport(sheet,link);auto p=doc.WaitImport();ASSERT_TRUE(p->items[0].diff);EXPECT_TRUE(p->items[0].diff->unchanged);
    doc.CommitImport(p);auto r=doc.WaitImport();EXPECT_EQ(undo->GetUndoDepth(),depth);EXPECT_EQ(doc.project->revision(),revision);
    const auto derived=doc.AddColumn(sheet);pl::Formula formula;formula.expression="y*2";formula.bindings={{"y",columns[1]}};formula.recalculate=pl::RecalculateMode::Manual;doc.Execute(doc.project->setFormula(derived,formula));doc.project->recompute().wait();
    const auto before=undo->GetUndoDepth();file("refresh.csv","X,Y\n[V],[A]\n1,20\n3,40\n");
    doc.RefreshImport(sheet,link);p=doc.WaitImport();ASSERT_TRUE(p->items[0].diff);EXPECT_EQ(p->items[0].diff->changedCells,2u);EXPECT_FALSE(p->items[0].diff->gridChanged);EXPECT_FALSE(p->items[0].diff->localEdits);
    doc.CommitImport(p);r=doc.WaitImport();ASSERT_TRUE(r->items[0].diagnostics.empty());EXPECT_EQ(undo->GetUndoDepth(),before+1);EXPECT_EQ(doc.project->children(sheet),(std::vector<pl::Id>{columns[0],columns[1],derived}));EXPECT_TRUE(doc.project->objects().contains(graph));EXPECT_TRUE(doc.project->recomputeInfo(derived).stale);
    EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc.project->object(columns[1]).data).values())[0],20);
    ASSERT_TRUE(undo->Undo());EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc.project->object(columns[1]).data).values())[0],2);ASSERT_TRUE(undo->Redo());
}
TEST_F(ImportWorkflowTest, LocalEditsRequireExplicitReplacementAndProtectUserColumns) {
    auto source=file("local.csv");doc.CommitImport(preview({source},true));auto sheet=doc.WaitImport()->items[0].worksheet;auto columns=doc.project->children(sheet);const auto link=std::get<pl::Worksheet>(doc.project->object(sheet).data).importLinks.front().id;
    auto user=doc.AddColumn(sheet);doc.Execute(doc.project->setCells(user,0,std::vector<double>{77,88}));doc.Execute(doc.project->setCells(columns[1],0,std::vector<double>{9}));file("local.csv","X,Y\n[V],[A]\n1,20\n3,40\n");
    doc.RefreshImport(sheet,link);auto p=doc.WaitImport();ASSERT_TRUE(p->items[0].diff->localEdits);const auto depth=undo->GetUndoDepth();doc.CommitImport(p);auto r=doc.WaitImport();EXPECT_FALSE(r->items[0].diagnostics.empty());EXPECT_EQ(undo->GetUndoDepth(),depth);
    doc.RefreshImport(sheet,link);p=doc.WaitImport();doc.CommitImport(p,true);r=doc.WaitImport();ASSERT_TRUE(r->items[0].diagnostics.empty());EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc.project->object(user).data).values()),(std::vector<double>{77,88}));ASSERT_TRUE(undo->Undo());EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc.project->object(columns[1]).data).values())[0],9);
}
TEST_F(ImportWorkflowTest, GridDiffRequiresReviewAndClearsPointStateWithUndo) {
    auto source=file("grid.csv");doc.CommitImport(preview({source},true));auto sheet=doc.WaitImport()->items[0].worksheet;const auto columns=doc.project->children(sheet);auto s=doc.project->object(sheet);auto& ws=std::get<pl::Worksheet>(s.data);const auto row=ws.rows[0],link=ws.importLinks[0].id;ws.masks[row]=1;doc.Execute(doc.project->change("Mask",{s}));
    file("grid.csv","X,Y\n[V],[A]\n10,2\n30,4\n50,6\n");doc.RefreshImport(sheet,link);auto p=doc.WaitImport();EXPECT_TRUE(p->items[0].diff->gridChanged);EXPECT_EQ(p->items[0].diff->addedRows,1u);auto depth=undo->GetUndoDepth();doc.CommitImport(p);auto r=doc.WaitImport();EXPECT_FALSE(r->items[0].diagnostics.empty());EXPECT_EQ(undo->GetUndoDepth(),depth);
    doc.RefreshImport(sheet,link);p=doc.WaitImport();doc.CommitImport(p,false,true);r=doc.WaitImport();ASSERT_TRUE(r->items[0].diagnostics.empty());EXPECT_EQ(std::get<pl::Worksheet>(doc.project->object(sheet).data).rows.size(),3u);EXPECT_TRUE(std::get<pl::Worksheet>(doc.project->object(sheet).data).masks.empty());EXPECT_EQ(doc.project->children(sheet),columns);
    ASSERT_TRUE(undo->Undo());EXPECT_TRUE(std::get<pl::Worksheet>(doc.project->object(sheet).data).masks.contains(row));EXPECT_EQ(std::get<pl::Worksheet>(doc.project->object(sheet).data).rows.size(),2u);
}
TEST_F(ImportWorkflowTest, RefreshSourceAndProjectGuardsAndSchemaImportAsNew) {
    auto source=file("stale.csv");doc.CommitImport(preview({source},true));auto sheet=doc.WaitImport()->items[0].worksheet;const auto link=std::get<pl::Worksheet>(doc.project->object(sheet).data).importLinks[0].id;
    file("stale.csv","X,Y\n[V],[A]\n1,3\n3,5\n");doc.RefreshImport(sheet,link);auto p=doc.WaitImport();file("stale.csv","X,Y\n[V],[A]\n1,4\n3,6\n");doc.CommitImport(p);EXPECT_FALSE(doc.WaitImport()->items[0].diagnostics.empty());
    doc.RefreshImport(sheet,link);p=doc.WaitImport();doc.Create(doc.project->root(),0,"Concurrent edit");EXPECT_THROW(doc.CommitImport(p),std::invalid_argument);
    file("stale.csv","X,Y,Z\n[V],[A],[A]\n1,4,8\n3,6,9\n");doc.RefreshImport(sheet,link);p=doc.WaitImport();ASSERT_TRUE(p->items[0].plan->ready());EXPECT_TRUE(p->items[0].diff->schemaChanged);EXPECT_FALSE(p->items[0].diff->canApply);doc.CommitImport(p,false,false,true);auto r=doc.WaitImport();ASSERT_TRUE(r->items[0].diagnostics.empty());EXPECT_NE(r->items[0].worksheet,sheet);EXPECT_EQ(doc.project->children(sheet).size(),2u);
}
TEST_F(ImportWorkflowTest, RelinkSameHashReopenRelativePathAndMetadataProvenance) {
    pl::MetadataRule arbitrary;arbitrary.id="instrument.run";arbitrary.field="arbitrary_user_key";arbitrary.delimiter="";arbitrary.units="custom";recipe.variables={arbitrary};
    auto source=file("original.csv");doc.CommitImport(preview({source},true));auto sheet=doc.WaitImport()->items[0].worksheet;const auto link=std::get<pl::Worksheet>(doc.project->object(sheet).data).importLinks[0].id;
    auto same=file("same.csv"),different=file("other.csv","X,Y\n[V],[A]\n1,9\n3,4\n");EXPECT_THROW(doc.RelinkImport(sheet,link,different),std::invalid_argument);doc.RelinkImport(sheet,link,same);EXPECT_EQ(std::filesystem::u8path(pl::importLink(*doc.project,sheet,link).path),same);
    auto saved=folder/"portable.plotlab";doc.Save(saved);nlohmann::json j;{std::ifstream in(saved);in>>j;}for(const auto& o:j["objects"])if(o.contains("importLinks"))EXPECT_TRUE(std::filesystem::u8path(o["importLinks"][0]["path"].get<std::string>()).is_relative());
    doc.Open(saved);const auto& restored=pl::importLink(*doc.project,sheet,link);EXPECT_EQ(std::filesystem::u8path(restored.path),same);EXPECT_EQ(restored.metadata[0].name,"arbitrary_user_key");EXPECT_EQ(restored.metadata[0].units,"custom");EXPECT_EQ(restored.metadata[0].candidates[0].rule,"instrument.run");doc.RefreshImport(sheet,link);auto p=doc.WaitImport();EXPECT_TRUE(p->validated);EXPECT_TRUE(p->items[0].diff->metadataChanged);
}
TEST_F(ImportWorkflowTest, AppendColumnsKeepsIndependentGridsAndMissingCells) {
    auto first=file("a.csv"),second=file("b.csv","X,Y\n[V],[A]\n100,5\n200,6\n300,7\n");ImportRequest request;request.paths={first,second};request.recipe=recipe;request.validate=true;request.placement.mode=pl::ImportDestination::AppendColumns;
    doc.ImportCommand(request);auto p=doc.WaitImport();ASSERT_TRUE(p->validated);EXPECT_EQ(p->items[0].diff->columnCount,4u);EXPECT_EQ(p->items[0].diff->rowCount,3u);EXPECT_EQ(undo->GetUndoDepth(),0u);doc.CommitImport(p);auto r=doc.WaitImport();auto sheet=r->items[0].worksheet;ASSERT_EQ(sheet,r->items[1].worksheet);auto columns=doc.project->children(sheet);ASSERT_EQ(columns.size(),4u);
    auto values=[&](int c)->const auto&{return std::get<std::vector<double>>(std::get<pl::Column>(doc.project->object(columns[c]).data).values());};EXPECT_TRUE(std::isnan(values(0)[2]));EXPECT_EQ(values(2),(std::vector<double>{100,200,300}));auto other=values(3);const auto link=std::get<pl::Worksheet>(doc.project->object(sheet).data).importLinks[0].id;
    file("a.csv","X,Y\n[V],[A]\n1,20\n3,40\n");doc.RefreshImport(sheet,link);p=doc.WaitImport();ASSERT_FALSE(p->items[0].diff->gridChanged);doc.CommitImport(p);r=doc.WaitImport();ASSERT_TRUE(r->items[0].diagnostics.empty());EXPECT_EQ(values(1)[0],20);EXPECT_EQ(values(3),other);EXPECT_TRUE(std::isnan(values(1)[2]));ASSERT_TRUE(undo->Undo());EXPECT_EQ(values(1)[0],2);
}
TEST_F(ImportWorkflowTest, AppendRowsPreservesSegmentsAndRejectsMismatchedOrUnknownUnits) {
    pl::MetadataRule arbitrary;arbitrary.id="run";arbitrary.field="operator_run";arbitrary.delimiter="";recipe.variables={arbitrary};
    auto a=file("row-a.csv"),b=file("row-b.csv","X,Y\n[V],[A]\n1,7\n0,8\n");ImportRequest request;request.paths={a,b};request.recipe=recipe;request.validate=true;request.placement.mode=pl::ImportDestination::AppendRows;doc.ImportCommand(request);auto p=doc.WaitImport();ASSERT_TRUE(p->validated);doc.CommitImport(p);auto r=doc.WaitImport();auto sheet=r->items[0].worksheet;const auto columns=doc.project->children(sheet);const auto links=std::get<pl::Worksheet>(doc.project->object(sheet).data).importLinks;ASSERT_EQ(links.size(),2u);EXPECT_EQ(links[1].firstRow,2u);EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc.project->object(columns[0]).data).values()),(std::vector<double>{1,3,1,0}));EXPECT_EQ(std::get<std::string>(*links[1].metadata[0].value),"row-b");
    file("row-b.csv","X,Y\n[V],[A]\n1,70\n0,80\n");doc.RefreshImport(sheet,links[1].id);p=doc.WaitImport();doc.CommitImport(p);r=doc.WaitImport();ASSERT_TRUE(r->items[0].diagnostics.empty());EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc.project->object(columns[1]).data).values()),(std::vector<double>{2,4,70,80}));
    request.paths={file("bad-unit.csv","X,Y\n[V],[mA]\n1,9\n")};request.placement.worksheet=sheet;doc.ImportCommand(request);p=doc.WaitImport();EXPECT_FALSE(p->validated);EXPECT_FALSE(p->items[0].plan->ready());
    request.recipe.mapping[1].units.clear();doc.ImportCommand(request);p=doc.WaitImport();EXPECT_FALSE(p->validated);EXPECT_FALSE(p->items[0].diagnostics.empty());
    request.placement.worksheet=0;request.paths={file("unknown.csv","X,Y\n1,9\n")};request.recipe.mapping[0].units.clear();doc.ImportCommand(request);p=doc.WaitImport();EXPECT_FALSE(p->validated);
}
TEST_F(ImportWorkflowTest, AppendToExistingWorksheetAndAmbiguousGridUseNew) {
    auto a=file("first.csv");doc.CommitImport(preview({a},true));auto sheet=doc.WaitImport()->items[0].worksheet;const auto first=doc.project->children(sheet);const auto link=pl::importLink(*doc.project,sheet,std::get<pl::Worksheet>(doc.project->object(sheet).data).importLinks[0].id).id;
    ImportRequest r;r.recipe=recipe;r.paths={file("next.csv")};r.validate=true;r.placement={pl::ImportDestination::AppendColumns,sheet};doc.ImportCommand(r);auto p=doc.WaitImport();EXPECT_EQ(p->items[0].diff->firstColumn,2u);auto depth=undo->GetUndoDepth();doc.CommitImport(p);auto result=doc.WaitImport();ASSERT_TRUE(result->items[0].diagnostics.empty());EXPECT_EQ(result->items[0].worksheet,sheet);EXPECT_EQ(undo->GetUndoDepth(),depth+1);
    file("first.csv","X,Y\n[V],[A]\n10,2\n30,4\n");doc.RefreshImport(sheet,link);p=doc.WaitImport();EXPECT_TRUE(p->items[0].diff->gridChanged);EXPECT_FALSE(p->items[0].diff->canApply);doc.CommitImport(p,true,true);EXPECT_FALSE(doc.WaitImport()->items[0].diagnostics.empty());EXPECT_EQ(doc.project->children(sheet).front(),first[0]);
}
TEST_F(ImportWorkflowTest, OwnerProjectsFromBeforeMergeStillOpen) {
    std::size_t count=0;
    for(const auto& entry:std::filesystem::directory_iterator(std::filesystem::path(SST_PLOTLAB_PYTHON_ROOT).parent_path()/"examples")) {
        if(entry.path().extension()!=".plotlab")continue;
        SCOPED_TRACE(entry.path().string());const auto path=folder/entry.path().filename();std::filesystem::copy_file(entry.path(),path);
        const auto original=pl::Project::load(path);doc.Open(path);EXPECT_EQ(doc.project->objects().size(),original.objects().size());
        for(const auto& [id,o]:original.objects()){ASSERT_TRUE(doc.project->objects().contains(id));EXPECT_EQ(doc.project->object(id).name,o->name);}
        ++count;
    }
    EXPECT_GE(count,5u);
}
TEST_F(ImportWorkflowTest, LegacyProfileMigratesWithoutTrustingEditedCells) {
    auto source=file("legacy.csv");doc.CommitImport(preview({source},true));auto sheet=doc.WaitImport()->items[0].worksheet;
    auto old=doc.project->object(sheet);std::get<pl::Worksheet>(old.data).importLinks.clear();doc.Execute(doc.project->change("Legacy fixture",{old}));auto path=folder/"legacy.plotlab";doc.Save(path);doc.Open(path);
    const auto& links=std::get<pl::Worksheet>(doc.project->object(sheet).data).importLinks;ASSERT_EQ(links.size(),1u);const auto link=links.front().id;doc.RefreshImport(sheet,link);auto p=doc.WaitImport();ASSERT_TRUE(p->validated);EXPECT_TRUE(p->items[0].diff->localEdits);EXPECT_TRUE(p->items[0].diff->gridChanged);EXPECT_EQ(undo->GetUndoDepth(),0u);
    doc.CommitImport(p,true,true);auto r=doc.WaitImport();ASSERT_TRUE(r->items[0].diagnostics.empty());doc.RefreshImport(sheet,link);p=doc.WaitImport();EXPECT_TRUE(p->items[0].diff->unchanged);
}
TEST_F(ImportWorkflowTest, AcceptedAnalysesBecomeOutdatedAndUndoRestoresValidity) {
    auto source=file("analysis.csv","X,Y\n[V],[A]\n0,2\n1,5\n2,8\n3,11\n");doc.CommitImport(preview({source},true));auto sheet=doc.WaitImport()->items[0].worksheet;const auto columns=doc.project->children(sheet);const auto link=std::get<pl::Worksheet>(doc.project->object(sheet).data).importLinks[0].id;
    auto jobs=CreateRef<JobSystem>(CreateRef<EventBus>(),1);AnalysisController analysis(doc,jobs);pl::AnalysisRecipe fit;fit.id="reimport-fit";fit.worksheet=sheet;fit.xColumn=columns[0];fit.yColumn=columns[1];analysis.Submit(fit);ASSERT_EQ(analysis.Wait().stage,AnalysisStage::PreviewReady);analysis.Accept();auto outputs=analysis.Status().outputWorksheets;ASSERT_FALSE(outputs.empty());
    std::vector<pl::Object> legacy;for(auto id:outputs){auto o=doc.project->object(id);std::get<pl::Worksheet>(o.data).analysisInputs.clear();legacy.push_back(std::move(o));}doc.Execute(doc.project->change("Legacy analysis fixture",std::move(legacy)));auto old=folder/"legacy-analysis.plotlab";doc.Save(old);doc.Open(old);for(auto id:outputs)EXPECT_FALSE(std::get<pl::Worksheet>(doc.project->object(id).data).analysisInputs.empty());
    file("analysis.csv","X,Y\n[V],[A]\n0,20\n1,50\n2,80\n3,110\n");doc.RefreshImport(sheet,link);doc.CommitImport(doc.WaitImport());auto result=doc.WaitImport();ASSERT_TRUE(result->items[0].diagnostics.empty());for(auto id:outputs)EXPECT_TRUE(std::get<pl::Worksheet>(doc.project->object(id).data).analysisOutdated);EXPECT_EQ(analysis.Poll().stage,AnalysisStage::Stale);
    ASSERT_TRUE(undo->Undo());for(auto id:outputs)EXPECT_FALSE(std::get<pl::Worksheet>(doc.project->object(id).data).analysisOutdated);ASSERT_TRUE(undo->Redo());auto saved=folder/"outdated.plotlab";doc.Save(saved);doc.Open(saved);for(auto id:outputs)EXPECT_TRUE(std::get<pl::Worksheet>(doc.project->object(id).data).analysisOutdated);
}
TEST_F(ImportWorkflowTest, TypedInMemoryTablesStillImportWithoutFileProvenance) {
    auto table=std::make_shared<const pl::Table>(pl::CsvImporter{}.read("X,Y\n[V],[A]\n1,2\n3,4\n"));
    doc.Execute(pl::importTables(*doc.project,doc.project->root(),"Memory",{{"First",table},{"Second",table}},{pl::ImportDestination::AppendRows,0}));const auto book=doc.project->children(doc.project->root()).front(),sheet=doc.project->children(book).front();const auto& s=std::get<pl::Worksheet>(doc.project->object(sheet).data);EXPECT_TRUE(s.importLinks.empty());EXPECT_EQ(s.rows.size(),4u);EXPECT_EQ(doc.project->children(sheet).size(),2u);
}
TEST_F(ImportWorkflowTest, AppendRowsProtectsUnlinkedRowsAndTheirCellFormulas) {
    auto table=pl::CsvImporter{}.read("X,Y\n[V],[A]\n1,2\n3,4\n");doc.Execute(pl::importTable(*doc.project,doc.project->root(),"Manual data",table));const auto book=doc.project->children(doc.project->root()).front(),sheet=doc.project->children(book).front();auto columns=doc.project->children(sheet);
    doc.Execute(doc.project->setCellFormula(columns[1],0,"2+3"));doc.project->recompute().wait();const auto first=std::get<pl::Worksheet>(doc.project->object(sheet).data).rows.front();
    auto source=file("append.csv");ImportRequest request;request.paths={source};request.recipe=recipe;request.validate=true;request.placement={pl::ImportDestination::AppendRows,sheet};doc.ImportCommand(request);doc.CommitImport(doc.WaitImport());auto result=doc.WaitImport();ASSERT_TRUE(result->items[0].diagnostics.empty());const auto link=std::get<pl::Worksheet>(doc.project->object(sheet).data).importLinks.front().id;
    file("append.csv","X,Y\n[V],[A]\n1,20\n3,40\n");doc.RefreshImport(sheet,link);auto p=doc.WaitImport();EXPECT_FALSE(p->items[0].diff->localEdits);doc.CommitImport(p);result=doc.WaitImport();ASSERT_TRUE(result->items[0].diagnostics.empty());EXPECT_TRUE(std::get<pl::Column>(doc.project->object(columns[1]).data).cellFormulas.contains(first));
    file("append.csv","X,Y\n[V],[A]\n10,20\n30,40\n");doc.RefreshImport(sheet,link);p=doc.WaitImport();EXPECT_TRUE(p->items[0].diff->gridChanged);EXPECT_FALSE(p->items[0].diff->canApply);auto depth=undo->GetUndoDepth();doc.CommitImport(p,true,true);result=doc.WaitImport();EXPECT_FALSE(result->items[0].diagnostics.empty());EXPECT_EQ(undo->GetUndoDepth(),depth);EXPECT_EQ(std::get<pl::Worksheet>(doc.project->object(sheet).data).rows.size(),4u);
}
