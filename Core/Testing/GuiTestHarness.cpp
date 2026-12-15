#include "GuiTestHarness.hpp"
#include "Core/App/Application.hpp"
#include "Core/App/Window.hpp"
#include "Core/Diagnostics/LocalDiagnostics.hpp"
#include "Core/Platform/PlatformSystem.hpp"
#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_te_engine.h>
#include <imgui_te_context.h>
#include <imgui_te_exporters.h>
#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <future>
#include <mutex>
#include "Core/Threading/ThreadAffinity.hpp"
#include "Core/Input/KeyBinding.hpp"
#include "Core/Commands/CommandRegistry.hpp"
#include "Core/Presentation/EditorLayer.hpp"
#include "Core/Presentation/Panels/WindowWorkspace.hpp"
#include "Core/Presentation/Panels/HostedEditorWindow.hpp"
#include "Core/Undo/UndoStack.hpp"
#include <set>
#include <stdexcept>
#include "Core/Platform/PlatformFontDiscovery.hpp"

namespace {
[[noreturn]] __declspec(noinline) void MainLoopExceptionProbe() {throw std::out_of_range("PL-13 intentional main loop exception");}
ImGuiTestEngine* engine = nullptr;
GLFWwindow* window = nullptr;
std::string xml;
std::filesystem::path evidence;
bool stopped = false;
ImGuiErrorCallback applicationErrorCallback = nullptr;
void* applicationErrorData = nullptr;
std::mutex mainTaskMutex;
std::function<void()> mainTask;
void FrameHook(ImGuiContext* context, ImGuiContextHook*) {
    std::function<void()> task;{std::scoped_lock lock(mainTaskMutex);task.swap(mainTask);}if(task)task();
    context->IO.DeltaTime = 1.0f / 60.0f;
    context->IO.DisplaySize = {1366, 768};
    context->IO.DisplayFramebufferScale = {1, 1};
    context->IO.ConfigDebugHighlightIdConflicts = true;
    context->IO.ConfigDebugHighlightIdConflictsShowItemPicker = false;
}
void CheckHook(ImGuiContext* context, ImGuiContextHook*) {
    for (const auto& conflict : context->DebugDrawIdConflictsHighlightSet.Data)
        if (conflict.val_i == context->FrameCount)
            ImGuiTestEngine_Error(__FILE__, __func__, __LINE__, 0, "ImGui ID conflict: %08X", conflict.key);
    if (context->DebugDrawIdConflictsCount > 1)
        ImGuiTestEngine_Error(__FILE__, __func__, __LINE__, 0, "ImGui ID conflict: %08X (%d items)", context->DebugDrawIdConflictsId, context->DebugDrawIdConflictsCount);
}
bool Capture(ImGuiID, int x, int y, int w, int h, unsigned int* pixels, void*) {
    int width, height; glfwGetFramebufferSize(window, &width, &height);
    if (x < 0 || y < 0 || x+w > width || y+h > height) return false;
    glReadBuffer(GL_FRONT);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(x, height-y-h, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    for (int row=0; row<h/2; ++row)
        for (int col=0; col<w; ++col) std::swap(pixels[row*w+col], pixels[(h-row-1)*w+col]);
    return true;
}
}
void SstGuiTestAssert(const char* expr, const char* file, int line) {
    ImGuiTestEngine_AssertLog(expr, file, "SST GUI test", line);
    std::fprintf(stderr, "ASSERT %s:%d: %s\n", file, line, expr);
    SST::GuiTests::FatalError(expr);
    std::abort();
}
namespace SST::GuiTests {
const std::filesystem::path& EvidenceDirectory() {return evidence;}
void RegisterAppearanceTest(ImGuiTestEngine* engine, Application& app, const char* suite) {
    auto* test = IM_REGISTER_TEST(engine, suite, "UI_DefaultAppearance");
    test->TestFunc = [defaults = app.GetConfig()](ImGuiTestContext* ctx) {
        ctx->Yield(3);
        const auto& io = ImGui::GetIO();
        const auto fontPath = defaults.ui.fontPath.empty()
            ? Platform::DefaultFontOption(defaults.paths.assetsDirectory / Path("fonts")).path
            : defaults.ui.fontPath;
        auto* font = ImGui::GetFont();
        IM_CHECK(font == io.FontDefault);
        IM_CHECK_EQ(std::string(font->GetDebugName()), std::filesystem::u8path(fontPath).filename().string());
        IM_CHECK_NE(std::string(font->GetDebugName()), std::string("ProggyClean.ttf"));
        IM_CHECK_EQ(io.FontGlobalScale, defaults.ui.fontScale);
        IM_CHECK_EQ(ImGui::GetFontSize(), 16.0f * defaults.ui.fontScale);
        const auto& appearance = defaults.appearance;
        const auto color = [&](ImGuiCol index, const std::array<float, 4>& expected) {
            const auto actual = ImGui::GetStyle().Colors[index];
            IM_CHECK_EQ(actual.x, expected[0]); IM_CHECK_EQ(actual.y, expected[1]);
            IM_CHECK_EQ(actual.z, expected[2]); IM_CHECK_EQ(actual.w, expected[3]);
        };
        color(ImGuiCol_WindowBg, appearance.backgroundColor);
        color(ImGuiCol_ChildBg, appearance.backgroundColor);
        color(ImGuiCol_PopupBg, appearance.surfaceColor);
        color(ImGuiCol_Text, appearance.textColor);
        color(ImGuiCol_Button, appearance.raisedSurfaceColor);
        color(ImGuiCol_CheckMark, appearance.accentColor);
        ctx->LogInfo("Configured UI font: %s, size %.1f, scale %.2f", font->GetDebugName(), ImGui::GetFontSize(), io.FontGlobalScale);
        ctx->CaptureReset();
        ImStrncpy(ctx->CaptureArgs->InOutputFile, "UI_DefaultAppearance.png", IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));
        IM_CHECK(ctx->CaptureScreenshot());
    };
}
void RunOnMainThread(ImGuiTestContext* ctx,std::function<void()> work) {
    if(Threading::IsMainThread()){work();return;}
    auto task=std::make_shared<std::packaged_task<void()>>(std::move(work));auto done=task->get_future();
    {std::scoped_lock lock(mainTaskMutex);if(mainTask)throw std::logic_error("GUI main-thread action already pending");mainTask=[task]{(*task)();};}
    while(done.wait_for(std::chrono::seconds(0))!=std::future_status::ready)ctx->Yield();
    done.get();
}
void ExecuteShortcut(ImGuiTestContext* ctx,Application& app,const char* text,const char* expectedCommand) {
    RunOnMainThread(ctx,[&] {
        const auto& services=app.GetRuntimeServices();const auto resolver=services.keymapResolver.lock();const auto contexts=services.contextManager.lock();
        IM_CHECK(resolver && contexts);if(!resolver || !contexts)return;
        const auto chord=ParseKeyChord(text);IM_CHECK(chord.has_value());if(!chord)return;
        KeyInputProcessor input(*resolver,*contexts);auto result=input.HandleKeyPressed({chord->key,chord->modifiers});
        if(chord->secondKey!=KeyCode::Unknown && result && result->handled && !result->commandId)result=input.HandleKeyPressed({chord->secondKey,chord->secondModifiers});
        IM_CHECK(result && result->handled && result->commandId);if(!result || !result->commandId)return;
        ctx->LogInfo("Core shortcut %s -> %s",text,result->commandId->value.c_str());
        IM_CHECK(result->commandId->value==expectedCommand);
        const auto commands=services.commandRegistry.lock();IM_CHECK(commands!=nullptr);if(commands)IM_CHECK(commands->Execute(*result->commandId).HasValue());
    });ctx->Yield(3);
}
void PressChord(ImGuiTestContext* ctx,Application& app,const char* text,bool textInput) {
    const auto chord=ParseKeyChord(text);IM_CHECK(chord.has_value() && chord->secondKey==KeyCode::Unknown);if(!chord)return;
    RunOnMainThread(ctx,[&]{(void)app.HandleKeyChord(*chord,textInput);});ctx->Yield(2);
}
void FatalError(const char* message) {
    if (!engine || stopped) return;
    ImGuiTestEngine_Error(__FILE__, __func__, __LINE__, 0, "Application assertion/exception: %s", message);
    ImVector<ImGuiTest*> tests;ImGuiTestEngine_GetTestList(engine,&tests);
    for(auto* test:tests)if(test->Output.Status==ImGuiTestStatus_Running)test->Output.Status=ImGuiTestStatus_Error;
    // Capture the last completed frame before the application destroys its GL context.
    if(glfwGetCurrentContext()==window) {
        int w,h;glfwGetFramebufferSize(window,&w,&h);ImGuiCaptureImageBuf frame;frame.CreateEmpty(w,h);
        if(Capture(0,0,0,w,h,frame.Data,nullptr))frame.SaveFile((evidence/"fatal.png").string().c_str());
    }
    ImGuiTestEngine_Export(engine);
    std::fflush(stdout);std::fflush(stderr);
    // A fatal test process cannot safely resume the engine coroutine or application teardown.
    std::_Exit(1);
}
void PostSwap() {
    if (!engine || stopped) return;
    ImGuiTestEngine_PostSwap(engine);
    if (ImGuiTestEngine_IsTestQueueEmpty(engine)) {
        ImGuiTestEngine_Export(engine);
        ImGuiTestEngine_Stop(engine);
        stopped = true;
        glfwSetWindowShouldClose(window, GLFW_TRUE);
    }
}
void ClickAndCheck(ImGuiTestContext* ctx, const char* path, const std::function<bool()>& reacted, bool menu) {
    if (menu) ctx->MenuClick(path); else ctx->ItemClick(path);
    ctx->Yield(3);
    if (!ctx->IsError() && !reacted()) {
        ctx->LogError("No-op action: %s (postcondition unchanged)", path);
        IM_CHECK(false);
    }
}
namespace {
class ArrangeProbe final : public EditorWindow {
public:
    ArrangeProbe(std::string name, PanelKind kind)
        : EditorWindow("window.arrange-test",std::move(name),true,{.kind=kind,.home=DockZone::Main}) {}
    void RenderContent() override { ImGui::TextUnformatted("Arrange regression probe"); }
};
void RegisterWindowTests(ImGuiTestEngine* engine, Application& app) {
    auto workspace=app.GetEditorLayer().GetWindows();
    auto saved=std::make_shared<std::optional<WindowSnapshot>>();
    auto* test=IM_REGISTER_TEST(engine,"Window","WIN-02_ArrangeMatrix");
    test->TestFunc=[workspace,saved,&app](ImGuiTestContext* ctx) {
        ctx->Yield(6);
        auto undo=app.GetRuntimeServices().undoStack.lock();IM_CHECK(undo!=nullptr);
        RunOnMainThread(ctx,[&]{*saved=workspace->Capture();});
        for (int count : {1,4}) {
            std::vector<Ref<EditorWindow>> documents,excluded;
            Ref<EditorWindow> explorer;
            Ref<HostedEditorWindow> unclaimed;
            RunOnMainThread(ctx,[&] {
                workspace->Restore(**saved);
                for (auto& window : workspace->Windows()) window->SetVisible(false);
                const auto add=[&](std::string name,PanelKind kind) {
                    auto window=CreateRef<ArrangeProbe>(std::move(name),kind);
                    app.GetEditorLayer().RegisterWindow(window);return window;
                };
                explorer=add("WIN Project Explorer",PanelKind::Tool);
                for(int i=0;i<count;++i) documents.push_back(add("WIN document "+std::to_string(i),PanelKind::Document));
                for(const char* name : {"WIN pinned","WIN minimized","WIN hidden","WIN floating","WIN docked tool"})
                    excluded.push_back(add(name,(std::string_view(name)=="WIN docked tool" || std::string_view(name)=="WIN floating")?PanelKind::Tool:PanelKind::Document));
                unclaimed=CreateRef<HostedEditorWindow>("WIN unclaimed");
                app.GetEditorLayer().RegisterWindow(unclaimed);
            });ctx->Yield(3);
            RunOnMainThread(ctx,[&] {
                const auto root=workspace->HasDockZones()?WindowWorkspace::MainDockId:ImGui::GetMainViewport()->ID;
                ImGui::DockBuilderRemoveNode(root);ImGui::DockBuilderAddNode(root);
                ImGui::DockBuilderGetNode(root)->SetLocalFlags(ImGuiDockNodeFlags_DockSpace);
                ImGui::DockBuilderSetNodePos(root,{0,70});ImGui::DockBuilderSetNodeSize(root,{1366,650});
                ImGuiID left,content;
                ImGui::DockBuilderSplitNode(root,ImGuiDir_Left,.2f,&left,&content);
                ImGui::DockBuilderDockWindow(explorer->ImGuiName().c_str(),left);
                auto dock=[&](const Ref<EditorWindow>& w,ImGuiID id) {
                    auto state=w->GetState();state.dockId=id;w->ApplyState(state);
                    ImGui::DockBuilderDockWindow(w->ImGuiName().c_str(),id);
                };
                auto state=explorer->GetState();state.dockId=left;explorer->ApplyState(state);
                ImGuiID protectedNode,documentsNode;
                ImGui::DockBuilderSplitNode(content,ImGuiDir_Down,.25f,&protectedNode,&documentsNode);
                ImGuiID backgroundNode=documentsNode,otherNode=documentsNode;
                if(count>2)ImGui::DockBuilderSplitNode(documentsNode,ImGuiDir_Left,.5f,&backgroundNode,&otherNode);
                for(int i=0;i<count;++i)dock(documents[i],i<2?backgroundNode:otherNode); // Includes background tabs.
                for(auto& w:excluded)dock(w,protectedNode);
                dock(unclaimed,otherNode);
                ImGui::DockBuilderFinish(root);
            });ctx->Yield(5);
            RunOnMainThread(ctx,[&] {
                auto state=excluded[0]->GetState();state.pinned=true;excluded[0]->ApplyState(state);
                state=excluded[1]->GetState();state.mode=WindowMode::Minimized;excluded[1]->ApplyState(state);
                excluded[2]->SetVisible(false);
                state=excluded[3]->GetState();state.dockId=0;excluded[3]->ApplyState(state);
            });ctx->Yield(4);
            const auto before=workspace->Capture();
            const auto explorerDock=ImGui::FindWindowByName(explorer->ImGuiName().c_str())->DockId;
            for(const auto [action,label] : {
                std::pair{WindowAction::Cascade,"Cascade"},
                std::pair{WindowAction::TileHorizontal,workspace->HasDockZones()?"Tile Horizontally":"Tile horizontally"},
                std::pair{WindowAction::TileVertical,workspace->HasDockZones()?"Tile Vertically":"Tile vertically"},
                std::pair{WindowAction::ArrangeGrid,"Arrange as Grid"},std::pair{WindowAction::Tabbed,"Tabbed"}}) {
                const auto depth=undo->GetUndoDepth();
                const auto frame=GImGui->FrameCount;
                ctx->MenuClick((std::string("//##MainMenuBar/Window/")+label).c_str());ctx->Yield(4);
                IM_CHECK_GT(GImGui->FrameCount,frame);
                IM_CHECK_EQ(undo->GetUndoDepth(),depth+1);
                IM_CHECK_EQ(ImGui::FindWindowByName(explorer->ImGuiName().c_str())->DockId,explorerDock);
                std::set<ImGuiID> docks;
                for(const auto& w:documents) {
                    IM_CHECK(w->IsVisible());auto* native=ImGui::FindWindowByName(w->ImGuiName().c_str());IM_CHECK(native!=nullptr);
                    if(action==WindowAction::Cascade) IM_CHECK_EQ(native->DockId,0u);
                    else {IM_CHECK_NE(native->DockId,0u);docks.insert(native->DockId);}
                }
                if(action!=WindowAction::Cascade) IM_CHECK_EQ(docks.size(),action==WindowAction::Tabbed?1u:std::size_t(count));
                IM_CHECK(excluded[0]->GetState().pinned);IM_CHECK(excluded[1]->GetState().mode==WindowMode::Minimized);
                IM_CHECK(!excluded[2]->IsVisible());IM_CHECK(!unclaimed->claimed);
                IM_CHECK_EQ(excluded[3]->GetState().dockId,0u);
                IM_CHECK_EQ(unclaimed->GetState().dockId,ImGui::FindWindowSettingsByID(ImHashStr(unclaimed->ImGuiName().c_str()))->DockId);
                IM_CHECK(ImGui::DockBuilderGetNode(unclaimed->GetState().dockId)!=nullptr);
                for(auto* native:GImGui->Windows) if(native->DockId) IM_CHECK(ImGui::DockBuilderGetNode(native->DockId)!=nullptr);
                for(auto* s=GImGui->SettingsWindows.begin();s;s=GImGui->SettingsWindows.next_chunk(s))
                    if(s->DockId)IM_CHECK(ImGui::DockBuilderGetNode(s->DockId)!=nullptr);
                RunOnMainThread(ctx,[&]{IM_CHECK(undo->Undo());});ctx->Yield(4);
                for(const auto& item:before.items) {
                    const auto w=workspace->Find(item.entry.id);IM_CHECK(w!=nullptr);
                    IM_CHECK_EQ(w->IsVisible(),item.state.visible);
                    IM_CHECK_EQ(w->GetState().dockId,item.state.dockId);
                    IM_CHECK(w->GetState().mode==item.state.mode);
                }
                RunOnMainThread(ctx,[&]{IM_CHECK(undo->Redo());});ctx->Yield(4);
                RunOnMainThread(ctx,[&]{IM_CHECK(undo->Undo());});ctx->Yield(4);
                IM_CHECK_EQ(undo->GetUndoDepth(),depth);
                ctx->LogInfo("Arrange action %d, documents %d: undo/redo and protected windows OK",int(action),count);
            }
        }
    };
    test->TeardownFunc=[workspace,saved](ImGuiTestContext* ctx) {
        ctx->Test->GuiFunc=nullptr;
        if(*saved)RunOnMainThread(ctx,[&]{workspace->Restore(**saved);saved->reset();});
        ctx->Yield(3);
    };
    struct RecoveryProbe { bool inject=false;int errors=0; };
    auto probe=std::make_shared<RecoveryProbe>();
    test=IM_REGISTER_TEST(engine,"Window","WIN-03_AssertRecovery");
    test->GuiFunc=[probe](ImGuiTestContext*) {
        if(!probe->inject)return;
        probe->inject=false;
        ImGuiErrorRecoveryState before;ImGui::ErrorRecoveryStoreState(&before);
        ImGui::Begin("WIN stale dock");ImGui::End();
        auto* stale=ImGui::FindWindowByName("WIN stale dock");stale->DockId=0xBAD00BAD;
        ImGui::Begin("WIN recovery probe");
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha,.9f);
        const auto callback=GImGui->ErrorCallback;const auto data=GImGui->ErrorCallbackUserData;
        auto& io=ImGui::GetIO();const bool assertEnabled=io.ConfigErrorRecoveryEnableAssert;
        io.ConfigErrorRecoveryEnableAssert=false;
        GImGui->ErrorCallbackUserData=probe.get();
        GImGui->ErrorCallback=[](ImGuiContext* g,void* data,const char* message) {
            ++static_cast<RecoveryProbe*>(data)->errors;
            if(applicationErrorCallback)applicationErrorCallback(g,applicationErrorData,message);
        };
        // The same routine EndFrame uses; preserve the Test Engine's own error callback afterwards.
        ImGui::ErrorRecoveryTryToRecoverState(&before);
        ImGui::DockBuilderFinish(0);
        IM_CHECK_EQ(stale->DockId,0u);
        GImGui->ErrorCallback=callback;GImGui->ErrorCallbackUserData=data;
        io.ConfigErrorRecoveryEnableAssert=assertEnabled;
    };
    test->TestFunc=[probe](ImGuiTestContext* ctx) {
        IM_CHECK(ImGui::GetIO().ConfigErrorRecovery);
        IM_CHECK(ImGui::GetIO().ConfigErrorRecoveryEnableAssert); // Tests retain hard assertions.
        const auto frame=GImGui->FrameCount;
        RunOnMainThread(ctx,[&] {
            probe->errors=0;
            probe->inject=true;
        });ctx->Yield(4);
        IM_CHECK_GE(probe->errors,3);IM_CHECK_GT(GImGui->FrameCount,frame+2);
        IM_CHECK_EQ(GImGui->StyleVarStack.Size,0);
    };
    test->TeardownFunc=[probe](ImGuiTestContext* ctx) {
        RunOnMainThread(ctx,[&] {
            probe->inject=false;
        });
    };
}
}
int Run(int argc, char** argv, const std::function<void(Application&)>& setup,
        const std::function<void(ImGuiTestEngine*, Application&)>& registerTests) {
    if(argc>1 && (std::string_view(argv[1])=="--sst-minidump" || std::string_view(argv[1])=="--crash-probe" || std::string_view(argv[1])=="--export-diagnostics"))return *HandleEarlyApplicationArguments(argc,argv);
    std::string filter,selfCheck,openProject;
    std::filesystem::path output;
    for (int i=1;i<argc;++i) {
        const std::string arg=argv[i];
        if(arg=="--gui-tests") { if(i+1<argc && argv[i+1][0]!='-') filter=argv[++i]; }
        else if(arg=="--open" && i+1<argc) openProject=argv[++i];
        else if(arg=="--self-check" && i+1<argc) selfCheck=argv[++i];
        else if(arg=="--output" && i+1<argc) output=std::filesystem::absolute(argv[++i]);
        else { std::fprintf(stderr,"Unknown argument: %s\n",argv[i]); return 2; }
    }
    if(output.empty()) { std::fprintf(stderr,"Usage: app --gui-tests [filter] --output <evidence-directory>\n"); return 2; }
    std::filesystem::create_directories(output);
    evidence=output;
    const auto portable=(output/"portable").string();
    _putenv_s("SST_PORTABLE_ROOT",portable.c_str());
    // An empty user override prevents migration of developer settings from the packaged install.
    const auto settings = output / "portable" / std::filesystem::path(argv[0]).stem() / "config" / ConfigManager::UserSettingsFileName;
    if (!std::filesystem::exists(settings)) {
        std::filesystem::create_directories(settings.parent_path());
        std::ofstream file(settings);
        file << "schema_version: 1\n";
        file.close();
        if (!file) throw std::runtime_error("Cannot seed isolated GUI test settings");
    }
    xml=(output/"gui-tests.xml").string();
    std::filesystem::current_path(std::filesystem::absolute(argv[0]).parent_path());
    int result=1;
    try {
        std::string logArgument="--log-file="+(output/"application.log").string();
        char openArg[]="--open";
        char* appArgs[]={argv[0],logArgument.data(),openArg,openProject.data(),nullptr};
        result=RunApplication(openProject.empty()?2:4,appArgs,[&](Application& app) {
            window=glfwGetCurrentContext();
            glfwHideWindow(window); glfwSetWindowSize(window,1366,768); glfwSwapInterval(0);
            auto& io=ImGui::GetIO(); io.IniFilename=nullptr;
            // Hidden in-process windows use one deterministic viewport; OS detach is a separate smoke check.
            io.ConfigFlags &= ~ImGuiConfigFlags_ViewportsEnable;
            ImGuiContextHook pre{};pre.Type=ImGuiContextHookType_NewFramePre;pre.Callback=FrameHook;
            ImGui::AddContextHook(ImGui::GetCurrentContext(),&pre);
            ImGuiContextHook post{};post.Type=ImGuiContextHookType_EndFramePost;post.Callback=CheckHook;
            ImGui::AddContextHook(ImGui::GetCurrentContext(),&post);
            applicationErrorCallback=GImGui->ErrorCallback;applicationErrorData=GImGui->ErrorCallbackUserData;
            engine=ImGuiTestEngine_CreateContext();
            auto& testIO=ImGuiTestEngine_GetIO(engine);
            testIO.ConfigRunSpeed=ImGuiTestRunSpeed_Fast;
            testIO.ConfigFixedDeltaTime=1.0f/60.0f;
            testIO.ConfigLogToFunc=[](ImGuiTestEngine*,ImGuiTestContext*,ImGuiTestVerboseLevel,const char* message,void*) {
                std::fprintf(stdout,"%s",message);std::fflush(stdout);
            };
            testIO.ConfigWatchdogWarning=5;
            testIO.ConfigWatchdogKillTest=10;
            testIO.ConfigWatchdogKillApp=30;
            testIO.ConfigVerboseLevel=ImGuiTestVerboseLevel_Info;
            testIO.ConfigVerboseLevelOnError=ImGuiTestVerboseLevel_Debug;
            testIO.ConfigCaptureOnError=true;
            testIO.ScreenCaptureFunc=Capture;
            testIO.ExportResultsFilename=xml.c_str();
            testIO.ExportResultsFormat=ImGuiTestEngineExportFormat_JUnitXml;
            ImGuiTestEngine_Start(engine,ImGui::GetCurrentContext());
            ImGuiTestEngine_InstallDefaultCrashHandler();
            if(selfCheck=="main-loop-seh")Platform::InstallNativeCrashHandler(nullptr);
            setup(app);
            if(selfCheck.empty()) {registerTests(engine,app);RegisterWindowTests(engine,app);}
            else {
                auto* test=IM_REGISTER_TEST(engine,"Harness",selfCheck.c_str());
                test->GuiFunc=[selfCheck](ImGuiTestContext*) {
                    ImGui::Begin("Harness probe");ImGui::Button("No-op");
                    if(selfCheck=="ids"){ImGui::Button("Duplicate");ImGui::Button("Duplicate");}
                    if(selfCheck.starts_with("multiline")) {
                        static char first[32]{},second[32]{};
                        ImGui::InputTextMultiline("##first",first,sizeof(first));
                        ImGui::InputTextMultiline(selfCheck=="multiline-duplicate"?"##first":"##second",second,sizeof(second));
                    }
                    if(selfCheck=="assert") IM_ASSERT(false);
                    if(selfCheck=="main-loop-exception")MainLoopExceptionProbe();
                    if(selfCheck=="main-loop-seh")RunCrashProbe(CrashProbeMode::Native);
                    ImGui::End();
                };
                test->TestFunc=[selfCheck](ImGuiTestContext* ctx) {
                    if(selfCheck=="noop")ClickAndCheck(ctx,"//Harness probe/No-op",[]{return false;},false);
                    else if(selfCheck=="exception")throw std::runtime_error("Intentional harness exception probe");
                    else ctx->Yield(3);
                };
            }
            ImVector<ImGuiTest*> tests;ImGuiTestEngine_GetTestList(engine,&tests);
            for(auto* test:tests) {
                const auto body=test->TestFunc;
                if(body)test->TestFunc=[body](ImGuiTestContext* ctx) {
                    try {body(ctx);}
                    catch(const std::exception& e){ctx->LogError("Unhandled test/app exception: %s",e.what());IM_CHECK(false);}
                    catch(...){ctx->LogError("Unhandled nonstandard test/app exception");IM_CHECK(false);}
                };
            }
            std::filesystem::current_path(output);
            ImGuiTest* exact=nullptr;
            for(auto* test:tests)if(filter==test->Name) { exact=test;break; }
            if(exact)
                ImGuiTestEngine_QueueTest(engine,exact,ImGuiTestRunFlags_RunFromCommandLine);
            else ImGuiTestEngine_QueueTests(engine,ImGuiTestGroup_Tests,filter.empty()?nullptr:filter.c_str(),ImGuiTestRunFlags_RunFromCommandLine);
        });
    } catch(const std::exception& e) { std::fprintf(stderr,"GUI harness exception: %s\n",e.what()); }
    if(engine) {
        ImGuiTestEngineResultSummary summary{}; ImGuiTestEngine_GetResultSummary(engine,&summary);
        ImGuiTestEngine_PrintResultSummary(engine);
        if(!stopped) ImGuiTestEngine_Export(engine);
        result = result==0 && summary.CountTested>0 && summary.CountTested==summary.CountSuccess ? 0 : 1;
        ImGuiTestEngine_DestroyContext(engine); engine=nullptr;
    }
    return result;
}
}
