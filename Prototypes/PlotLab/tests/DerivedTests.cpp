#include "PlotWorkflow.hpp"
#include <gtest/gtest.h>
#include <cmath>
using namespace SST;
using namespace SST::Prototypes::PlotLab;
namespace {
class PlotDerivedCommands : public testing::Test {
protected:
    Ref<CommandRegistry> commands=CreateRef<CommandRegistry>();Ref<UndoStack> undo=CreateRef<UndoStack>();Ref<EventBus> bus=CreateRef<EventBus>();Ref<JobSystem> jobs=CreateRef<JobSystem>(bus,2);
    Document doc{commands,undo,bus,jobs};pl::AnalysisRecipe recipe;
    void SetUp() override {doc.Execute(pl::importTable(*doc.project,doc.project->root(),"Book",pl::CsvImporter{}.read("X,Y\ns,V\n0,0\n1,1\n3,9\n6,36\n10,100\n")));recipe.worksheet=doc.project->children(doc.project->children(doc.project->root()).front()).front();auto c=doc.project->children(recipe.worksheet);recipe.xColumn=c[0];recipe.yColumn=c[1];recipe.settings.operation=pl::ScientificOperation::Differentiate;}
    void TearDown() override {doc.CancelRecalculation();jobs->Shutdown(true);}
};
TEST_F(PlotDerivedCommands, DEP02_CoreJobSameIdsOneRecalculateUndo) {
    const auto output=doc.Derive(recipe);auto& p=*doc.project;const auto ids=p.children(p.object(output).parent);const auto before=std::get<std::vector<double>>(std::get<pl::Column>(p.object(output).data).values());
    undo->Clear();doc.SetValues(recipe.yColumn,std::vector<double>{0,2,18,72,200});EXPECT_TRUE(p.recomputeInfo(output).stale);const auto job=doc.Recalculate(true);EXPECT_NE(job,0u);EXPECT_TRUE(commands->HasCommand(CommandID{"plotlab.recalculate"}));EXPECT_EQ(undo->GetUndoDepth(),2u);EXPECT_FALSE(p.recomputeInfo(output).stale);EXPECT_EQ(p.children(p.object(output).parent),ids);
    EXPECT_TRUE(undo->Undo());EXPECT_TRUE(p.recomputeInfo(output).stale);EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(p.object(output).data).values()),before);EXPECT_TRUE(undo->Undo());EXPECT_TRUE(p.recomputeInfo(output).stale);doc.Recalculate(true);EXPECT_FALSE(p.recomputeInfo(output).stale);
}
TEST_F(PlotDerivedCommands, DEP03_SaveMoveReopenDelete) {
    const auto output=doc.Derive(recipe);const auto recipeId=std::get<pl::Column>(doc.project->object(output).data).producer->recipe.id;
    const auto folder=doc.Create(doc.project->root(),0,"Folder");doc.MoveObjects({doc.project->object(recipe.worksheet).parent},folder);doc.Rename(recipe.yColumn,"Signal");
    const auto file=std::filesystem::temp_directory_path()/"plderive1-linked.plotlab";doc.Save(file);doc.Open(file);auto& p=*doc.project;
    const auto producer=std::get<pl::Column>(p.object(output).data).producer;ASSERT_TRUE(producer);EXPECT_EQ(producer->recipe.id,recipeId);EXPECT_EQ(producer->recipe.yColumn,recipe.yColumn);
    doc.SetValues(recipe.yColumn,std::vector<double>{0,2,18,72,200});EXPECT_TRUE(p.recomputeInfo(output).stale);doc.Save(file);doc.Open(file);EXPECT_TRUE(doc.project->recomputeInfo(output).stale);doc.Recalculate(true);auto& reopened=*doc.project;EXPECT_NEAR(std::get<std::vector<double>>(std::get<pl::Column>(reopened.object(output).data).values())[2],12,1e-10);
    const auto removal=doc.RemovalIds(recipe.yColumn);EXPECT_NE(std::find(removal.begin(),removal.end(),output),removal.end());doc.Delete(recipe.yColumn);EXPECT_FALSE(reopened.objects().contains(output));EXPECT_TRUE(undo->Undo());EXPECT_TRUE(reopened.objects().contains(output));
    std::filesystem::remove(file);for(const char* suffix:{".analysis.json",".workspace.json",".plotlab.h5"}){auto sidecar=file;sidecar+=suffix;std::error_code ec;std::filesystem::remove(sidecar,ec);}
}
}
