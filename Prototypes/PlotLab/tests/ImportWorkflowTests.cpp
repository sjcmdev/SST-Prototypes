#include "PlotLabDocument.hpp"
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
    auto p=preview({good,large});ASSERT_TRUE(p->items[1].plan->ready());EXPECT_FALSE(p->validated);EXPECT_FALSE(p->items[1].plan->fullyValidated);EXPECT_LE(std::get<std::vector<double>>(p->items[1].plan->table->columns[0].values).size(),512u);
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
TEST_F(ImportWorkflowTest, HzbSixteenFilesAllValuesMetadataAndOneWorkbook) {
    const auto fixture=std::filesystem::path(std::getenv("SST_JFM_GUI_HZB")?std::getenv("SST_JFM_GUI_HZB"):"D:/SJCM/01_SemiconductorStudio/tools/ui-test/testdata/jfm/HZB");
    ASSERT_TRUE(std::filesystem::is_directory(fixture));recipe=pl::hzbImportRecipe();auto p=preview({fixture},true);ASSERT_EQ(p->items.size(),16u);
    std::set<int> temperatures;std::size_t cells=0;
    for(const auto& item:p->items) {
        ASSERT_TRUE(item.plan->ready())<<item.plan->path;const auto& t=*item.plan->table;ASSERT_EQ(t.columns.size(),3u);ASSERT_EQ(t.metadata.size(),3u);
        EXPECT_EQ(std::get<std::string>(*t.metadata[0].value),"HZB25");temperatures.insert(static_cast<int>(std::get<double>(*t.metadata[1].value)));EXPECT_EQ(std::get<std::string>(*t.metadata[2].value),"L0");
        for(const auto& column:t.columns){EXPECT_TRUE(column.units.empty());ASSERT_EQ(std::get<std::vector<double>>(column.values).size(),301u);}
        std::ifstream source(std::filesystem::u8path(item.plan->path));for(std::size_t row=0;row<301;++row)for(std::size_t column=0;column<3;++column){double expected;ASSERT_TRUE(bool(source>>expected));EXPECT_NEAR(std::get<std::vector<double>>(t.columns[column].values)[row],expected,std::abs(expected)*2e-15);++cells;}
        double extra;EXPECT_FALSE(bool(source>>extra));
    }
    EXPECT_EQ(cells,14448u);EXPECT_EQ(temperatures,(std::set<int>{181,191,201,209,217,227,237,247,257,267,277,286,296,306,321,330}));
    doc.CommitImport(p);auto r=doc.WaitImport();ASSERT_NE(r->items[0].workbook,0u);const auto book=r->items[0].workbook;EXPECT_EQ(doc.project->children(book).size(),16u);EXPECT_EQ(doc.project->children(doc.project->root()).size(),1u);EXPECT_EQ(undo->GetUndoDepth(),1u);
    ASSERT_TRUE(undo->Undo());EXPECT_EQ(doc.project->objects().size(),1u);ASSERT_TRUE(undo->Redo());EXPECT_EQ(doc.project->children(book).size(),16u);
    const auto projectFile=folder/"hzb.plotlab";doc.Save(projectFile);doc.Open(projectFile);EXPECT_EQ(std::get<pl::Worksheet>(doc.project->object(r->items[0].worksheet).data).importMetadata,p->items[0].plan->table->metadata);EXPECT_EQ(doc.ImportRecipeHistory().size(),1u);
}
TEST_F(ImportWorkflowTest, ProfileRoundTripKeepsVersionRulesResolutionsAndUnknownUnits) {
    auto r=pl::hzbImportRecipe();r.name="User HZB";r.version="7";r.resolutions.push_back({"sample.dat","temperature","hzb.temperature","Reviewed filename",{}});
    auto path=folder/"hzb.plotimport.json";SaveImportPresets(path,{{r.name,r}});auto loaded=LoadImportPresets(path);EXPECT_EQ(loaded.at(r.name),r);EXPECT_TRUE(loaded.at(r.name).variables[1].units.empty());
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
    plan=pl::planImport("181,5\n1,2;2,3;3,4\n","sample.dat","Decimal",recipe);ASSERT_TRUE(plan.ready());EXPECT_EQ(std::get<double>(*plan.table->metadata[0].value),181.5);EXPECT_DOUBLE_EQ(std::get<std::vector<double>>(plan.table->columns[0].values)[0],1.2);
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
