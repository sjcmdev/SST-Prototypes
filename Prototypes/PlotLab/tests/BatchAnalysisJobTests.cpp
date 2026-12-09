// plbatch1 app layer: Core command -> job -> one undoable summary publication with incremental state.
#include "BatchAnalysisJobs.hpp"
#include <gtest/gtest.h>
#include <fstream>
#include <thread>

using namespace SST;
using namespace SST::Prototypes::PlotLab;
namespace fs=std::filesystem;
namespace {
class BatchAnalysisJobs : public testing::Test {
protected:
    Ref<CommandRegistry> commands=CreateRef<CommandRegistry>();
    Ref<UndoStack> undo=CreateRef<UndoStack>();
    Ref<EventBus> bus=CreateRef<EventBus>();
    Ref<JobSystem> jobs=CreateRef<JobSystem>(bus,2);
    Document doc{commands,undo,bus,jobs};
    BatchAnalysisController batch{doc,jobs};
    fs::path folder;
    pl::BatchTemplate t;
    std::vector<fs::path> files;
    void SetUp() override {
        folder=fs::temp_directory_path()/("plbatch1-app-"+std::string(testing::UnitTest::GetInstance()->current_test_info()->name()));
        fs::remove_all(folder);fs::create_directories(folder);
        t.name="IV slopes";t.import.mapping={{"V","V","V",pl::Role::X},{"I","I","A",pl::Role::Y}};t.x="V";t.y="I";
        t.analysis.operation=pl::ScientificOperation::LinearFit;
        for(int k=0;k<3;++k)files.push_back(Write(k,1.+k));
        undo->Clear();undo->MarkClean();
    }
    void TearDown() override {batch.Cancel();jobs->Shutdown(true);fs::remove_all(folder);}
    fs::path Write(int index,double slope) {   // I = slope*V exactly
        const auto path=folder/("file_"+std::to_string(index)+".csv");std::ofstream out(path);out<<"V,I\n[V],[A]\n";
        for(int k=0;k<=10;++k)out<<k<<","<<slope*k<<"\n";
        return path;
    }
    const BatchAnalysisStatus& Run() {batch.Submit(t,files);return batch.Wait();}
    std::size_t SummaryRows(pl::Id book) {
        const auto sheet=doc.project->children(book).front();return std::get<pl::Worksheet>(doc.project->object(sheet).data).rows.size();
    }
};
}
TEST_F(BatchAnalysisJobs, OneUndoablePublicationReusesUnchangedFilesAcrossUndoAndReopen) {
    std::vector<std::string> seen;
    auto observer=commands->AddObserver([&](const CommandExecutionEvent& e){if(e.state==CommandExecutionState::Succeeded)seen.push_back(e.id.value);});
    const auto& first=Run();
    ASSERT_EQ(first.stage,BatchStage::Published)<<first.message;
    EXPECT_EQ(first.analysed,3u);EXPECT_EQ(first.reused,0u);EXPECT_EQ(first.failed,0u);
    EXPECT_NE(std::find(seen.begin(),seen.end(),"plotlab.batch.run"),seen.end());
    const auto book1=first.workbook;EXPECT_EQ(doc.project->object(book1).name,"IV slopes");EXPECT_EQ(SummaryRows(book1),3u);
    EXPECT_EQ(undo->GetUndoDepth(),1);EXPECT_NEAR(first.summary->rows[2].parameters[1],3,1e-12);

    const auto summary1=first.summary;

    // Rerun: every row reused, the same workbook refreshed in place in one edit.
    const auto& second=Run();
    ASSERT_EQ(second.stage,BatchStage::Published)<<second.message;
    EXPECT_EQ(second.analysed,0u);EXPECT_EQ(second.reused,3u);EXPECT_EQ(undo->GetUndoDepth(),2);
    EXPECT_EQ(second.workbook,book1);const auto summary2=second.summary;

    // Undo/redo restores the table and selects the matching incremental state.
    ASSERT_TRUE(undo->Undo());EXPECT_EQ(BatchSummaryState(doc,book1),summary1);
    ASSERT_TRUE(undo->Redo());EXPECT_EQ(BatchSummaryState(doc,book1),summary2);

    // New content in one file: only that file is analysed again.
    files[1]=Write(1,7);
    const auto& third=Run();
    ASSERT_EQ(third.stage,BatchStage::Published)<<third.message;
    EXPECT_EQ(third.analysed,1u);EXPECT_EQ(third.reused,2u);EXPECT_NEAR(third.summary->rows[1].parameters[1],7,1e-12);

    // Save/reopen keeps the incremental state (typed template survives the file edge unchanged).
    doc.workflowState.batchTemplate=t;doc.workflowState.batchFiles={files[0].string()};doc.workflowState.batchOpen=true;   // dialog state
    const auto project=folder/"batch.plotlab";doc.Save(project);doc.Open(project);
    ASSERT_EQ(doc.workflowState.batches.size(),1u);
    EXPECT_EQ(doc.workflowState.batches.begin()->second->used,t);
    EXPECT_EQ(doc.workflowState.batchTemplate,t);EXPECT_EQ(doc.workflowState.batchFiles,std::vector<std::string>{files[0].string()});EXPECT_TRUE(doc.workflowState.batchOpen);
    const auto& reopened=Run();
    ASSERT_EQ(reopened.stage,BatchStage::Published)<<reopened.message;
    EXPECT_EQ(reopened.analysed,0u);EXPECT_EQ(reopened.reused,3u);
    commands->RemoveObserver(observer);
}
TEST_F(BatchAnalysisJobs, RerunRefreshesInPlaceSoCurvesKeepWorkingWithNewValues) {
    const auto& first=Run();ASSERT_EQ(first.stage,BatchStage::Published)<<first.message;
    const auto book=first.workbook,sheet=BatchSummarySheet(*doc.project,book);
    auto column=[&](const std::string& name){for(auto id:doc.project->children(sheet))if(doc.project->object(id).name==name)return id;return pl::Id{};};
    const auto x=column("intercept"),y=column("slope");ASSERT_TRUE(x && y);
    const auto graph=doc.AddGraph(doc.project->root(),sheet,x,y);const auto curve=doc.project->children(pl::activeLayer(*doc.project,graph)).front();
    ASSERT_EQ(doc.project->series(curve).data.count,3u);
    files[2]=Write(2,9);files.push_back(Write(3,4));   // one changed file + one new file
    const auto& second=Run();ASSERT_EQ(second.stage,BatchStage::Published)<<second.message;
    EXPECT_EQ(second.analysed,2u);EXPECT_EQ(second.reused,2u);
    EXPECT_EQ(second.workbook,book);EXPECT_EQ(BatchSummarySheet(*doc.project,book),sheet);EXPECT_EQ(column("intercept"),x);EXPECT_EQ(column("slope"),y);
    ASSERT_TRUE(doc.project->objects().contains(curve));
    const auto view=doc.project->series(curve).data;ASSERT_EQ(view.count,4u);EXPECT_NEAR(view.y[2],9,1e-12);EXPECT_NEAR(view.y[3],4,1e-12);
    ASSERT_TRUE(undo->Undo());   // one step: 3 rows and the old slope again, curve intact
    const auto old=doc.project->series(curve).data;ASSERT_EQ(old.count,3u);EXPECT_NEAR(old.y[2],3,1e-12);
}
TEST_F(BatchAnalysisJobs, CancelPublishesNothingAndKeepsPreviousSummary) {
    ASSERT_EQ(Run().stage,BatchStage::Published);
    const auto book=batch.Status().workbook;const auto revision=doc.project->revision();const auto depth=undo->GetUndoDepth();
    for(int k=3;k<200;++k)files.push_back(Write(k,1));
    const auto id=batch.Submit(t,files);batch.Cancel();
    EXPECT_EQ(batch.Wait().stage,BatchStage::Cancelled);
    // The Core job itself ends Cancelled: engine cancellation surfaces as JobCancelledException, never Completed/Failed.
    std::optional<JobStatus> state;
    for(int k=0;k<10000;++k){state=jobs->TryGetStatus(id);if(state && *state!=JobStatus::Queued && *state!=JobStatus::Running)break;std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    ASSERT_TRUE(state);EXPECT_EQ(*state,JobStatus::Cancelled);
    EXPECT_EQ(doc.project->revision(),revision);EXPECT_EQ(undo->GetUndoDepth(),depth);
    EXPECT_TRUE(doc.project->objects().contains(book));EXPECT_EQ(BatchSummaryWorkbook(doc,t.name),book);
}
TEST_F(BatchAnalysisJobs, PerFileFailuresBecomeRowsAndBadRequestsAreRejected) {
    std::ofstream(folder/"broken.csv")<<"not,a\nnumber,table\n";files.push_back(folder/"broken.csv");
    const auto& status=Run();
    ASSERT_EQ(status.stage,BatchStage::Published)<<status.message;
    EXPECT_EQ(status.analysed,3u);EXPECT_EQ(status.failed,1u);EXPECT_EQ(SummaryRows(status.workbook),4u);
    EXPECT_THROW(batch.Submit(t,{}),std::invalid_argument);
    auto noColumns=t;noColumns.y.clear();EXPECT_THROW(batch.Submit(noColumns,files),std::invalid_argument);
}
