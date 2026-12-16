#include <gtest/gtest.h>
#include "Core/App/Managers/ConfigManager.hpp"
#include "Core/App/Managers/ConfigProfileStore.hpp"
#include "Core/App/Managers/SettingsReset.hpp"
#include "Core/App/Serialization/YamlConfigSerializer.hpp"
#include "Core/Diagnostics/LocalDiagnostics.hpp"
#include "Core/IO/ProjectRecovery.hpp"
#include "Core/Presentation/ProjectRecoveryLayer.hpp"
#include "Core/Logging/Logger.hpp"
#include <imgui.h>
#include <imgui_internal.h>
#include "Core/IO/TextFileIO.hpp"
#include "Core/JobSystem/JobOutcome.hpp"
#include "Core/JobSystem/JobSystem.hpp"
#include "Core/ProgressTrackingSystem/ProgressTracker.hpp"
#include "Core/EventSystem/BusEventSystem/EventBus.hpp"
#include "Core/ScientificRuntime/Python/OperationErrorJson.hpp"
#include <sst/plotlab/Engine.hpp>
#include <Windows.h>
#undef GetJob
#include <fstream>
#include <thread>
#include <future>

using namespace SST;
namespace {
Path scratch(const char* name) { return DiagnosticsDirectory()/"pro-core2-tests"/name; }
void save(const Path& path,std::string_view text) {std::string error;ASSERT_TRUE(TextFileIO::Save(path,text,error))<<error;}
std::string load(const Path& path) {std::string text,error;EXPECT_TRUE(TextFileIO::Load(path,text,error))<<error;return text;}
struct FailingJob final : IJob {
    ErrorCategory category;
    explicit FailingJob(ErrorCategory category):category(category){}
    std::string GetName() const override{return "Outcome test";}
    std::string GetType() const override{return "outcome.test";}
    void Execute(JobContext&) override {throw OperationException(MakeOperationError(category,"member 2 failed","test"));}
};
}
TEST(CoreOutcome, ExitContractNeverTreatsTerminalFailureAsSuccess) {
    EXPECT_EQ(CliExitContractVersion,1u); EXPECT_EQ(CliExitCode(VoidResult{}),0);
    for(const auto& [category,code]:{std::pair{ErrorCategory::Validation,2}, {ErrorCategory::UnsupportedVersion,2},
        {ErrorCategory::Numerical,3},{ErrorCategory::Partial,3},{ErrorCategory::IO,4},{ErrorCategory::Internal,5},
        {ErrorCategory::Capability,5},{ErrorCategory::ResourceLimit,5},{ErrorCategory::OutOfMemory,5},
        {ErrorCategory::Cancelled,130},{ErrorCategory::TimedOut,124}}) {
        const auto error=MakeOperationError(category,"detail","operation");
        EXPECT_EQ(CliExitCode(error),code); EXPECT_FALSE(error.code.empty()); EXPECT_FALSE(error.suggestion.empty());
        const auto python=PythonBoundary::Failure(error); EXPECT_FALSE(python.at("ok").get<bool>());
        EXPECT_EQ(python.at("error").at("category"),ErrorCategoryName(category));
    }
}
TEST(CoreOutcome, JobPythonAndUiRetainTypedTerminalCause) {
    auto bus=CreateRef<EventBus>(); ProgressTracker tracker(bus); JobSystem jobs(bus,1);
    for(const auto category:{ErrorCategory::Cancelled,ErrorCategory::TimedOut,ErrorCategory::Partial,ErrorCategory::IO,ErrorCategory::Validation}) {
        auto job=CreateRef<FailingJob>(category);const auto id=jobs.Submit(job);
        bool done=false;
        for(unsigned i=0;i<1000;++i) {const auto s=jobs.GetJob(id);if(s && s->finishedAt!=Time::TimePoint{}){done=true;break;}std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        ASSERT_TRUE(done);bus->ProcessQueue();const auto snapshot=jobs.GetJob(id);ASSERT_TRUE(snapshot);ASSERT_TRUE(snapshot->error);
        EXPECT_EQ(snapshot->error->category,category);EXPECT_EQ(snapshot->error->jobId,id);
        const auto python=PythonBoundary::Failure(*snapshot);EXPECT_EQ(python.at("error").at("job_id"),id);
        EXPECT_EQ(python.at("status"),JobOutcomeName(*snapshot));
    }
    jobs.Shutdown();
}
TEST(CoreSettings, EveryDocumentKindRejectsFutureSchemaWithoutMutation) {
    YamlConfigSerializer codec;std::string error;auto config=ConfigManager::CreateDefaultConfig(scratch("settings"));config.window.title="keep-me";
    const auto before=config;
    for(auto load:{&YamlConfigSerializer::DeserializeDefaultConfig,&YamlConfigSerializer::DeserializeUserSettings,&YamlConfigSerializer::DeserializeConfigProfile}) {
        EXPECT_FALSE((codec.*load)("schema_version: 99\nwindow: {title: changed}\n",config,error));EXPECT_EQ(config,before);EXPECT_NE(error.find("schema_version"),std::string::npos);
    }
    auto appearance=config.appearance;EXPECT_FALSE(codec.DeserializeAppearanceTheme("schema_version: 99",appearance,error));EXPECT_EQ(appearance,before.appearance);
}
TEST(CoreSettings, InvalidLateFieldCannotPartiallyApplyAndMissingFieldsKeepDefaults) {
    YamlConfigSerializer codec;std::string error;auto config=ConfigManager::CreateDefaultConfig(scratch("settings"));const auto before=config;
    for(const char* text:{"window: {title: changed}\nui: {font_scale: invalid}","ui: {font_scale: .nan}","window: {width: 10}","log: {level: typo}","jobs: {default_worker_threads: 0}","event_queue: {growth_step: -1}","ui: []","appearance: {clear_color: [1, 0]}","appearance: {clear_color: [1, 0, 0, 2]}"}) {
        EXPECT_FALSE(codec.DeserializeConfigProfile(text,config,error))<<text;EXPECT_EQ(config,before)<<text;EXPECT_FALSE(error.empty());
    }
    EXPECT_TRUE(codec.DeserializeUserSettings("window: {width: 900}",config,error))<<error;
    EXPECT_EQ(config.window.width,900);EXPECT_EQ(config.ui,before.ui);
    EXPECT_FALSE(config==before); // Typed comparisons must include fields omitted from old YAML fingerprints.
    auto copy=config;copy.ui.fontScaleMin=0.8f;EXPECT_FALSE(copy==config);
}

TEST(CoreSettings, PackagedDefaultsAndSignedSaturationAdjustmentsAreValid) {
    YamlConfigSerializer codec; std::string text,error;
    const auto root=Path::FromResolved(std::filesystem::path(__FILE__).parent_path().parent_path().parent_path());
    for(const char* app:{"Prototypes/JFM","Prototypes/CapLab","Prototypes/PlotLab","PrototypeTemplate"}) {
        auto config=ConfigManager::CreateDefaultConfig(scratch("packaged-defaults"));
        ASSERT_TRUE(TextFileIO::Load(root/app/"install/app/config/default.yaml",text,error)) << app << ": " << error;
        EXPECT_TRUE(codec.DeserializeDefaultConfig(text,config,error)) << app << ": " << error;
    }
    auto config=ConfigManager::CreateDefaultConfig(scratch("signed-saturation"));
    ASSERT_TRUE(codec.DeserializeConfigProfile("appearance: {state_rules: {accent_hover_saturation: -0.154, accent_active_saturation: -0.155}}",config,error)) << error;
    EXPECT_FLOAT_EQ(config.appearance.stateRules.accentHoverSaturation,-0.154f);
    EXPECT_FLOAT_EQ(config.appearance.stateRules.accentActiveSaturation,-0.155f);
    const auto before=config;
    for(const char* text:{"appearance: {state_rules: {accent_hover_saturation: -1.01}}","appearance: {state_rules: {accent_active_saturation: 1.01}}","appearance: {state_rules: {accent_hover_saturation: .nan}}","appearance: {state_rules: {selected_alpha: -0.1}}"}) {
        EXPECT_FALSE(codec.DeserializeConfigProfile(text,config,error)) << text;
        EXPECT_EQ(config,before);
    }
}

TEST(CoreSettings, ProfileFailurePreservesCallerAndTypedSetterValidatesBeforeCommit) {
    auto manager=CreateRef<ConfigManager>(scratch("profile-install"));std::string error;
    ASSERT_TRUE(manager->Initialize(error))<<error;ConfigProfileStore profiles(manager);
    const auto bad=scratch("bad-profile.yaml");save(bad,"schema_version: 77\n");
    auto config=manager->GetConfig();config.window.title="retained";const auto before=config;
    EXPECT_FALSE(profiles.Load(bad,config,error));EXPECT_EQ(config,before);
    auto invalid=manager->GetConfig();invalid.ui.fontScale=0;
    EXPECT_THROW(manager->SetConfig(invalid),std::invalid_argument);EXPECT_NE(manager->GetConfig().ui.fontScale,0);
}
TEST(CoreSettings, UserRootIsSeparateAndPortableRootIsExplicit) {
    const auto install=scratch("read-only-install");
    const auto* current=_wgetenv(L"SST_PORTABLE_ROOT");const std::wstring previous=current?current:L"";
    _wputenv_s(L"SST_PORTABLE_ROOT",L"");
    const auto installed=ConfigManager::ResolvePortablePaths(install);
    EXPECT_NE(installed.userConfigDirectory,installed.appConfigDirectory);
    EXPECT_NE(installed.userConfigDirectory.Utf8().find("SemiconductorStudio"),std::string::npos);
    const auto portable=scratch("explicit-portable");_wputenv_s(L"SST_PORTABLE_ROOT",portable.wstring().c_str());
    wchar_t executable[32768]{};GetModuleFileNameW(nullptr,executable,32768);
    const auto paths=ConfigManager::ResolvePortablePaths(install);EXPECT_EQ(paths.userConfigDirectory,portable/Path::FromResolved(std::filesystem::path(executable).stem())/"config");
    _wputenv_s(L"SST_PORTABLE_ROOT",previous.c_str());
}
TEST(CoreRecovery, LiveLeaseIsExcludedAndFailedGenerationCannotReplaceCompletedSnapshot) {
    const auto root=scratch("recovery");
    { ProjectRecovery store(root); store.Begin();
      store.Save(1,1,Path{},".txt",[](const Path& p){save(p,"complete");}); store.End();
      EXPECT_TRUE(ProjectRecovery::Candidates(root).empty());
      store.Begin();EXPECT_THROW(store.Save(1,2,Path{},".txt",[](const Path& p){save(p,"partial");throw std::runtime_error("interrupted");}),std::runtime_error);
    }
    auto candidates=ProjectRecovery::Candidates(root);ASSERT_EQ(candidates.size(),1u);EXPECT_EQ(load(candidates.front().snapshot),"complete");
    ProjectRecovery::Discard(candidates.front());EXPECT_TRUE(ProjectRecovery::Candidates(root).empty());
}
TEST(CoreRecovery, RetainsFiveGenerationsAndRemovesExplicitlyCleanDocuments) {
    const auto root=scratch("retention");
    { ProjectRecovery store(root);
      for(unsigned i=0;i<8;++i) {store.Begin();store.Save(1,i,Path{},".txt",[i](const Path& p){save(p,std::to_string(i));});store.End();}
    }
    auto candidates=ProjectRecovery::Candidates(root);ASSERT_EQ(candidates.size(),1u);EXPECT_EQ(load(candidates.front().snapshot),"7");
    std::size_t count=0;for(const auto& e:std::filesystem::directory_iterator(candidates.front().directory.Native()))if(std::filesystem::exists(e.path()/"ready"))++count;
    EXPECT_EQ(count,5u);ProjectRecovery::Discard(candidates.front());
    { ProjectRecovery store(root);store.Begin();store.Save(2,1,Path{},".txt",[](const Path& p){save(p,"explicitly saved");});store.End();store.Begin();store.End(); }
    EXPECT_TRUE(ProjectRecovery::Candidates(root).empty());
}
TEST(CoreRecoveryProcess, KillProbe) {
    const auto* mode=std::getenv("SST_RECOVERY_TEST_MODE");if(!mode)return;
    const auto root=scratch("kill-restart");
    if(std::string_view(mode)=="write") {
        ProjectRecovery recovery(root);recovery.Begin();recovery.Save(1,1,Path{},".txt",[](const Path& p){save(p,"committed before kill");});recovery.End();
        recovery.Begin();recovery.Save(1,2,Path{},".txt",[&](const Path& p){save(p,"unfinished");save(root/"kill-ready","ready");for(;;)Sleep(100);});
    } else {
        const auto candidates=ProjectRecovery::Candidates(root);ASSERT_EQ(candidates.size(),1u);EXPECT_EQ(load(candidates.front().snapshot),"committed before kill");
        ProjectRecovery restarted(root);restarted.Begin();restarted.Save(2,1,Path{},".txt",[&](const Path& p){save(p,load(candidates.front().snapshot));});restarted.End();
        ProjectRecovery::Discard(candidates.front());
    }
}
TEST(CoreRecoveryProcess, PlotSaveKillProbe) {
    const auto* mode=std::getenv("SST_PLOT_SAVE_TEST_MODE");if(!mode)return;
    namespace pl=sst::plotlab;
    const auto target=scratch("kill-reservation.plotlab");
    if(std::string_view(mode)=="write") {
        std::filesystem::create_directories(target.parent_path().Native());
        pl::Project("before-kill").save(target.Native());
        save(scratch("plot-baseline-ready"),"ready");
        pl::Project(std::string(16*1024*1024,'x')).save(target.Native());
    } else {
        auto previous=pl::Project::load(target.Native());EXPECT_EQ(previous.object(previous.root()).name,"before-kill");
        pl::Project("after-restart").save(target.Native());
        auto restored=pl::Project::load(target.Native());EXPECT_EQ(restored.object(restored.root()).name,"after-restart");
    }
}
TEST(CoreRecovery, PlotLabOwnedStaleWritingReservationIsRecoverableButUnknownDataIsPreserved) {
    namespace pl=sst::plotlab;
    const auto target=scratch("reservation.plotlab");std::filesystem::create_directories(target.parent_path().Native());
    auto writing=target.Native();writing+=L".writing";
    std::filesystem::create_directories(writing);save(Path::FromResolved(writing/"owner"),"SST-PLOTLAB-SAVE-v1\n");save(Path::FromResolved(writing/"project.tmp"),"unfinished");
    pl::Project project("recovered-save");
    EXPECT_NO_THROW(project.save(target.Native()));
    EXPECT_NO_THROW(pl::Project::load(target.Native()));
    EXPECT_FALSE(std::filesystem::exists(writing));
    std::filesystem::create_directory(writing);save(Path::FromResolved(writing/"foreign"),"keep");
    EXPECT_THROW(project.save(target.Native()),std::runtime_error);EXPECT_EQ(load(Path::FromResolved(writing/"foreign")),"keep");
    std::filesystem::remove_all(writing);
}
TEST(CoreSettings, ResetUsesCommandJobAndPreservesOtherSections) {
    CommandRegistry commands;JobSystem jobs({},1);
    auto candidate=ConfigManager::CreateDefaultConfig(scratch("reset"));
    candidate.ui.fontScale=2;candidate.window.title="retain";candidate.jobs.defaultWorkerThreadCount=4;
    const auto result=ResetSettingsSection(commands,jobs,candidate,SettingsSection::Interface);
    ASSERT_TRUE(result);EXPECT_EQ(result->ui.fontScale,1);EXPECT_EQ(result->window.title,"retain");EXPECT_EQ(result->jobs.defaultWorkerThreadCount,4);
    EXPECT_EQ(candidate.ui.fontScale,2);EXPECT_FALSE(jobs.GetAllJobs().empty());jobs.Shutdown();
}
TEST(CoreSettings, UserPreferencesRoundTripSystemAndLimits) {
    auto original=ConfigManager::CreateDefaultConfig(scratch("roundtrip"));
    original.log.level=LogLevel::Debug;original.jobs.defaultWorkerThreadCount=4;original.ui.fontScaleMin=0.8f;
    original.eventQueue.growthStep=64;
    YamlConfigSerializer codec;std::string text,error;
    ASSERT_TRUE(codec.SerializeUserSettings(original,text,error));
    auto loaded=ConfigManager::CreateDefaultConfig(original.directory);
    ASSERT_TRUE(codec.DeserializeUserSettings(text,loaded,error))<<error;
    EXPECT_EQ(loaded.jobs,original.jobs);EXPECT_EQ(loaded.log.level,original.log.level);EXPECT_EQ(loaded.ui,original.ui);EXPECT_EQ(loaded.eventQueue,original.eventQueue);
}

TEST(CoreRecovery, PromptWaitsForAnotherModalWithoutLosingRecovery) {
    const auto root=scratch("modal")/std::to_string(GetCurrentProcessId());
    {
        ProjectRecovery previous(root/"seed");
        previous.Begin(); previous.Save(1,1,Path{},".txt",[](const Path& path){save(path,"unsaved");}); previous.End();
    }
    std::filesystem::rename((root/"seed"/("session-"+Logger::SessionId())).Native(),(root/"session-interrupted").Native());
    auto* gui=ImGui::CreateContext();
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize={1280,720};io.DeltaTime=1.f/60;
    io.Fonts->AddFontDefault();io.Fonts->Build();
    auto bus=CreateRef<EventBus>();auto jobs=CreateRef<JobSystem>(bus,1);
    {
        ProjectRecoveryLayer layer(root,jobs,[](ProjectRecoveryPlan&){},[](const RecoveryCandidate&){});
        ImGui::NewFrame();ImGui::Begin("Recovery modal test");
        ImGui::OpenPopup("Another startup notice");
        ASSERT_TRUE(ImGui::BeginPopupModal("Another startup notice"));
        layer.OnImGuiRender();
        EXPECT_FALSE(ImGui::IsPopupOpen("Recover project"));
        ImGui::CloseCurrentPopup();ImGui::EndPopup();ImGui::End();ImGui::Render();
        ImGui::NewFrame();ImGui::Begin("Recovery modal test");
        layer.OnImGuiRender();
        EXPECT_TRUE(ImGui::IsPopupOpen("Recover project"));
        const auto* prompt=ImGui::FindWindowByName("Recover project");
        ASSERT_NE(prompt,nullptr);
        EXPECT_EQ(prompt->Viewport,ImGui::GetMainViewport());
        ImGui::OpenPopup("Late startup notice");
        ASSERT_TRUE(ImGui::BeginPopupModal("Late startup notice"));
        ImGui::CloseCurrentPopup();ImGui::EndPopup();
        ImGui::End();ImGui::Render();
        ImGui::NewFrame();ImGui::Begin("Recovery modal test");
        layer.OnImGuiRender();
        EXPECT_TRUE(ImGui::IsPopupOpen("Recover project"));
        EXPECT_EQ(ProjectRecovery::Candidates(root).size(),1u);
        ImGui::End();ImGui::Render();
    }
    jobs->Shutdown();ImGui::DestroyContext(gui);
}

TEST(CoreRecovery, AutosaveToTheProjectFileLeavesNothingToRecover) {
    const auto session=std::to_string(GetCurrentProcessId());
    const auto on=scratch("autosave-on")/session, off=scratch("autosave-off")/session;
    std::filesystem::remove_all(on.Native());std::filesystem::remove_all(off.Native());
    const auto checkpoint=[](bool& dirty) {
        return [&dirty](ProjectRecoveryPlan& plan) {
            if(!dirty) return;
            plan.Save(1,1,Path{},".txt",[]{return std::function<void(const Path&)>([](const Path& path){save(path,"unsaved");});});
        };
    };
    auto bus=CreateRef<EventBus>();auto jobs=CreateRef<JobSystem>(bus,1);
    int saves=0;
    { // A project with a file of its own is written there, so no copy is left for the prompt.
        bool dirty=true;
        ProjectRecoveryLayer layer(on,jobs,checkpoint(dirty),[](const RecoveryCandidate&){},
            [&]{ if(!dirty) return false; dirty=false; ++saves; return true; });
        layer.OnDetach();
    }
    { // Without the callback (an untitled project) the recovery copy is still the only safety net.
        bool dirty=true;
        ProjectRecoveryLayer layer(off,jobs,checkpoint(dirty),[](const RecoveryCandidate&){});
        layer.OnDetach();
    }
    jobs->Shutdown();
    EXPECT_EQ(saves,1);
    EXPECT_TRUE(ProjectRecovery::Candidates(on).empty());
    EXPECT_EQ(ProjectRecovery::Candidates(off).size(),1u);
}

TEST(CoreRecovery, LongCheckpointErrorHasUsableBoundsBelowMainMenu) {
    auto* gui=ImGui::CreateContext();
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize={1280,720};io.DeltaTime=1.f/60;
    io.Fonts->AddFontDefault();io.Fonts->Build();
    auto bus=CreateRef<EventBus>();auto jobs=CreateRef<JobSystem>(bus,1);
    {
        ProjectRecoveryLayer layer(scratch("error-window"),jobs,
            [](ProjectRecoveryPlan&){throw std::runtime_error(std::string(320,'x'));},[](const RecoveryCandidate&){});
        layer.OnUpdate(0);
        for(int frame=0;frame<2;++frame) {ImGui::NewFrame();layer.OnImGuiRender();ImGui::Render();}
        const auto* window=ImGui::FindWindowByName("Autosave error");
        ASSERT_NE(window,nullptr);
        EXPECT_EQ(window->Viewport,ImGui::GetMainViewport());
        EXPECT_GE(window->Size.x,600.f);
        EXPECT_GT(window->Pos.y,ImGui::GetFrameHeight());
        EXPECT_LE(window->Pos.y+window->Size.y,io.DisplaySize.y);
    }
    jobs->Shutdown();ImGui::DestroyContext(gui);
}

TEST(CoreFiles, AtomicWriteSupportsLongWindowsPathsAndPreservesPreviousDataOnFailure) {
    auto directory=scratch("long-path").Native();
    while(directory.native().size()<280) directory/=std::wstring(40,L'x');
    const auto file=Path::FromResolved(directory/L"project-\u03b1.txt");
    ASSERT_GT(file.Native().native().size(),260u);
    std::string error;
    ASSERT_TRUE(TextFileIO::Save(file,"original",error))<<error;
    ASSERT_TRUE(TextFileIO::Save(file,"replacement",error))<<error;
    EXPECT_EQ(load(file),"replacement");
    EXPECT_FALSE(TextFileIO::Save(file,[](FILE* stream){std::fputs("partial",stream);return false;},error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(load(file),"replacement");
    EXPECT_THROW((void)TextFileIO::Save(file,[](FILE*)->bool{throw std::runtime_error("interrupted");},error),std::runtime_error);
    EXPECT_EQ(load(file),"replacement");
    std::size_t files=0;
    const auto extended=std::filesystem::path(L"\\\\?\\"+directory.native());
    for(const auto& entry:std::filesystem::directory_iterator(extended)) {EXPECT_EQ(entry.path().filename(),file.Native().filename());++files;}
    EXPECT_EQ(files,1u);
}

TEST(CoreFiles, AtomicWriteWaitsForBriefReaderWithoutLosingPreviousData) {
    const auto file=scratch("busy-manifest.yaml");
    save(file,"original");
    const auto handle=CreateFileW(file.Native().c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,
        nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    ASSERT_NE(handle,INVALID_HANDLE_VALUE)<<GetLastError();
    struct Close {HANDLE handle;~Close(){if(handle!=INVALID_HANDLE_VALUE)CloseHandle(handle);}} close{handle};
    std::promise<void> written;auto ready=written.get_future();std::string error;
    auto writer=std::async(std::launch::async,[&] {
        return TextFileIO::Save(file,[&](FILE* stream) {
            const bool ok=std::fputs("replacement",stream)>=0;written.set_value();return ok;
        },error);
    });
    ASSERT_EQ(ready.wait_for(std::chrono::seconds(2)),std::future_status::ready);
    EXPECT_EQ(writer.wait_for(std::chrono::milliseconds(20)),std::future_status::timeout);
    EXPECT_EQ(load(file),"original");
    CloseHandle(close.handle);close.handle=INVALID_HANDLE_VALUE;
    EXPECT_TRUE(writer.get())<<error;
    EXPECT_EQ(load(file),"replacement");
}
