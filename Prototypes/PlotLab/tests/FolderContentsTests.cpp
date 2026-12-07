#include "PlotLabWorkspace.hpp"
#include <gtest/gtest.h>
#include <imgui_internal.h>
#include <fstream>
#include <set>

using namespace SST;
using namespace SST::Prototypes::PlotLab;
namespace {
class FolderContentsTest:public testing::Test {
protected:
    Ref<UndoStack> undo=CreateRef<UndoStack>();
    Ref<Document> doc=CreateRef<Document>(CreateRef<CommandRegistry>(),undo,CreateRef<EventBus>());
    pl::Id root=doc->project->root();
    void Tag(pl::Id id,std::string value) {
        pl::TagEdit edit;edit.target=id;pl::MetadataField field;field.name="Review state";field.value=std::move(value);
        field.status=pl::MetadataStatus::Confirmed;field.manual=true;edit.fields.push_back(std::move(field));
        ASSERT_FALSE(doc->TagCommand(std::move(edit)).error);
    }
    pl::SavedTagView View(pl::Id folder=0) {pl::SavedTagView view;view.name="Accepted";view.folder=folder?folder:root;view.filter.key="Review state";view.filter.value=std::string{"OK"};return view;}
};
TEST_F(FolderContentsTest, BatchRenameMoveDeleteUndoRestoresDependenciesAndIds) {
    const auto folder=doc->Create(root,0,"Series"),other=doc->Create(root,0,"Archive");
    doc->Execute(pl::importTable(*doc->project,folder,"Book",pl::CsvImporter{}.read("X,Y\n1,2\n2,4\n")));
    const auto book=doc->project->children(folder).front(),sheet=doc->project->children(book).front();const auto columns=doc->project->children(sheet);
    const auto graph=doc->AddGraph(folder,sheet,columns[0],columns[1]),curve=doc->project->children(doc->project->children(graph).front()).front();
    const auto note=doc->Create(folder,8,"Lab notes");doc->SetNote(note,"Raw samples retained.");undo->Clear();
    doc->Rename(book,"Book renamed");ASSERT_TRUE(undo->Undo());EXPECT_EQ(doc->project->object(book).name,"Book");ASSERT_TRUE(undo->Redo());
    auto depth=undo->GetUndoDepth();doc->MoveObjects({book,graph,note},other);EXPECT_EQ(undo->GetUndoDepth(),depth+1);
    EXPECT_EQ(pl::folderContents(*doc->project,folder).size(),0u);EXPECT_EQ(pl::folderContents(*doc->project,other).size(),3u);
    ASSERT_TRUE(undo->Undo());EXPECT_EQ(doc->project->object(book).parent,folder);EXPECT_EQ(doc->project->object(note).parent,folder);
    doc->DeleteObjects({book,note});EXPECT_FALSE(doc->project->objects().contains(curve));EXPECT_FALSE(doc->project->objects().contains(note));
    ASSERT_TRUE(undo->Undo());EXPECT_EQ(doc->project->children(sheet),columns);EXPECT_TRUE(doc->project->objects().contains(curve));EXPECT_EQ(std::get<pl::Note>(doc->project->object(note).data).text,"Raw samples retained.");
    const auto revision=doc->project->revision();
    EXPECT_THROW(doc->Rename(book," "),std::invalid_argument);
    EXPECT_THROW(doc->Create(root,8," "),std::invalid_argument);
    EXPECT_THROW(doc->MoveObjects({folder},folder),std::invalid_argument);
    EXPECT_THROW(doc->MoveObjects({root},other),std::invalid_argument);
    EXPECT_THROW(doc->MoveObjects({book,root},other),std::invalid_argument);EXPECT_EQ(doc->project->revision(),revision);
    const auto child=doc->Create(folder,0,"Child");EXPECT_THROW(doc->MoveObjects({folder},child),std::invalid_argument);
    doc->MoveObjects({folder,book},other);EXPECT_EQ(doc->project->object(book).parent,folder);EXPECT_EQ(doc->project->object(folder).parent,other);
}
TEST_F(FolderContentsTest, SavedViewFollowsTagsDefinitionRenameAndPersistence) {
    const auto folder=doc->Create(root,0,"Series"),note=doc->Create(folder,8,"Accepted note"),other=doc->Create(root,8,"Rejected note");
    Tag(note,"OK");Tag(other,"rejected");const auto view=doc->SaveTagView(View());
    auto rows=pl::folderContents(*doc->project,root,view);ASSERT_EQ(rows.size(),1u);EXPECT_EQ(rows[0].id,note);
    Tag(other,"OK");EXPECT_EQ(pl::folderContents(*doc->project,root,view).size(),2u);
    pl::TagEdit rename;rename.target=root;rename.rename={{"Review state","Decision"}};ASSERT_FALSE(doc->TagCommand(rename).error);
    EXPECT_EQ(pl::folderContents(*doc->project,root,view).size(),2u);
    const auto path=std::filesystem::temp_directory_path()/("plfolder1-"+std::to_string(doc->project->id())+".plotlab");
    doc->SetNote(note,"Save/reopen preserves notes");doc->EnterSubproject(folder);doc->Save(path);
    Document loaded(CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),CreateRef<EventBus>());loaded.Open(path);
    EXPECT_EQ(pl::savedTagViews(*loaded.project).front().id,view);EXPECT_EQ(pl::enteredFolder(*loaded.project),folder);
    EXPECT_EQ(pl::folderContents(*loaded.project,root,view).size(),2u);EXPECT_EQ(std::get<pl::Note>(loaded.project->object(note).data).text,"Save/reopen preserves notes");
    pl::TagEdit edit;edit.target=note;pl::MetadataField field;field.name="Decision";field.manual=true;field.suppressed=true;edit.fields.push_back(field);
    ASSERT_FALSE(loaded.TagCommand(edit).error);EXPECT_EQ(pl::folderContents(*loaded.project,root,view).size(),1u);
    doc->RemoveTagView(view);EXPECT_TRUE(pl::savedTagViews(*doc->project).empty());ASSERT_TRUE(undo->Undo());EXPECT_EQ(pl::savedTagViews(*doc->project).front().id,view);
    std::filesystem::remove(path);
}
TEST_F(FolderContentsTest, ViewMapsMatchedSheetAndColumnToBookAndRejectsInvalidFilters) {
    doc->Execute(pl::importTable(*doc->project,root,"Book",pl::CsvImporter{}.read("X,Y\n1,2\n")));
    const auto book=doc->project->children(root).front(),sheet=doc->project->children(book).front(),column=doc->project->children(sheet).front();
    Tag(column,"OK");const auto view=doc->SaveTagView(View());const auto rows=pl::folderContents(*doc->project,root,view);
    ASSERT_EQ(rows.size(),1u);EXPECT_EQ(rows[0].id,book);
    auto invalid=View();invalid.filter.comparison=pl::TagComparison::Greater;EXPECT_THROW(doc->SaveTagView(invalid),std::invalid_argument);
    invalid.filter.comparison=pl::TagComparison::Equal;invalid.name=" ";EXPECT_THROW(doc->SaveTagView(invalid),std::invalid_argument);
    invalid=View();EXPECT_THROW(doc->SaveTagView(invalid),std::invalid_argument);
}
TEST_F(FolderContentsTest, SubprojectLimitsWindowsAndDeletingScopeRestoresWithUndo) {
    const auto scope=doc->Create(root,0,"Series"),nested=doc->Create(scope,0,"Nested");
    const auto inside=doc->Create(nested,8,"Inside"),outside=doc->Create(root,8,"Outside");Tag(inside,"OK");
    const auto view=doc->SaveTagView(View(scope));auto session=CreateRef<Session>(doc,nullptr,std::filesystem::path{});
    session->Show(outside);session->EnterSubproject(scope);EXPECT_TRUE(pl::windowInSubproject(*doc->project,inside));EXPECT_FALSE(pl::windowInSubproject(*doc->project,outside));
    EXPECT_THROW(session->Show(outside),std::invalid_argument);session->RefreshWindows();EXPECT_TRUE(session->notes.contains(inside));EXPECT_FALSE(session->notes.contains(outside));
    doc->DeleteObjects({scope});EXPECT_EQ(pl::enteredFolder(*doc->project),root);EXPECT_TRUE(pl::savedTagViews(*doc->project).empty());
    ASSERT_TRUE(undo->Undo());EXPECT_EQ(pl::enteredFolder(*doc->project),scope);EXPECT_EQ(pl::savedTagViews(*doc->project).front().id,view);
    session->EnterSubproject(0);EXPECT_TRUE(pl::windowInSubproject(*doc->project,outside));
}
TEST_F(FolderContentsTest, PlottingInsideSubprojectKeepsTheNewGraphInItsSourceFolder) {
    const auto scope=doc->Create(root,0,"Series");doc->EnterSubproject(scope);
    doc->Execute(pl::importTable(*doc->project,scope,"Book",pl::CsvImporter{}.read("X,Y\n1,2\n2,4\n")));
    const auto book=doc->project->children(scope).front(),sheet=doc->project->children(book).front();const auto columns=doc->project->children(sheet);
    const auto graph=doc->PlotColumns(sheet,{columns[1]},plot::SeriesKind::Line);
    EXPECT_EQ(doc->project->object(graph).parent,scope);EXPECT_TRUE(pl::windowInSubproject(*doc->project,graph));
}
TEST_F(FolderContentsTest, MoreThanTwoHundredItemsRenderOnlyVisibleRows) {
    std::vector<pl::Object> objects;for(int i=0;i<240;++i)objects.push_back({doc->project->reserveId(),root,"Note "+std::to_string(i),0,pl::Note{}});
    doc->Execute(doc->project->change("Fixture",std::move(objects)));
    auto session=CreateRef<Session>(doc,nullptr,std::filesystem::path{});WorkspacePanel panel(session);
    ImGui::CreateContext();auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize={600,600};io.DeltaTime=1.f/60;io.ConfigDebugHighlightIdConflicts=true;
    io.BackendFlags|=ImGuiBackendFlags_RendererHasTextures;
    for(int frame=0;frame<3;++frame){ImGui::NewFrame();ImGui::SetNextWindowSize({580,550});ImGui::Begin("Contents test");panel.FolderContents();ImGui::End();ImGui::Render();}
    EXPECT_EQ(pl::folderContents(*doc->project,root).size(),240u);
    // Drawing all 240 names would exceed this bound; the scroll extent still includes them all.
    ImGuiWindow* table=nullptr;for(auto* window:GImGui->Windows)if(window->Active && window->ScrollMax.y>2000)table=window;
    EXPECT_NE(table,nullptr);if(table)EXPECT_LT(table->DrawList->VtxBuffer.Size,6000);EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);
    ImGui::DestroyContext();
}
}

TEST(OwnerRemarks, OWN04FolderItemKindsHaveDistinctIcons) {
    std::set<std::string> icons;
    for(auto kind:{pl::FolderItemKind::Folder,pl::FolderItemKind::Workbook,pl::FolderItemKind::Graph,pl::FolderItemKind::Script,pl::FolderItemKind::Note}) {
        const std::string icon=SST::Prototypes::PlotLab::FolderItemIcon(kind);
        EXPECT_FALSE(icon.empty());EXPECT_TRUE(icons.insert(icon).second);
    }
}
