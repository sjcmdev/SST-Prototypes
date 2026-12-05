#include "PlotLabDocument.hpp"
#include "TagsYaml.hpp"
#include <sst/plotlab/GraphTemplates.hpp>
#include <sst/plotlab/edges/ImportMetadataJson.hpp>
#include <gtest/gtest.h>
#include <fstream>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#pragma comment(lib,"Psapi.lib")
#endif
using namespace SST;
using namespace SST::Prototypes::PlotLab;
namespace {
class TagsTest:public testing::Test {
protected:
    Document doc{CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),CreateRef<EventBus>()};
    pl::Project& p=*doc.project;
    pl::Id folder=0,sheet=0,column=0,curve=0;
    void SetUp() override {
        folder=doc.Create(p.root(),0,"Folder");auto book=doc.Create(folder,1,"Book");sheet=doc.Create(book,2,"Sheet");column=doc.AddColumn(sheet);
        auto graph=doc.AddGraph(p.root(),sheet,0,column);curve=p.children(p.children(graph).front()).front();doc.undo->Clear();
    }
    void edit(pl::Id id,std::string name,std::optional<pl::MetadataValue> value,bool manual=true,std::string unit="") {
        pl::TagEdit edit;edit.target=id;pl::MetadataField f;f.name=std::move(name);f.units=std::move(unit);f.value=value;f.manual=manual;f.suppressed=!value;f.status=value?pl::MetadataStatus::Confirmed:pl::MetadataStatus::Missing;
        if(value)f.candidates.push_back({*value,"test","test",manual?pl::MetadataSource::Manual:pl::MetadataSource::FileStem});edit.fields.push_back(std::move(f));ASSERT_FALSE(doc.TagCommand(std::move(edit)).error);
    }
    void define(std::string name,std::string unit="",std::string role="",std::vector<pl::MetadataValue> values={}) {
        pl::TagEdit edit;edit.target=p.root();edit.definitions.push_back({{},std::move(name),std::move(unit),std::move(role),{},std::move(values)});ASSERT_FALSE(doc.TagCommand(std::move(edit)).error);
    }
    std::filesystem::path file(const char* name,const char* text) {
        const auto* evidence=std::getenv("PLOTINT1_RUN");const auto dir=(evidence?std::filesystem::path(evidence):std::filesystem::current_path())/"tag-fixtures";std::filesystem::create_directories(dir);const auto path=dir/std::filesystem::u8path(name);std::ofstream(path)<<text;return path;
    }
};
}
TEST_F(TagsTest, SourceInheritanceNullAndManualUndo) {
    edit(folder,"Probe",300.,true,"K");auto tag=pl::resolveTag(p,curve,"Probe");ASSERT_TRUE(tag.field.value);EXPECT_EQ(std::get<double>(*tag.field.value),300);EXPECT_TRUE(tag.inherited);EXPECT_EQ(tag.owner,folder);
    edit(p.root(),"Probe",100.,true,"K");EXPECT_EQ(std::get<double>(*pl::resolveTag(p,curve,"Probe").field.value),300);
    edit(curve,"Probe",{},true);EXPECT_EQ(pl::resolveTag(p,curve,"Probe").state,pl::TagState::Suppressed);EXPECT_TRUE(p.object(curve).tags.empty());
    ASSERT_TRUE(doc.undo->Undo());EXPECT_EQ(std::get<double>(*pl::resolveTag(p,curve,"Probe").field.value),300);ASSERT_TRUE(doc.undo->Redo());EXPECT_EQ(pl::resolveTag(p,curve,"Probe").state,pl::TagState::Suppressed);
    edit(p.root(),"Probe",999.,true,"K");EXPECT_EQ(pl::resolveTag(p,curve,"Probe").state,pl::TagState::Suppressed);
}
TEST_F(TagsTest, RolesUnitsConflictUnknownAndLeadingZeroes) {
    define("Thermal reading","degC","temperature");edit(folder,"Thermal reading",26.85,true,"degC");
    auto tag=pl::tagInUnit(pl::resolveTagRole(p,curve,"temperature"),"K");ASSERT_EQ(tag.state,pl::TagState::Resolved);EXPECT_NEAR(std::get<double>(*tag.field.value),300,1e-10);
    define("Second reading","K","temperature");edit(folder,"Second reading",300.,true,"K");EXPECT_EQ(pl::resolveTagRole(p,curve,"temperature").state,pl::TagState::Conflict);
    edit(column,"Second reading",{});EXPECT_EQ(pl::resolveTagRole(p,curve,"temperature").state,pl::TagState::Resolved);
    edit(folder,"Uncertain",12.,true,"quux");EXPECT_EQ(pl::resolveTag(p,curve,"Uncertain").state,pl::TagState::UnknownUnit);EXPECT_EQ(pl::resolveTag(p,curve,"Absent").state,pl::TagState::Missing);
    EXPECT_TRUE(pl::filterTags(p,{"Uncertain","K",pl::TagComparison::Greater,pl::MetadataValue{1.}}).empty());
    define("Canonical reading","K");edit(folder,"Canonical reading",26.85,true,"degC");EXPECT_FALSE(pl::filterTags(p,{"Canonical reading","",pl::TagComparison::Greater,pl::MetadataValue{299.}}).empty());
    define("No unit reading","","area");edit(folder,"No unit reading",.5);EXPECT_EQ(pl::resolveTagRole(p,curve,"area").state,pl::TagState::UnknownUnit);
    edit(folder,"No unit reading",std::string{"opaque"});EXPECT_EQ(pl::resolveTagRole(p,curve,"area").state,pl::TagState::InvalidType);
    edit(folder,"Run token",std::string{"001"});EXPECT_EQ(pl::tagText(pl::resolveTag(p,curve,"Run token")),"001");
    EXPECT_EQ(pl::batchPlotName(p,sheet,"{Run token}"),"001");
}
TEST_F(TagsTest, RenameKeepsStableIdSuggestionsAndWholeProjectUndo) {
    define("Device code");const auto id=pl::tagDefinition(p,"Device code")->id;edit(folder,"Device code",std::string{"001"});edit(column,"Device code",std::string{"002"});
    EXPECT_EQ(pl::tagSuggestions(p,"Device code").size(),2u);EXPECT_FALSE(pl::similarTagNames(p,"device code").empty());
    EXPECT_FALSE(pl::similarTagValues(p,"Device code","003").empty());EXPECT_TRUE(pl::similarTagValues(p,"Device code","other").empty());
    pl::TagEdit edit;edit.target=folder;edit.rename={{"Device code","Contact code"}};const auto before=doc.undo->GetUndoDepth();ASSERT_FALSE(doc.TagCommand(edit).error);
    EXPECT_EQ(doc.undo->GetUndoDepth(),before+1);EXPECT_EQ(pl::tagDefinition(p,"Contact code")->id,id);EXPECT_EQ(pl::tagText(pl::resolveTag(p,column,id)),"002");
    EXPECT_EQ(pl::resolveTag(p,column,"Device code").state,pl::TagState::Missing);ASSERT_TRUE(doc.undo->Undo());EXPECT_NE(pl::tagDefinition(p,"Device code"),nullptr);
}
TEST_F(TagsTest, YamlPreviewExplicitApplyManualWinsSaveAndAtomicErrors) {
    define("Thermal reading","K","temperature");edit(folder,"Thermal reading",290.,false,"K");
    const auto path=file("tag-\u017c\u00f3\u0142\u0107.yaml","define:\n  Thermal reading: {unit: K, use_as: temperature}\n  Review: {values: [OK, rejected], ask: new project}\ntags:\n  Thermal reading: 300 K\n  Run token: 001\n  Review: OK\n");
    auto preview=PreviewTagsYaml(p,folder,path);ASSERT_EQ(preview.rows.size(),3u);EXPECT_EQ(std::get<double>(*pl::resolveTag(p,curve,"Thermal reading").field.value),290);
    const auto depth=doc.undo->GetUndoDepth();ASSERT_FALSE(doc.TagCommand(preview.edit).error);EXPECT_EQ(doc.undo->GetUndoDepth(),depth+1);EXPECT_EQ(std::get<double>(*pl::resolveTag(p,curve,"Thermal reading").field.value),300);EXPECT_EQ(pl::tagText(pl::resolveTag(p,curve,"Run token")),"001");
    edit(folder,"Thermal reading",310.,true,"K");preview=PreviewTagsYaml(p,folder,path);EXPECT_EQ(std::get<double>(*preview.rows.front().after.field.value),310);
    const auto saved=file("saved.yaml","");SaveTagsYaml(preview,saved);auto round=PreviewTagsYaml(p,folder,saved);EXPECT_EQ(round.rows.front().after.field.value,preview.rows.front().after.field.value);
    ASSERT_FALSE(doc.TagCommand(preview.edit).error);EXPECT_EQ(std::get<double>(*pl::resolveTag(p,curve,"Thermal reading").field.value),310);
    const auto revision=p.revision();EXPECT_THROW(PreviewTagsYaml(p,folder,file("bad.yaml","tags: {Review: maybe}\n")),std::invalid_argument);EXPECT_EQ(p.revision(),revision);
    EXPECT_THROW(PreviewTagsYaml(p,folder,file("duplicate.yaml","tags: {x: 1, x: 2}\n")),std::invalid_argument);EXPECT_EQ(p.revision(),revision);
    EXPECT_THROW(PreviewTagsYaml(p,folder,file("unsupported.yaml","unknown_rules: {}\n")),std::invalid_argument);
}
TEST_F(TagsTest, SourceSegmentsStayDistinctAndManualSurvivesReimport) {
    auto object=p.object(sheet);auto& s=std::get<pl::Worksheet>(object.data);s.importLinks.clear();
    for(unsigned i=0;i<2;++i){pl::ImportLink link;link.id=p.reserveId();link.path=link.originalPath="fixture.dat";link.block="table";link.fingerprint="fixture";link.firstRow=i*5;link.rowCount=5;link.columns.push_back({column});pl::MetadataField f;f.name="Thermal reading";f.units="K";f.value=290.+i*10;f.status=pl::MetadataStatus::Extracted;link.metadata.push_back(f);s.importLinks.push_back(link);}
    doc.Execute(p.change("Sources",{object}));EXPECT_EQ(pl::resolveTag(p,curve,"Thermal reading").state,pl::TagState::Conflict);
    EXPECT_EQ(std::get<double>(*pl::resolveTag(p,column,"Thermal reading",0).field.value),290);EXPECT_EQ(std::get<double>(*pl::resolveTag(p,column,"Thermal reading",5).field.value),300);
    edit(column,"Thermal reading",310.,true,"K");object=p.object(sheet);for(auto& link:std::get<pl::Worksheet>(object.data).importLinks)link.metadata.front().value=900.;doc.Execute(p.change("Re-import source candidates",{object}));
    EXPECT_EQ(std::get<double>(*pl::resolveTag(p,column,"Thermal reading").field.value),310);
}
TEST_F(TagsTest, ProjectRoundtripAndOldProjectsUnchanged) {
    const auto legacy=p.toJson();auto old=pl::Project::fromJson(legacy);EXPECT_EQ(old.toJson(),legacy);
    define("Device code");edit(folder,"Device code",std::string{"001"});auto saved=pl::Project::fromJson(p.toJson());EXPECT_EQ(saved.toJson(),p.toJson());EXPECT_EQ(pl::tagText(pl::resolveTag(saved,curve,"Device code")),"001");
}
TEST_F(TagsTest, LegacyWorksheetOverrideIsPreservedOnce) {
    auto object=p.object(sheet);pl::ImportLink link;link.id=p.reserveId();link.path=link.originalPath="fixture.dat";link.fingerprint="fixture";link.columns.push_back({column});
    pl::MetadataField field;field.name="Device code";field.value=std::string{"001"};field.status=pl::MetadataStatus::Extracted;link.metadata.push_back(field);std::get<pl::Worksheet>(object.data).importLinks.push_back(link);doc.Execute(p.change("Legacy source",{object}));
    auto json=nlohmann::json::parse(p.toJson());json["version"]=12;field.value=std::string{"002"};
    for(auto& o:json["objects"])if(o["id"]==sheet)o["importMetadata"]=pl::edges::metadataJson({field});
    auto migrated=pl::Project::fromJson(json.dump());EXPECT_EQ(migrated.object(sheet).tags.size(),1u);EXPECT_EQ(pl::tagText(pl::resolveTag(migrated,column,"Device code")),"002");
    auto reopened=pl::Project::fromJson(migrated.toJson());EXPECT_EQ(reopened.toJson(),migrated.toJson());EXPECT_EQ(reopened.object(sheet).tags.size(),1u);
}
TEST_F(TagsTest, TagLegendsFollowSourceAndSurviveTemplateFiles) {
    edit(folder,"Run token",std::string{"001"});pl::TagEdit request;request.target=curve;request.legendPattern="Run {Run token}";ASSERT_FALSE(doc.TagCommand(request).error);
    EXPECT_EQ(pl::legendLabel(p,curve),"Run 001");const auto graph=p.object(p.object(curve).parent).parent;
    auto snapshot=pl::captureGraphTemplate(p,graph);const auto path=file("tag-template.json","");std::filesystem::remove(path);pl::saveGraphTemplate(snapshot,path);auto saved=pl::loadGraphTemplate(path);
    EXPECT_EQ(saved.version(),4u);ASSERT_EQ(saved.layers.front().series.size(),1u);EXPECT_EQ(saved.layers.front().series.front().legendTagPattern,"Run {Run token}");
    auto operation=saved.instantiate(p,p.root(),sheet,pl::mapGraphTemplate(p,sheet,saved).columns,{});doc.Execute(std::move(operation));
    edit(column,"Run token",std::string{"002"});EXPECT_EQ(pl::legendLabel(p,curve),"Run 002");edit(column,"Run token",{});EXPECT_EQ(pl::legendLabel(p,curve),"[Missing / conflicting tag] Run {Run token}");
}
TEST_F(TagsTest, RealR084ImportRenameAndReimportKeepSourceIdentity) {
    define("Thermal reading","K","temperature");
    const auto path=std::filesystem::path(__FILE__).parent_path()/"fixtures/pltag1/054_#R084_97C-B_Og002_3_REL15min_T300K_IVD.dat";
    pl::ImportRecipe recipe;recipe.options.delimiter='\t';recipe.options.header=pl::RowMode::Absent;recipe.options.units=pl::RowMode::Absent;recipe.mapping={{"C1","C1","",pl::Role::X},{"C2","C2","",pl::Role::Y},{"C3","C3","",pl::Role::Y}};
    pl::MetadataRule rule;rule.id="fixture.thermal";rule.field="Thermal reading";rule.units="K";rule.token=6;rule.prefix="T";rule.suffix="K";rule.numeric=true;recipe.variables.push_back(rule);
    auto plan=pl::planImportFile(path,recipe);ASSERT_TRUE(plan.ready())<<(plan.diagnostics.empty()?"":plan.diagnostics.front().message);doc.Execute(pl::importTables(p,folder,"Real sample",{{"Measured",plan.table}}));
    pl::Id measured=0;for(const auto& [id,o]:p.objects())if(const auto* sheet=std::get_if<pl::Worksheet>(&o->data);sheet && !sheet->importLinks.empty())measured=id;ASSERT_NE(measured,0);
    const auto source=std::get<pl::Worksheet>(p.object(measured).data).importLinks.front().id;
    const auto id=pl::tagDefinition(p,"Thermal reading")->id;
    EXPECT_EQ(std::get<double>(*pl::resolveTagRole(p,measured,"temperature").field.value),300);
    pl::TagEdit rename;rename.target=folder;rename.rename={{"Thermal reading","Measured heat"}};ASSERT_FALSE(doc.TagCommand(rename).error);
    EXPECT_TRUE(pl::diffImport(p,measured,source,plan).unchanged);edit(measured,"Measured heat",310.,true,"K");
    auto table=std::make_shared<pl::Table>(*plan.table);table->metadata.front().value=320.;plan.table=table;
    doc.Execute(pl::refreshImport(p,measured,source,plan));EXPECT_EQ(std::get<double>(*pl::resolveTagRole(p,measured,"temperature").field.value),310);
    EXPECT_EQ(pl::tagDefinition(p,"Measured heat")->id,id);EXPECT_EQ(std::get<pl::Worksheet>(p.object(measured).data).importLinks.front().metadata.front().name,"Measured heat");
}
TEST(TagsScaling, FilterFolderEditUndoAndRam) {
    for(unsigned n:{1000,5000,10000}) {
        Document doc{CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),CreateRef<EventBus>()};auto& p=*doc.project;
        const auto folder=doc.Create(p.root(),0,"Folder");std::vector<pl::Object> objects;for(unsigned i=0;i<n;++i)objects.push_back({p.reserveId(),folder,"Object",0,pl::Folder{}});doc.Execute(p.change("Fixture",std::move(objects)));doc.undo->Clear();
        const auto set=[&](double value){pl::TagEdit edit;edit.target=folder;pl::MetadataField f;f.name="Probe";f.value=value;f.manual=true;f.status=pl::MetadataStatus::Confirmed;edit.fields={f};return doc.TagCommand(std::move(edit));};
        ASSERT_FALSE(set(0).error);doc.undo->Clear();
        for(unsigned repetition=0;repetition<10;++repetition) {
            const auto time=[](auto operation){const auto start=std::chrono::steady_clock::now();operation();return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();};
            std::vector<pl::Id> found;const auto filter=time([&]{found=pl::filterTags(p,{"Probe","",pl::TagComparison::Equal,pl::MetadataValue{0.}});});ASSERT_EQ(found.size(),n+1);
            DataResult result;const auto edit=time([&]{result=set(1);});ASSERT_FALSE(result.error);ASSERT_EQ(std::get<double>(*pl::resolveTag(p,p.objects().rbegin()->first,"Probe").field.value),1);
            bool undone=false;const auto undo=time([&]{undone=bool(doc.undo->Undo());});ASSERT_TRUE(undone);ASSERT_EQ(std::get<double>(*pl::resolveTag(p,p.objects().rbegin()->first,"Probe").field.value),0);
            std::size_t working=0,privateBytes=0;
#ifdef _WIN32
            PROCESS_MEMORY_COUNTERS_EX memory{};memory.cb=sizeof(memory);ASSERT_TRUE(GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),sizeof(memory)));working=memory.WorkingSetSize;privateBytes=memory.PrivateUsage;
#endif
            if(repetition)std::printf("TAG_SCALE,%u,%u,%.6f,%.6f,%.6f,%zu,%zu\n",n,repetition,filter,edit,undo,working,privateBytes);
        }
    }
}
