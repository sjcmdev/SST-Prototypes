#include "PlotLabDocument.hpp"
#include <gtest/gtest.h>
#include <fstream>
#include <cstdlib>
#include <thread>
#include <iostream>
#include <nlohmann/json.hpp>
using namespace SST;
using namespace SST::Prototypes::PlotLab;
namespace {
class FolderImportTest:public testing::Test {
protected:
    Document doc{CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),CreateRef<EventBus>()};
    std::filesystem::path root;
    pl::ImportRecipe recipe;
    void SetUp() override {
        const auto evidence=std::getenv("PLOTINT1_RUN");
        root=(evidence?std::filesystem::path(evidence):std::filesystem::current_path())/"folder-tests"/std::to_string(doc.project->id());
        std::filesystem::create_directories(root);
        recipe.mapping={{"X","X","V",pl::Role::X},{"Y","Y","A",pl::Role::Y}};
    }
    void write(std::string path,std::string text="X\tY\nV\tA\n1\t2\n3\t4\n") {auto target=root/std::filesystem::u8path(path);std::filesystem::create_directories(target.parent_path());std::ofstream(target)<<text;}
    std::shared_ptr<const ImportResult> preview(bool full=true) {ImportRequest r;r.paths={root};r.recipe=recipe;r.validate=full;doc.ImportCommand(std::move(r));return doc.WaitImport();}
    std::shared_ptr<const ImportResult> commit(std::shared_ptr<const ImportResult> p) {doc.CommitImport(p);auto r=doc.WaitImport();for(const auto& item:r->items)for(const auto& error:item.diagnostics)std::cerr<<error.message<<"\n";return r;}
    const pl::MetadataField& field(const ImportItemResult& item,std::string name) {
        const auto& fields=item.plan->parsedPreview.metadata;auto it=std::find_if(fields.begin(),fields.end(),[&](const auto& f){return f.name==name;});if(it==fields.end())throw std::runtime_error("Missing field "+name);return *it;
    }
};
}
TEST_F(FolderImportTest, TreeRulesUnreadNullExtensionlessAndOneUndo) {
    write("tags.yaml","define:\n  Probe: {unit: K, use_as: temperature}\ntags: {Phase: before, Inherited: yes}\nnames: ['{Device}_P{Probe}K_*dark', '{Device}_P{Probe}K']\nfiles:\n  '*.dat': {Label: first}\n  'after/**': {Phase: after, Label: last}\n  '/only.dat': {RootOnly: yes}\nignore: ['Analysis/**', '*.bak']\n");
    write("before/a_P290K.dat");write("after/a_P290K.dat");write("after/a_P290K_+blueLED100_dark.dat");write("deep/Analysis/skipped.dat");write("after/hidden.bak");write("plain");
    write("after/tags.yaml","tags: {Inherited: null}\n");std::filesystem::create_directories(root/"empty");
    auto p=preview();ASSERT_EQ(p->items.size(),4u);ASSERT_TRUE(p->validated);EXPECT_EQ(doc.project->objects().size(),1u);
    bool unread=false,suppressed=false;
    for(const auto& item:p->items){if(!item.plan->unreadName.empty()){EXPECT_EQ(item.plan->unreadName,"+blueLED100_");unread=true;}if(item.plan->path.find("after")!=std::string::npos){EXPECT_EQ(std::get<std::string>(*field(item,"Phase").value),"after");EXPECT_EQ(std::get<std::string>(*field(item,"Label").value),"last");suppressed=field(item,"Inherited").suppressed;}}
    EXPECT_TRUE(unread);EXPECT_TRUE(suppressed);
    auto result=commit(p);for(const auto& item:result->items){ASSERT_NE(item.worksheet,0u);auto folder=doc.project->object(item.workbook).parent;EXPECT_EQ(std::get<pl::Folder>(doc.project->object(folder).data).sourceDirectory,Path(std::filesystem::u8path(item.plan->path).parent_path()).Utf8());}
    bool empty=false;for(const auto& [id,o]:doc.project->objects())empty|=o->name=="empty" && std::holds_alternative<pl::Folder>(o->data);EXPECT_TRUE(empty);
    EXPECT_EQ(doc.undo->GetUndoDepth(),1u);ASSERT_TRUE(doc.undo->Undo());EXPECT_EQ(doc.project->objects().size(),1u);ASSERT_TRUE(doc.undo->Redo());
    const auto saved=root/"roundtrip.plotlab";doc.Save(saved);auto loaded=pl::Project::load(saved);auto a=nlohmann::json::parse(loaded.toJson()),b=nlohmann::json::parse(doc.project->toJson());
    for(auto* value:{&a,&b})for(auto& object:(*value)["objects"])if(object.contains("importLinks"))for(auto& link:object["importLinks"]){auto path=link["path"].get<std::string>();std::replace(path.begin(),path.end(),char(92),'/');link["path"]=path;}
    EXPECT_EQ(a,b);
}
TEST_F(FolderImportTest, ChildNamesReplaceParentAnchoringAndPerFileDecimal) {
    write("tags.yaml","define: {Reading: {unit: K, use_as: temperature}}\nnames: ['old_{Reading}']\nfiles: {'/old_*.dat': {RootOnly: yes}, '*.dat': {Level: root}}\nignore: ['*.skip']\n");
    write("old_300.dat");write("child/tags.yaml","names: ['new_{Reading}K.dat']\nfiles: {'*.dat': {Level: child}}\nignore: ['*.tmp']\n");
    write("child/new_300,5K.dat","X\tY\nV\tA\n1,5\t2,5\n");write("child/old_300.dat");write("child/foo.skip");write("child/foo.tmp");
    auto p=preview();ASSERT_EQ(p->items.size(),3u);ASSERT_TRUE(p->validated);
    for(const auto& item:p->items)if(item.plan->path.find("new_")!=std::string::npos){EXPECT_DOUBLE_EQ(std::get<double>(*field(item,"Reading").value),300.5);EXPECT_DOUBLE_EQ(std::get<std::vector<double>>(item.plan->table->columns[0].values())[0],1.5);EXPECT_EQ(item.plan->parsedPreview.source.at("decimal"),",");}
    for(const auto& item:p->items)if(item.plan->path.find("child")!=std::string::npos){EXPECT_EQ(std::get<std::string>(*field(item,"Level").value),"child");EXPECT_TRUE(std::none_of(item.plan->parsedPreview.metadata.begin(),item.plan->parsedPreview.metadata.end(),[](const auto& f){return f.name=="RootOnly";}));if(item.plan->path.find("old_")!=std::string::npos)EXPECT_TRUE(item.plan->namePattern.empty());}
}
TEST_F(FolderImportTest, BrokenYamlReportsPathLineAndPublishesNothing) {
    write("good.dat");write("deep/tags.yaml","tags:\n  Bad: [\n");auto p=preview();ASSERT_FALSE(p->items.front().diagnostics.empty());auto error=p->items.front().diagnostics.front().message;
    EXPECT_NE(error.find("tags.yaml:"),error.npos);EXPECT_NE(error.find(":3:"),error.npos);EXPECT_EQ(doc.project->objects().size(),1u);EXPECT_EQ(doc.undo->GetUndoDepth(),0u);
}
TEST_F(FolderImportTest, SameConflictGroupResolvedOnceYamlWinsWithoutQuestion) {
    write("tags.yaml","define: {Reading: {unit: K, use_as: temperature}}\nnames: ['{Device}_{Reading}K']\n");
    write("one_300K.dat","Sensor: 301\nX\tY\nV\tA\n1\t2\n");write("two_300K.dat","Sensor: 301\nX\tY\nV\tA\n1\t2\n");
    recipe.preambleLines=1;pl::MetadataRule r;r.id="header-sensor";r.field="Reading";r.source=pl::MetadataSource::HeaderKey;r.key="Sensor";r.units="K";r.numeric=true;recipe.variables.push_back(r);
    auto p=preview();ASSERT_EQ(p->items.size(),2u);ASSERT_FALSE(p->items.front().plan->ready());ASSERT_EQ(p->items[0].plan->conflictGroups.size(),1u);EXPECT_EQ(p->items[0].plan->conflictGroups,p->items[1].plan->conflictGroups);
    recipe.resolutions.push_back({p->items[0].plan->conflictGroups.front().second,"Reading","header-sensor","Use header for this difference group",{}});
    p=preview();ASSERT_TRUE(p->validated);for(const auto& item:p->items)EXPECT_EQ(std::get<double>(*field(item,"Reading").value),301);
    recipe.resolutions.clear();write("tags.yaml","define: {Reading: {unit: K, use_as: temperature}}\nnames: ['{Device}_{Reading}K']\ntags: {Reading: 302 K}\n");
    p=preview();ASSERT_TRUE(p->validated);for(const auto& item:p->items){EXPECT_EQ(std::get<double>(*field(item,"Reading").value),302);EXPECT_EQ(field(item,"Reading").candidates.size(),3u);EXPECT_TRUE(item.plan->conflictGroups.empty());}
}
TEST_F(FolderImportTest, ErrorsAreIndependentCancelAndYamlChangeGuard) {
    write("good.dat");write("bad.dat","not a table\n");auto p=preview();ASSERT_TRUE(p->validated);auto result=commit(p);EXPECT_EQ(doc.undo->GetUndoDepth(),1u);unsigned good=0,bad=0;for(const auto& item:result->items){good+=item.worksheet!=0;bad+=!item.plan->ready();}EXPECT_EQ(good,1u);EXPECT_EQ(bad,1u);
    doc.undo->Undo();p=preview();doc.CommitImport(p);doc.CancelImport();result=doc.WaitImport();EXPECT_TRUE(result->cancelled);EXPECT_EQ(doc.project->objects().size(),1u);
    p=preview();write("tags.yaml","tags: {Review: changed}\n");result=commit(p);EXPECT_EQ(doc.project->objects().size(),1u);
}
TEST_F(FolderImportTest, ReimportUpdatesChangedFileKeepsIdsManualAndNoopUndo) {
    write("tags.yaml","names: ['{Device}']\n");write("one.dat");write("two.dat");auto result=commit(preview());ASSERT_EQ(result->items.size(),2u);auto sheet=result->items[0].worksheet;ASSERT_NE(sheet,0u);
    const auto count=doc.project->objects().size(),depth=doc.undo->GetUndoDepth();auto again=commit(preview());EXPECT_EQ(doc.project->objects().size(),count);EXPECT_EQ(doc.undo->GetUndoDepth(),depth);for(const auto& item:again->items){EXPECT_TRUE(item.reused);ASSERT_TRUE(item.diff);EXPECT_TRUE(item.diff->unchanged);}
    pl::TagEdit edit;edit.target=sheet;pl::MetadataField f;f.name="Device";f.value=std::string{"manual"};f.status=pl::MetadataStatus::Confirmed;f.manual=true;edit.fields.push_back(f);ASSERT_FALSE(doc.TagCommand(edit).error);
    write("one.dat","X\tY\nV\tA\n1\t8\n3\t9\n");auto changed=commit(preview());EXPECT_EQ(changed->items[0].worksheet,sheet);EXPECT_EQ(doc.project->objects().size(),count);EXPECT_EQ(pl::tagText(pl::resolveTag(*doc.project,sheet,"Device")),"manual");
    auto column=doc.project->children(sheet).back();EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc.project->object(column).data).values())[0],8);ASSERT_TRUE(doc.undo->Undo());EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc.project->object(column).data).values())[0],2);
}

TEST_F(FolderImportTest, MultipleNameAndYamlFieldsKeepTheirIdentityOnReimport) {
    write("tags.yaml","names: ['{Device}_{Contact}']\ntags: {Stage: before, Extra: yes}\n");write("one_001.dat");
    auto result=commit(preview());ASSERT_NE(result->items[0].worksheet,0u);auto sheet=result->items[0].worksheet;
    auto folder=doc.project->object(doc.project->object(result->items[0].workbook).parent);folder.name="Renamed";folder.longName="Owner description";doc.Execute(doc.project->change("Edit folder description",{folder}));
    const auto count=doc.project->objects().size();auto depth=doc.undo->GetUndoDepth();auto again=commit(preview());EXPECT_EQ(doc.project->objects().size(),count);EXPECT_EQ(doc.project->object(folder.id).longName,"Owner description");ASSERT_TRUE(again->items[0].diff);EXPECT_TRUE(again->items[0].diff->unchanged);EXPECT_EQ(doc.undo->GetUndoDepth(),depth);
    const auto& link=std::get<pl::Worksheet>(doc.project->object(sheet).data).importLinks.front();doc.RefreshImport(sheet,link.id);auto single=doc.WaitImport();ASSERT_TRUE(single->validated);EXPECT_EQ(std::get<std::string>(*field(single->items.front(),"Contact").value),"001");commit(single);EXPECT_EQ(doc.undo->GetUndoDepth(),depth);
    EXPECT_EQ(pl::tagText(pl::resolveTag(*doc.project,sheet,"Device")),"one");EXPECT_EQ(pl::tagText(pl::resolveTag(*doc.project,sheet,"Contact")),"001");EXPECT_EQ(pl::tagText(pl::resolveTag(*doc.project,sheet,"Stage")),"before");EXPECT_EQ(pl::tagText(pl::resolveTag(*doc.project,sheet,"Extra")),"yes");
}

TEST_F(FolderImportTest, CancelPreparedFolderReturnsNoPublishedIds) {
    write("one.dat");write("two.dat");auto p=preview();doc.CommitImport(p);std::this_thread::sleep_for(std::chrono::milliseconds(100));doc.CancelImport();auto result=doc.WaitImport();ASSERT_TRUE(result->cancelled);EXPECT_EQ(doc.project->objects().size(),1u);EXPECT_EQ(doc.undo->GetUndoDepth(),0u);for(const auto& item:result->items){EXPECT_EQ(item.workbook,0u);EXPECT_EQ(item.worksheet,0u);}
}
