#include <gtest/gtest.h>
#include "Workflow.hpp"
#include "Core/IO/TextFileIO.hpp"
#include "Core/JobSystem/JobContext.hpp"
#include "Core/Diagnostics/LocalDiagnostics.hpp"
#include <fstream>
#include <thread>
#include <scaps_core/batch_outcome.hpp>
#include <array>

using namespace SST;
using namespace SST::ScapsLab;
TEST(ScapsLabOutcome, BatchTerminalCausesAndPartialCompletion) {
    using namespace scaps_core;
    for(const auto& [status,code]:{std::pair{BatchStatus::Completed,0},{BatchStatus::InvalidInput,2},
        {BatchStatus::NumericalFailure,3},{BatchStatus::Partial,3},{BatchStatus::IO,4},
        {BatchStatus::Internal,5},{BatchStatus::Cancelled,130},{BatchStatus::TimedOut,124}}) {
        EXPECT_EQ(batch_exit_code(batch_outcome(std::array{status,status})),code);
    }
    EXPECT_EQ(batch_outcome(std::array{BatchStatus::Completed,BatchStatus::InvalidInput}),BatchStatus::Partial);
    EXPECT_EQ(batch_outcome(std::array{BatchStatus::Completed,BatchStatus::Cancelled}),BatchStatus::Cancelled);
    EXPECT_EQ(batch_outcome(std::array{BatchStatus::Cancelled,BatchStatus::TimedOut}),BatchStatus::TimedOut);
}
namespace {
void writeRecovery(Workflow& state,ProjectRecovery& recovery) {
    ProjectRecoveryPlan plan(recovery);state.PrepareRecovery(plan);recovery.Begin();
    for(const auto& item:plan.writes)recovery.Save(item.key,item.revision,item.original,item.extension.c_str(),item.write);
    recovery.End();
}
std::string contents(const Path& path) {
    std::string text,error;EXPECT_TRUE(TextFileIO::Load(path,text,error))<<error;return text;
}
}
TEST(ScapsLabRecovery, ProjectWriterRestoresCopyAndSkipsUnchangedRevision) {
    const auto root=DiagnosticsDirectory()/"scapslab-recovery-unit";
    Workflow state(CreateRef<JobSystem>(nullptr,1));state.autoRecalculate=false;state.autoRecalculateBand=false;
    state.Current().SetDocument(NewDeviceDocument());state.project.name="original";
    const auto original=root/"original.scapslab";
    auto save=state.CaptureProjectSave(original);JobContext context({}, {}, {}, {}, []{return false;});save->Execute(context);
    const auto before=contents(original);
    auto privateLibrary=CreateRef<Library::State>(*state.library.state);
    privateLibrary->libraries.emplace("recovery-private",Library::Mounted{Library::Empty("recovery-private","Recovery private"),{}});
    state.library.state=privateLibrary;state.library.browser.library="recovery-private";
    state.path=original.Utf8();state.project.name="unsaved copy";state.projectDirty=true;state.RefreshDirty();++state.recoveryRevision;
    {
        ProjectRecovery recovery(root/"checkpoints");writeRecovery(state,recovery);
        ProjectRecoveryPlan unchanged(recovery);state.PrepareRecovery(unchanged);
        ASSERT_EQ(unchanged.writes.size(),1u);EXPECT_FALSE(unchanged.writes.front().write);
        EXPECT_TRUE(ProjectRecovery::Candidates(root/"checkpoints").empty());
        state.project.name="new checkpoint";state.projectDirty=true;state.RefreshDirty();
        ProjectRecoveryPlan changed(recovery);state.PrepareRecovery(changed);
        ASSERT_EQ(changed.writes.size(),1u);EXPECT_TRUE(changed.writes.front().write);
        writeRecovery(state,recovery);
    }
    const auto candidates=ProjectRecovery::Candidates(root/"checkpoints");ASSERT_EQ(candidates.size(),1u);
    Workflow restored(CreateRef<JobSystem>(nullptr,1));restored.RestoreRecovery(candidates.front());
    EXPECT_EQ(restored.project.name,"new checkpoint");
    EXPECT_TRUE(restored.library.state->libraries.contains("recovery-private"));EXPECT_EQ(restored.library.browser.library,"recovery-private");EXPECT_TRUE(restored.path.empty());EXPECT_TRUE(restored.dirty);
    EXPECT_EQ(contents(original),before);EXPECT_TRUE(std::filesystem::exists(candidates.front().snapshot.Native()));
    ProjectRecovery::Discard(candidates.front());
}
TEST(ScapsLabRecoveryProcess, KillCheckpointAndRestoreCopy) {
    const char* mode=std::getenv("SST_SCAPSLAB_RECOVERY_TEST_MODE");if(!mode)GTEST_SKIP()<<"Process acceptance probe";
    const auto root=Path{std::filesystem::current_path().string()};
    const auto recoveryRoot=root/"recovery";const auto original=root/"original.scapslab";
    Workflow state(CreateRef<JobSystem>(nullptr,1));state.autoRecalculate=false;state.autoRecalculateBand=false;
    if(std::string_view(mode)=="write") {
        state.Current().SetDocument(NewDeviceDocument());state.project.name="saved original";
        auto save=state.CaptureProjectSave(original);JobContext context({}, {}, {}, {}, []{return false;});save->Execute(context);
        std::string error;ASSERT_TRUE(TextFileIO::Save(root/"original-before",contents(original),error))<<error;
        state.path=original.Utf8();state.project.name="latest unsaved revision";state.projectDirty=true;state.RefreshDirty();++state.recoveryRevision;
        ProjectRecovery recovery(recoveryRoot);writeRecovery(state,recovery);
        ASSERT_TRUE(TextFileIO::Save(root/"kill-ready","ready",error))<<error;
        for(;;)std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    const auto candidates=ProjectRecovery::Candidates(recoveryRoot);ASSERT_EQ(candidates.size(),1u);
    state.RestoreRecovery(candidates.front());EXPECT_EQ(state.project.name,"latest unsaved revision");
    EXPECT_TRUE(state.path.empty());EXPECT_TRUE(state.dirty);EXPECT_EQ(contents(original),contents(root/"original-before"));
    ProjectRecovery replacement(root/"restored-checkpoints");writeRecovery(state,replacement);
    ProjectRecovery::Discard(candidates.front());
}
