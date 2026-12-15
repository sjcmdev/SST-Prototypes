#include <sst/plotlab/host/PlotEditing.hpp>
#include "PlotLabWorkspace.hpp"
#include <gtest/gtest.h>
#include <imgui_internal.h>
#include <implot.h>
#include <implot_internal.h>
#include <sst/plotlab/PlotEditing.hpp>
#include <sst/plotlab/GraphTemplates.hpp>
#include <cmath>
#include <chrono>
#include <thread>
#include "Core/Input/KeymapResolver.hpp"
#include "Core/ScientificRuntime/Python/PythonInterpreter.hpp"
#include "WorksheetPython.hpp"
#include <sst/plotlab/host/HostServices.hpp>
#include <sst/plotlab/host/PlotRaster.hpp>
#include "Core/Threading/ThreadAffinity.hpp"
#include "Core/Presentation/EditorLayer.hpp"
#include <future>
#include <fstream>
#include "../../../Vendor/GLAD/generated/include/glad/gl.h"
#define GLFW_INCLUDE_NONE
#include "../../../Vendor/GLFW/include/GLFW/glfw3.h"
#include <backends/imgui_impl_opengl3.h>
#include <nlohmann/json.hpp>

using namespace SST;
using namespace SST::Prototypes::PlotLab;
namespace SST::Prototypes::PlotLab {
struct WorkspaceTestAccess {
    static void HideOverlayStrips(WorkspacePanel& panel){panel.plotToolbarOpen=panel.toolsToolbarOpen=false;}
    static const auto& ImportView(const ImportPanel& panel){return panel.plotView;}
    static void OriginFormula(WorkspacePanel& panel,const std::string& value){panel.formulaMode=0;panel.formula=value;}
    static const auto& CellText(const WorkspacePanel& panel){return panel.cellText;}
    static void ColumnAction(WorkspacePanel& panel,pl::Id sheet,sst::ui::worksheet::ColumnMenuResult action){panel.ColumnAction(sheet,action);}
    static const auto& MetadataColumns(const WorkspacePanel& panel){return panel.metadataColumns;}
    static void CloseDialogs(WorkspacePanel& panel){panel.metadata=panel.remove=panel.copySource=panel.operationsSheet=0;panel.removeColumns.clear();}
    static auto& View(WorkspacePanel& panel, pl::Id sheet) { return panel.sheetViews[sheet]; }
    static void SelectColumn(WorkspacePanel& panel, pl::Id sheet, pl::Id col, bool shift = false, bool ctrl = false) { panel.SelectColumn(sheet, col, shift, ctrl); }
    static void SelectCell(WorkspacePanel& panel, pl::Id sheet, pl::Id col, pl::Id row, bool shift = false) { panel.SelectCell(sheet, col, row, shift); }
    static void Paste(WorkspacePanel& panel, pl::Id sheet, const char* text) { panel.PasteSelection(sheet, text); }
    static void Mask(WorkspacePanel& panel, pl::Id sheet, bool masked) { panel.MaskSelection(sheet, masked); }
    static void Plot(WorkspacePanel& panel, pl::Id sheet, plot::SeriesKind kind) { panel.PlotSelection(sheet, kind); }
    static pl::Id DialogColumn(const WorkspacePanel& panel) { return panel.metadata; }
    static bool ValuesDialog(const WorkspacePanel& panel) { return panel.valuesDialog; }
    static void BeginGraph(WorkspacePanel& panel, pl::Id graph, pl::Id sheet) { panel.BeginGraphDialog(graph, sheet); }
    static void AddGraph(WorkspacePanel& panel, const std::set<pl::Id>& columns) { panel.availableColumns = columns; panel.AddAvailablePlots(); }
    static void NewSheet(WorkspacePanel& panel, pl::Id book) { panel.NewWorksheet(book); }
    static void NewBook(WorkspacePanel& panel, pl::Id folder) { panel.NewWorkbook(folder); }
    static auto Layout(WorkspacePanel& panel) { panel.PrepareLayout(); return std::pair{panel.explorerDock, panel.contentDock}; }
    static bool LayoutRebuilt(const WorkspacePanel& panel) { return panel.layoutRebuilt; }
    static pl::Id XChoice(WorkspacePanel& panel) { return panel.xChoice; }
    static void Process(WorkspacePanel& panel) { panel.ProcessCommands(); }
    static void Action(WorkspacePanel& panel, const std::string& action) { panel.RunAction(action); }
    static void OpenItem(WorkspacePanel& panel, pl::Id id) { panel.OpenContentsItem(id); }
    static pl::Id FolderDelete(WorkspacePanel& panel,pl::Id id) {panel.state->selected=id;panel.contentsSelection={id};panel.contentsFocused=true;panel.RunAction("clear");return panel.remove;}
    static void PythonFormula(WorkspacePanel& panel, pl::Id id,const std::string& source) {panel.EditColumn(id);panel.valuesDialog=true;panel.formulaMode=1;panel.formula=source;}
    static JobId PreviewJob(const WorkspacePanel& panel) {return panel.previewJob;}
    static const auto& Preview(const WorkspacePanel& panel) {return panel.formulaPreview;}
    static JobId ApplyPython(WorkspacePanel& panel,pl::Id id,const std::string& source) {panel.StartPythonFormula(id,source,false);return panel.pythonRun;}
    static int FormulaMode(const WorkspacePanel& panel) {return panel.formulaMode;}
    static void Script(WorkspacePanel& panel,const std::string& source) {panel.OpenScript(0,source);}
    static JobId ParametersJob(const WorkspacePanel& panel) {return panel.parameterJob;}
    static const auto& Parameters(const WorkspacePanel& panel) {return panel.scriptParameters;}
};
}
class WorksheetUi : public testing::Test {
protected:
    Ref<CommandRegistry> registry = CreateRef<CommandRegistry>();
    Ref<UndoStack> undo = CreateRef<UndoStack>();
    Ref<EventBus> bus = CreateRef<EventBus>();
    Ref<Document> doc = CreateRef<Document>(registry, undo, bus);
    Ref<Session> session = CreateRef<Session>(doc, nullptr, std::filesystem::path{});
    WorkspacePanel panel{session};
    pl::Id sheet = 0;
    std::vector<pl::Id> columns, rows;
    std::string clipboard;
    void SetUp() override {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        auto& platform=ImGui::GetPlatformIO();platform.Platform_ClipboardUserData=&clipboard;
        platform.Platform_GetClipboardTextFn=[](ImGuiContext*){return static_cast<std::string*>(ImGui::GetPlatformIO().Platform_ClipboardUserData)->c_str();};
        platform.Platform_SetClipboardTextFn=[](ImGuiContext*,const char* text){*static_cast<std::string*>(ImGui::GetPlatformIO().Platform_ClipboardUserData)=text;};
        auto& io = ImGui::GetIO(); io.IniFilename = nullptr; io.DisplaySize = {1400, 900}; io.DeltaTime = 1.f / 60;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.ConfigDebugHighlightIdConflicts = true;
        pl::Table table; table.names = {"A", "B", "C"}; table.columns.resize(3);
        for (auto& c : table.columns) c.values() = std::vector<double>{1, 2, 3, 4, 5};
        table.columns[0].role = pl::Role::X; table.columns[1].role = table.columns[2].role = pl::Role::Y;
        doc->Execute(pl::importTable(*doc->project, doc->project->root(), "Book", table));
        sheet = doc->project->children(doc->project->children(doc->project->root()).front()).front();
        columns = doc->project->children(sheet); rows = std::get<pl::Worksheet>(doc->project->object(sheet).data).rows;
        Frame(); Frame();
    }
    GLFWwindow* pixelWindow=nullptr;
    void TearDown() override { ImPlot::DestroyContext(); ImGui::DestroyContext();if(pixelWindow){glfwDestroyWindow(pixelWindow);glfwTerminate();} }
    void Frame(bool dialogs = false) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0}); ImGui::SetNextWindowSize({1300, 800});
        ImGui::Begin("Worksheet test"); panel.WorksheetContents(sheet); ImGui::End();
        if (dialogs) panel.Dialogs();
        ImGui::Render();
        EXPECT_EQ(GImGui->DebugDrawIdConflictsCount, 0);
    }
    ImGuiTable* Table() {
        auto* window = ImGui::FindWindowByName("Worksheet test");
        return GImGui->Tables.GetByKey(ImHashStr("data", 0, window->GetID(std::to_string(sheet).c_str())));
    }
    pl::Id Layer(pl::Id graph) const { return doc->project->children(graph).front(); }
    ImPlotPlot* Chart(pl::Id graph) {
        const auto& surface=session->plotEditors[Layer(graph)].surface;
        return surface ? GImPlot->Plots.GetByKey(surface->inputId) : nullptr;
    }
    void GraphFrame(pl::Id graph) {
        ImGui::NewFrame(); ImGui::SetNextWindowPos({0, 0}); ImGui::SetNextWindowSize({1300, 800});
        ImGui::Begin("Graph test"); panel.GraphContents(graph); ImGui::End(); ImGui::Render();
        EXPECT_EQ(GImGui->DebugDrawIdConflictsCount, 0);
    }
    void Click(ImVec2 point, int button = 0) {
        auto& io = ImGui::GetIO(); io.AddMousePosEvent(point.x, point.y); Frame();
        io.AddMouseButtonEvent(button, true); Frame(); io.AddMouseButtonEvent(button, false); Frame();
    }
    void Key(ImGuiKey key, bool ctrl = false, bool shift = false, bool dialogs = false) {
        auto& io = ImGui::GetIO(); io.AddKeyEvent(ImGuiMod_Ctrl, ctrl); io.AddKeyEvent(ImGuiMod_Shift, shift); io.AddKeyEvent(key, true); Frame(dialogs);
        io.AddKeyEvent(key, false); io.AddKeyEvent(ImGuiMod_Ctrl, false); io.AddKeyEvent(ImGuiMod_Shift, false); Frame(dialogs);
    }
};
static void EnsureWorksheetPython() {
    static PythonInterpreter interpreter;
    if(!PythonInterpreter::IsRuntimeInitialized())ASSERT_TRUE(interpreter.Start());
    InstallWorksheetPython();
}
TEST_F(WorksheetUi, HostShutdownAndCancellationReleaseRealPythonRasterJob) {
    EnsureWorksheetPython();Threading::SetMainThread();
    for(bool cancel:{false,true}) {
        SCOPED_TRACE(cancel?"cancel":"host shutdown");
        auto jobs=CreateRef<JobSystem>(nullptr,1);auto commands=CreateRef<CommandRegistry>();auto keys=CreateRef<KeymapResolver>();
        EditorLayer host;ConfigurePlotHost(host,{{},commands,{},jobs,keys},{});
        Document document(CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),bus,jobs);
        document.Open(Ref<pl::Project>(doc->project->operationSnapshot().release()),{});document.TrustPython();
        pl::GraphSnapshot snapshot;snapshot.ranges={0,1,0,1};snapshot.fontFamily="Arial";
        snapshot.fontFile=(std::filesystem::path(std::getenv("WINDIR"))/"Fonts/arial.ttf").string();
        PythonRequest request;request.worksheet=sheet;
        request.source="import json\nimport _sst_plotlab as native\n";
        request.source+="snapshot = json.loads("+nlohmann::json(pl::snapshotJson(snapshot)).dump()+")\n";
        request.source+="native._plot_scene(snapshot, 96, True)\n";
        const auto id=document.SubmitPython(request);
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(15);
        while(PlotRaster::PendingCount()==0 && std::chrono::steady_clock::now()<deadline && document.PollPython(id).running)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        const auto queued=PlotRaster::PendingCount();
        const bool waiting=document.PollPython(id).running;
        if(cancel)document.CancelPython(id);else host.OnBeforeJobsShutdown();
        auto joined=std::async(std::launch::async,[&]{jobs->Shutdown(true);});
        const auto ready=joined.wait_for(std::chrono::seconds(2));
        PlotRaster::Stop();joined.get();
        EXPECT_TRUE(waiting)<<document.PollPython(id).error;EXPECT_EQ(queued,1);
        EXPECT_EQ(ready,std::future_status::ready);EXPECT_FALSE(document.PollPython(id).ok);
        host.OnDetach();PlotRaster::Start();
    }
}
TEST_F(WorksheetUi, EmbeddedRuntimeLoadsNumpyFromItsOwnEnvironment) {
#if DS_PYTHON_CAPI_AVAILABLE
    static PythonInterpreter interpreter;
    if (!PythonInterpreter::IsRuntimeInitialized()) ASSERT_TRUE(interpreter.Start());
    const auto gil = PythonInterpreter::AcquireRuntimeGil();
    const int result = PyRun_SimpleString(
        "import sys, numpy as np\n"
        "from pathlib import Path\n"
        "assert Path(np.__file__).resolve().is_relative_to(Path(sys.prefix).resolve())\n"
        "assert (np.sqrt(np.array([1., 4., 9.])) * 10 + np.arange(1, 4)).tolist() == [11., 22., 33.]\n");
    PythonInterpreter::ReleaseRuntimeGil(gil);
    EXPECT_EQ(result, 0);
#else
    GTEST_SKIP() << "Embedded Python is unavailable";
#endif
}
TEST_F(WorksheetUi, PythonColdStartPreview) {
    static PythonInterpreter interpreter;
    if(!PythonInterpreter::IsRuntimeInitialized())ASSERT_TRUE(interpreter.Start());
    std::string pasted;
    for(int row=1;row<=20;++row)pasted+=std::to_string(row*row)+"\t0\n";
    WorkspaceTestAccess::SelectCell(panel,sheet,columns[0],rows[0]);
    WorkspaceTestAccess::Paste(panel,sheet,pasted.c_str());
    WorkspaceTestAccess::SelectColumn(panel,sheet,columns[1]);Key(ImGuiKey_Q,true,false,true);
    const std::string source="np.sqrt(A) * 10 + i";
    WorkspaceTestAccess::PythonFormula(panel,columns[1],source);
    for(int n=0;n<30;++n)Frame(true);
    const auto job=WorkspaceTestAccess::PreviewJob(panel);
    const auto result=job?doc->WaitPython(job):WorkspaceTestAccess::Preview(panel);
    ASSERT_TRUE(result.ok)<<result.error;
    ASSERT_EQ(result.preview.size(),20u);
    for(int row=1;row<=20;++row)EXPECT_DOUBLE_EQ(result.preview[row-1],11*row);
    const auto applied=doc->WaitPython(WorkspaceTestAccess::ApplyPython(panel,columns[1],source));
    ASSERT_TRUE(applied.ok)<<applied.error;
    doc->project->recompute().wait();
    doc->Execute(doc->project->setCells(columns[0],0,std::vector<double>{100}));
    doc->project->recompute().wait();
    const auto& values=std::get<std::vector<double>>(std::get<pl::Column>(doc->project->object(columns[1]).data).values());
    ASSERT_EQ(values.size(),20u);EXPECT_DOUBLE_EQ(values[0],101);EXPECT_DOUBLE_EQ(values[19],220);
    Key(ImGuiKey_Escape,false,false,true);
}
TEST_F(WorksheetUi, PythonColdStartCompletionAndConsoleVariables) {
    static PythonInterpreter interpreter;
    if(!PythonInterpreter::IsRuntimeInitialized())ASSERT_TRUE(interpreter.Start());
    PythonRequest request;request.action=PythonAction::Completion;request.worksheet=sheet;request.source="sheets.";
    const auto completed=doc->WaitPython(doc->SubmitPython(request));
    ASSERT_TRUE(completed.ok)<<completed.error;
    EXPECT_TRUE(std::any_of(completed.completions.begin(),completed.completions.end(),[](const auto& c){return c.insert=="new";}));
    request.action=PythonAction::Console;request.source="iv = sheet";
    ASSERT_TRUE(doc->WaitPython(doc->SubmitPython(request)).ok);
    request.action=PythonAction::Completion;request.source="iv.";request.consoleSession=1;
    const auto variables=doc->WaitPython(doc->SubmitPython(request));
    ASSERT_TRUE(variables.ok)<<variables.error;
    EXPECT_TRUE(std::any_of(variables.completions.begin(),variables.completions.end(),[](const auto& c){return c.insert=="A";}));
}
TEST_F(WorksheetUi, PythonColdStartScriptRunAndStop) {
    static PythonInterpreter interpreter;
    if(!PythonInterpreter::IsRuntimeInitialized())ASSERT_TRUE(interpreter.Start());
    WorkspaceTestAccess::Script(panel,"print('embedded script')\nsheet.B[0] = 7");
    const auto parameters=WorkspaceTestAccess::ParametersJob(panel);
    ASSERT_NE(parameters,0);ASSERT_TRUE(doc->WaitPython(parameters).ok);
    ImGui::NewFrame();panel.PythonWindows();ImGui::Render();
    EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);
    PythonRequest request;request.worksheet=sheet;request.source="print('embedded script')\nsheet.B[0] = 7";
    const auto run=doc->WaitPython(doc->SubmitPython(request));
    ASSERT_TRUE(run.ok)<<run.error;EXPECT_EQ(run.output,"embedded script\n");
    EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc->project->object(columns[1]).data).values())[0],7);
    request.source="import builtins\nbuiltins._plotlab_stop_started = True\nsheet.B[0] = 99\nwhile True:\n    pass";
    const auto depth=undo->GetUndoDepth();const auto job=doc->SubmitPython(request);
    // Cancel a running interpreter, rather than only a queued job.
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    bool started=false;
    while(!started && std::chrono::steady_clock::now()<deadline) {
        const auto gil=PythonInterpreter::AcquireRuntimeGil();
        started=PyDict_GetItemString(PyEval_GetBuiltins(),"_plotlab_stop_started")!=nullptr;
        PythonInterpreter::ReleaseRuntimeGil(gil);
        std::this_thread::yield();
    }
    doc->CancelPython(job);const auto stopped=doc->WaitPython(job);
    EXPECT_TRUE(started);
    const auto gil=PythonInterpreter::AcquireRuntimeGil();
    if(started)EXPECT_EQ(PyDict_DelItemString(PyEval_GetBuiltins(),"_plotlab_stop_started"),0);
    PythonInterpreter::ReleaseRuntimeGil(gil);
    EXPECT_FALSE(stopped.ok);EXPECT_EQ(stopped.errorCode,PythonErrorCode::Cancelled);
    EXPECT_EQ(undo->GetUndoDepth(),depth);
    EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc->project->object(columns[1]).data).values())[0],7);
}
TEST_F(WorksheetUi, PythonCtrlQPreviewCompletionAutoRecalcAndLegacyMode) {
    EnsureWorksheetPython();
    WorkspaceTestAccess::SelectColumn(panel,sheet,columns[1]);Key(ImGuiKey_Q,true,false,true);
    ASSERT_TRUE(WorkspaceTestAccess::ValuesDialog(panel));
    WorkspaceTestAccess::PythonFormula(panel,columns[1],"np.asarray(A) * 2 + i");
    for(int n=0;n<30;++n)Frame(true);
    const auto previewJob=WorkspaceTestAccess::PreviewJob(panel);
    const auto preview=previewJob?doc->WaitPython(previewJob):WorkspaceTestAccess::Preview(panel);ASSERT_FALSE(preview.running);ASSERT_TRUE(preview.ok)<<preview.error;
    Frame(true);EXPECT_EQ(WorkspaceTestAccess::Preview(panel).preview,(std::vector<double>{3,6,9,12,15}));
    const auto applied=doc->WaitPython(WorkspaceTestAccess::ApplyPython(panel,columns[1],"np.asarray(A) * 2 + i"));ASSERT_TRUE(applied.ok)<<applied.error;
    doc->project->recompute().wait();
    doc->Execute(doc->project->setCells(columns[0],0,std::vector<double>{10}));doc->project->recompute().wait();
    EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc->project->object(columns[1]).data).values())[0],21);
    PythonRequest completion;completion.action=PythonAction::Completion;completion.source="np.log";completion.worksheet=sheet;
    const auto completions=doc->WaitPython(doc->SubmitPython(completion));ASSERT_TRUE(completions.ok)<<completions.error;
    EXPECT_TRUE(std::any_of(completions.completions.begin(),completions.completions.end(),[](const auto& c){return c.insert=="log10" && !c.signature.empty() && !c.documentation.empty();}));
    pl::Formula old;old.expression="col(A)*2";doc->SetColumnValues(columns[1],old);doc->project->recompute().wait();
    EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc->project->object(columns[1]).data).values())[0],20);
    const auto indexed=doc->WaitPython(WorkspaceTestAccess::ApplyPython(panel,columns[1],"sheet.columns[0] * 2"));ASSERT_TRUE(indexed.ok)<<indexed.error;doc->project->recompute().wait();
    std::vector<pl::Object> reordered;for(std::size_t pos=0;pos<columns.size();++pos){auto moved=doc->project->object(columns[pos]);moved.order=pos==2?0:pos+1;reordered.push_back(std::move(moved));}
    doc->Execute(doc->project->change("Move before source",std::move(reordered)));doc->project->recompute().wait();
    EXPECT_EQ(doc->project->children(sheet).front(),columns[2]);
    EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc->project->object(columns[1]).data).values())[0],20);
    Key(ImGuiKey_Escape,false,false,true);
}
TEST_F(WorksheetUi, PythonPreviewReportsRowAndDoesNotChangeDataOrHistory) {
    EnsureWorksheetPython();
    doc->Execute(doc->project->setCells(columns[0],0,std::vector<double>{1,-1,3,4,5}));
    doc->SetMasks(columns[0],{true,false,false,false,false});
    const auto depth=undo->GetUndoDepth();
    WorkspaceTestAccess::PythonFormula(panel,columns[1],"np.log(A)");
    for(int n=0;n<30;++n)Frame(true);
    const auto id=WorkspaceTestAccess::PreviewJob(panel);
    const auto result=id?doc->WaitPython(id):WorkspaceTestAccess::Preview(panel);ASSERT_FALSE(result.running);EXPECT_FALSE(result.ok);EXPECT_NE(result.error.find("row 2"),std::string::npos)<<result.error;
    Frame(true);EXPECT_EQ(undo->GetUndoDepth(),depth);EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc->project->object(columns[1]).data).values())[1],2);
    Key(ImGuiKey_Escape,false,false,true);
}
TEST_F(WorksheetUi, PythonTrustBlocksPreviewAndScriptUntilExplicitTrust) {
    EnsureWorksheetPython();
    doc->SaveScript("Untrusted","print('no automatic execution')");
    auto snapshot=Ref<pl::Project>(doc->project->operationSnapshot().release());doc->Open(snapshot,{});
    ASSERT_FALSE(doc->PythonTrusted());ASSERT_TRUE(doc->HasPython());
    // Render the same banner used in Project Explorer without a desktop backend.
    ImGui::NewFrame();ImGui::Begin("Trust fixture");panel.PythonTrustBanner();EXPECT_EQ(GImGui->LastItemData.ID,0u);ImGui::End();ImGui::Render();
    WorkspaceTestAccess::PythonFormula(panel,columns[1],"A*2");
    for(int n=0;n<30;++n)Frame(true);
    EXPECT_EQ(WorkspaceTestAccess::PreviewJob(panel),0);
    PythonRequest script;script.source="sheet.A[:] = [99]";script.worksheet=sheet;
    EXPECT_THROW(doc->SubmitPython(script),std::invalid_argument);
    doc->TrustPython();EXPECT_TRUE(doc->WaitPython(doc->SubmitPython(script)).ok);
    EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc->project->object(columns[0]).data).values())[0],99);
    Key(ImGuiKey_Escape,false,false,true);
}
TEST_F(WorksheetUi, PythonScriptEditorRendersParametersAndCancellationKeepsData) {
    EnsureWorksheetPython();
    WorkspaceTestAccess::Script(panel,"params(area=.105, T=(200,330))\nprint(area, T)");
    auto id=WorkspaceTestAccess::ParametersJob(panel);ASSERT_NE(id,0);ASSERT_TRUE(doc->WaitPython(id).ok);
    for(int frame=0;frame<3;++frame){ImGui::NewFrame();panel.PythonWindows();ImGui::Render();EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);}
    ASSERT_EQ(WorkspaceTestAccess::Parameters(panel).size(),2);
    auto* window=ImGui::FindWindowByName("Python Script");ASSERT_NE(window,nullptr);EXPECT_GT(window->Size.x,600);
    PythonRequest run;run.source="sheet.A[0] = 99\nwhile True:\n    pass";run.worksheet=sheet;
    const auto depth=undo->GetUndoDepth();id=doc->SubmitPython(run);doc->CancelPython(id);const auto result=doc->WaitPython(id);
    EXPECT_FALSE(result.ok);EXPECT_EQ(result.errorCode,PythonErrorCode::Cancelled);EXPECT_EQ(undo->GetUndoDepth(),depth);
    EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc->project->object(columns[0]).data).values())[0],1);
}
TEST_F(WorksheetUi, HeaderClickShiftControlAndKeyboardContext) {
    auto* table = Table(); ASSERT_NE(table, nullptr);
    const float y = table->OuterRect.Min.y + ImGui::GetTextLineHeight() / 2 + 3;
    Click({(table->Columns[2].MinX + table->Columns[2].MaxX) / 2, y});
    EXPECT_EQ(WorkspaceTestAccess::View(panel, sheet).columns, (std::set<pl::Id>{columns[1]}));
    EXPECT_EQ(WorkspaceTestAccess::DialogColumn(panel), 0);
    ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, true); Frame();
    Click({(table->Columns[3].MinX + table->Columns[3].MaxX) / 2, y});
    ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, false); Frame();
    EXPECT_EQ(WorkspaceTestAccess::View(panel, sheet).columns, (std::set<pl::Id>{columns[1], columns[2]}));
    Key(ImGuiKey_F10, false, true);
    EXPECT_GT(GImGui->OpenPopupStack.Size, 0);
    Click({1280, 770});
    EXPECT_EQ(GImGui->OpenPopupStack.Size, 0);
}
TEST_F(WorksheetUi, CellRangesArrowsAndPlainPasteUndoAreAtomic) {
    WorkspaceTestAccess::SelectCell(panel, sheet, columns[1], rows[1]);
    WorkspaceTestAccess::SelectCell(panel, sheet, columns[2], rows[3], true);
    EXPECT_EQ(doc->project->selection().rows, (std::vector<pl::Id>{rows[1], rows[2], rows[3]}));
    EXPECT_EQ(WorkspaceTestAccess::View(panel, sheet).columns.size(), 2);
    Key(ImGuiKey_DownArrow, false, true);
    EXPECT_EQ(doc->project->selection().rows.size(), 4);
    WorkspaceTestAccess::SelectCell(panel, sheet, columns[1], rows[0]);
    const auto depth = undo->GetUndoDepth();
    WorkspaceTestAccess::Paste(panel, sheet, "10\t20\n30\t40\n");
    EXPECT_EQ(undo->GetUndoDepth(), depth + 1);
    EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc->project->object(columns[2]).data).values())[1], 40);
    ASSERT_TRUE(undo->Undo());
    EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc->project->object(columns[1]).data).values())[0], 1);
    EXPECT_THROW(WorkspaceTestAccess::Paste(panel, sheet, "10\tBAD"), std::invalid_argument);
    EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc->project->object(columns[1]).data).values())[0], 1);
}
TEST_F(WorksheetUi, MouseDragExtendsFromPressedCellAndShiftClickKeepsAnchor) {
    auto* table = Table(); ASSERT_NE(table, nullptr);
    const float rowHeight = table->RowPosY2 - table->RowPosY1;
    const float top = table->RowPosY1 - rowHeight * static_cast<float>(rows.size() - 1);
    auto& io = ImGui::GetIO();
    io.AddMousePosEvent((table->Columns[2].MinX + table->Columns[2].MaxX) / 2, top + rowHeight / 2); Frame();
    io.AddMouseButtonEvent(0, true); Frame();
    io.AddMousePosEvent((table->Columns[3].MinX + table->Columns[3].MaxX) / 2, top + rowHeight * 3.5f); Frame();
    io.AddMouseButtonEvent(0, false); Frame();
    EXPECT_EQ(doc->project->selection().rows, (std::vector<pl::Id>{rows[0], rows[1], rows[2], rows[3]}));
    EXPECT_EQ(WorkspaceTestAccess::View(panel, sheet).columns, (std::set<pl::Id>{columns[1], columns[2]}));
    io.AddKeyEvent(ImGuiMod_Shift, true); Frame();
    Click({(table->Columns[3].MinX + table->Columns[3].MaxX) / 2, top + rowHeight * 4.5f});
    io.AddKeyEvent(ImGuiMod_Shift, false); Frame();
    EXPECT_EQ(doc->project->selection().rows.size(), 5u);
}
TEST_F(WorksheetUi, GridStartsBelowOneToolbarAndSeventyColumnsScroll) {
    for (int n = 3; n < 70; ++n) doc->AddColumn(sheet);
    Frame(); Frame();
    const auto* table = Table(); ASSERT_NE(table, nullptr);
    EXPECT_EQ(table->ColumnsCount, 71);
    EXPECT_LT(table->OuterRect.Min.y, 100);
    EXPECT_GT(table->OuterRect.GetHeight(), 600);
    EXPECT_GT(table->InnerWindow->ScrollMax.x, 0);
    auto& io = ImGui::GetIO(); io.AddMousePosEvent(500, 300); Frame(); io.AddKeyEvent(ImGuiMod_Ctrl, true); io.AddMouseWheelEvent(0, 1); Frame();
    EXPECT_GT(WorkspaceTestAccess::View(panel, sheet).zoom, 1);
    io.AddKeyEvent(ImGuiMod_Ctrl, false); Frame();
}
TEST_F(WorksheetUi, ShortcutsOpenSeparateDialogsEscapeAndAddColumns) {
    WorkspaceTestAccess::SelectColumn(panel, sheet, columns[1]);
    Key(ImGuiKey_Q, true, false, true);
    EXPECT_EQ(WorkspaceTestAccess::DialogColumn(panel), columns[1]);
    EXPECT_TRUE(WorkspaceTestAccess::ValuesDialog(panel));
    auto* values = ImGui::FindWindowByName("Set Values"); ASSERT_NE(values, nullptr);
    EXPECT_GE(values->Size.x, 560);
    Key(ImGuiKey_Escape, false, false, true);
    EXPECT_EQ(WorkspaceTestAccess::DialogColumn(panel), 0);
    Key(ImGuiKey_F4, false, false, true);
    EXPECT_FALSE(WorkspaceTestAccess::ValuesDialog(panel));
    auto* properties = ImGui::FindWindowByName("Column Properties"); ASSERT_NE(properties, nullptr);
    EXPECT_GE(properties->Size.x, 560);
    Key(ImGuiKey_Escape, false, false, true);
    Key(ImGuiKey_D, true, false, true);  // kbvs2 (Origin): Ctrl+D adds one column, no dialog
    EXPECT_EQ(doc->project->children(sheet).size(), 4);
    EXPECT_EQ(ImGui::FindWindowByName("Add columns"),nullptr);
    auto& io = ImGui::GetIO(); io.AddKeyEvent(ImGuiMod_Alt, true); Key(ImGuiKey_D, true, false, true); io.AddKeyEvent(ImGuiMod_Alt, false); Frame(true);
    ASSERT_NE(ImGui::FindWindowByName("Add columns"),nullptr);  // Ctrl+Alt+D: Add New Columns... dialog
    Key(ImGuiKey_Enter,false,false,true);
    EXPECT_EQ(doc->project->children(sheet).size(), 5);
}
TEST_F(WorksheetUi, TypedSetValuesAndMaskPreserveSourceAndExcludeAnalysis) {
    WorkspaceTestAccess::SelectCell(panel, sheet, columns[0], rows[1]);
    WorkspaceTestAccess::Mask(panel, sheet, true);
    EXPECT_NE(doc->project->maskColor(columns[0], 1), 0u);
    const auto values = doc->project->analysisValues(columns[0]);
    EXPECT_EQ(std::count_if(values.begin(), values.end(), [](double n) { return std::isfinite(n); }), 4);
    pl::Formula f; f.expression = "col(A)*2"; f.excludeMasked = true;
    doc->SetColumnValues(columns[1], std::move(f)); doc->project->recompute().wait();
    const auto& result = std::get<std::vector<double>>(std::get<pl::Column>(doc->project->object(columns[1]).data).values());
    EXPECT_EQ(result[0], 2); EXPECT_TRUE(std::isnan(result[1]));
    EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc->project->object(columns[0]).data).values())[1], 2);
    WorkspaceTestAccess::Mask(panel, sheet, false);
    EXPECT_EQ(doc->project->maskColor(columns[0], 1), 0u);
}
TEST_F(WorksheetUi, PlotSelectionCreatesSecondGraphAndLayerContentsAddsAndRemoves) {
    WorkspaceTestAccess::SelectColumn(panel, sheet, columns[1]);
    WorkspaceTestAccess::SelectColumn(panel, sheet, columns[2], true);
    WorkspaceTestAccess::Plot(panel, sheet, plot::SeriesKind::LineScatter);
    ASSERT_EQ(session->graphs.size(), 1u); const auto first = *session->graphs.begin();
    auto layer = doc->project->children(first).front();
    EXPECT_EQ(doc->project->children(layer).size(), 2u);
    WorkspaceTestAccess::Plot(panel, sheet, plot::SeriesKind::Column);
    ASSERT_EQ(session->graphs.size(), 2u);
    WorkspaceTestAccess::BeginGraph(panel, first, sheet); Frame(true);
    auto* contents = ImGui::FindWindowByName("Layer Contents"); ASSERT_NE(contents, nullptr);
    EXPECT_GE(contents->Size.x, 680);
    WorkspaceTestAccess::AddGraph(panel, {columns[1]});
    EXPECT_EQ(doc->project->children(layer).size(), 3u);
    const auto added = doc->project->children(layer).back();
    doc->Execute(doc->project->change("Remove from layer", {}, {added}));
    EXPECT_EQ(doc->project->children(layer).size(), 2u);
    ASSERT_TRUE(undo->Undo()); EXPECT_EQ(doc->project->children(layer).size(), 3u);
    Key(ImGuiKey_Escape, false, false, true);
}
TEST_F(WorksheetUi, ImplicitXColumnBoundsGroupColoursAndF2UseSharedEditor) {
    auto object = doc->project->object(columns[0]); std::get<pl::Column>(object.data).role = pl::Role::Y;
    doc->Execute(doc->project->change("No X designation", {std::move(object)}));
    const auto graph = doc->PlotColumns(sheet, {columns[1], columns[2]}, plot::SeriesKind::Column);
    const auto layer = doc->project->children(graph).front(); const auto plots = doc->project->children(layer);
    const auto entry = doc->project->series(plots[0]);
    EXPECT_EQ(entry.data.x[0], 1); EXPECT_EQ(entry.data.x[4], 5);
    plot::PlotSpec spec; spec.autoFit = plot::AutoFit::Once;
    const auto bounds = plot::ResolveBounds(spec, &entry, 1, {}); ASSERT_TRUE(bounds);
    EXPECT_LT(bounds->minX, 1); EXPECT_LE(bounds->minY, 0);
    plot::PlotEdit edit; edit.kind = plot::PlotEditKind::GroupColors; edit.series = {std::to_string(plots[0])};
    doc->Execute(pl::editPlot(*doc->project, layer, edit));
    EXPECT_NE(doc->project->series(plots[0]).style.color, doc->project->series(plots[1]).style.color);
    const auto roundtrip = pl::Project::fromJson(doc->project->toJson());
    EXPECT_EQ(roundtrip.series(plots[0]).kind, plot::SeriesKind::Column);
    GraphFrame(graph); GraphFrame(graph);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_F2, true); GraphFrame(graph);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_F2, false); GraphFrame(graph);
    EXPECT_TRUE(session->plotEditors[Layer(graph)].details);
    EXPECT_FALSE(session->plotEditors[Layer(graph)].selected.empty());
}
TEST_F(WorksheetUi, NewProjectDiscardsOldDialogAndSelection) {
    WorkspaceTestAccess::SelectColumn(panel, sheet, columns[1]); Key(ImGuiKey_Q, true, false, true);
    ASSERT_NE(WorkspaceTestAccess::DialogColumn(panel), 0u);
    doc->New();
    pl::Table table; table.names = {"X", "Y"}; table.columns.resize(2);
    table.columns[0].role = pl::Role::X; table.columns[1].role = pl::Role::Y;
    for (auto& c : table.columns) c.values() = std::vector<double>{10, 20};
    doc->Execute(pl::importTable(*doc->project, doc->project->root(), "Replacement", table));
    sheet = doc->project->children(doc->project->children(doc->project->root()).front()).front();
    Frame(true);
    EXPECT_EQ(WorkspaceTestAccess::DialogColumn(panel), 0u);
    EXPECT_TRUE(WorkspaceTestAccess::View(panel, sheet).columns.empty());
    EXPECT_EQ(GImGui->OpenPopupStack.Size, 0);
}
TEST_F(WorksheetUi, SheetTabsUseWorkbookIdentityAndCreateUsableGrid) {
    const auto book = doc->project->object(sheet).parent;
    WorkspaceTestAccess::NewSheet(panel, book); const auto second = session->selected;
    ASSERT_NE(second, sheet); EXPECT_EQ(doc->project->children(second).size(), 2u);
    EXPECT_EQ(std::get<pl::Worksheet>(doc->project->object(second).data).rows.size(), 30u);
    Frame(); Frame();
    auto* window = ImGui::FindWindowByName("Worksheet test");
    auto* tabs = GImGui->TabBars.GetByKey(ImHashStr("Sheets", 0, window->GetID(("book" + std::to_string(book)).c_str())));
    ASSERT_NE(tabs, nullptr); ASSERT_GE(tabs->Tabs.Size, 2);
    Click({tabs->BarRect.Min.x + tabs->Tabs[1].Offset + tabs->Tabs[1].Width / 2, tabs->BarRect.GetCenter().y});
    EXPECT_EQ(session->selected, second);
    ASSERT_TRUE(undo->Undo()); EXPECT_FALSE(doc->project->objects().contains(second));
}
TEST_F(WorksheetUi, ProgrammaticSheetSelectionDoesNotRefocusPreviousTab) {
    const auto first=sheet;const auto book=doc->project->object(sheet).parent;
    WorkspaceTestAccess::NewSheet(panel,book);const auto second=session->selected;
    for(auto selected:{second,first,second}) {
        session->Show(selected);sheet=selected;
        for(int frame=0;frame<8;++frame) {
            session->activate=0;Frame();
            EXPECT_EQ(session->selected,selected);EXPECT_EQ(session->activate,0);
        }
    }
}
TEST_F(WorksheetUi, GraphContextAndMaskedSnapshotKeepSourceValues) {
    const auto graph = doc->PlotColumns(sheet, {columns[1]}, plot::SeriesKind::LineScatter);
    WorkspaceTestAccess::SelectCell(panel, sheet, columns[1], rows[1]); WorkspaceTestAccess::Mask(panel, sheet, true);
    GraphFrame(graph); GraphFrame(graph);
    auto* window = ImGui::FindWindowByName("Graph test"); auto* chart = Chart(graph);
    ASSERT_NE(chart, nullptr); const auto point = chart->PlotRect.GetCenter();
    auto& io = ImGui::GetIO(); io.AddMousePosEvent(point.x, point.y); GraphFrame(graph);
    io.AddMouseButtonEvent(1, true); GraphFrame(graph); io.AddMouseButtonEvent(1, false); GraphFrame(graph);
    ASSERT_GT(GImGui->OpenPopupStack.Size, 0);
    ASSERT_NE(GImGui->OpenPopupStack.back().Window, nullptr);
    EXPECT_EQ(GImGui->OpenPopupStack.back().PopupId, GImGui->OpenPopupStack.back().Window->ParentWindow->GetID("Graph actions"));
    const auto snapshot = pl::snapshotGraph(*doc->project, graph, session->views.at(Layer(graph)), std::array<double,2>{100, 70});
    ASSERT_EQ(snapshot->series.size(), 1u); EXPECT_EQ(snapshot->series[0].maskedRows, (std::vector<std::size_t>{1}));
    EXPECT_EQ(snapshot->series[0].y[1], 2); EXPECT_EQ(snapshot->widthMm, 100);
    const auto restored = pl::snapshotFromJson(pl::snapshotJson(*snapshot));
    EXPECT_EQ(restored.series[0].maskedRows, snapshot->series[0].maskedRows);
    EXPECT_THROW(pl::snapshotGraph(*doc->project, graph, session->views.at(Layer(graph)), std::array<double,2>{-1, 70}), std::invalid_argument);
}
TEST_F(WorksheetUi, UnmaskCellPreservesOtherCellsFromWholeRowMask) {
    auto o = doc->project->object(sheet); std::get<pl::Worksheet>(o.data).masks[rows[1]] = IM_COL32(255, 65, 65, 180);
    doc->Execute(doc->project->change("Mask row", {std::move(o)}));
    WorkspaceTestAccess::SelectCell(panel, sheet, columns[1], rows[1]); WorkspaceTestAccess::Mask(panel, sheet, false);
    EXPECT_EQ(doc->project->maskColor(columns[1], 1), 0u);
    EXPECT_NE(doc->project->maskColor(columns[0], 1), 0u);
    EXPECT_NE(doc->project->maskColor(columns[2], 1), 0u);
    ASSERT_TRUE(undo->Undo()); EXPECT_NE(doc->project->maskColor(columns[1], 1), 0u);
}
TEST(PlotLabFontErrors, MissingDependenciesAreShortAndNeverExposeTracebacks) {
    const auto message = FriendlyFontError("Traceback (most recent call last):\n  File export.py, line 1\nModuleNotFoundError: No module named 'matplotlib'\n");
    EXPECT_EQ(message.find("Traceback"), std::string::npos); EXPECT_LT(message.size(), 150u);
    EXPECT_NE(message.find("dependencies"), std::string::npos);
    EXPECT_EQ(FriendlyFontError("Embedded Python is unavailable").find("Traceback"), std::string::npos);
}
TEST_F(WorksheetUi, SelectionPaintsAccentCellsAndActiveOutlineAtUiScale) {
    ImGui::GetStyle().FontScaleMain = .75f;
    ImGui::GetStyle().Colors[ImGuiCol_Header] = {0,0,0,0};
    WorkspaceTestAccess::SelectColumn(panel, sheet, columns[1]); Frame(); Frame();
    const auto count = [&](ImU32 color) {
        unsigned found = 0; const auto* table = Table();
        for (const auto* window : GImGui->Windows) if (window->Active)
            for (const auto& v : window->DrawList->VtxBuffer) if (v.col == color && table->OuterRect.Contains(v.pos)) ++found;
        return found;
    };
    EXPECT_GT(count(ImGui::ColorConvertFloat4ToU32({.941f,.541f,.141f,.12f})), 16u);
    WorkspaceTestAccess::SelectCell(panel, sheet, columns[1], rows[1]);
    WorkspaceTestAccess::SelectCell(panel, sheet, columns[2], rows[3], true); Frame();
    EXPECT_GT(count(ImGui::ColorConvertFloat4ToU32({.941f,.541f,.141f,.12f})), 16u);
    EXPECT_GT(count(ImGui::ColorConvertFloat4ToU32({.941f,.541f,.141f,1})), 0u);
    EXPECT_EQ(WorkspaceTestAccess::View(panel, sheet).columns.size(), 2u);
    EXPECT_EQ(doc->project->selection().rows.size(), 3u);
    auto* table = Table();
    EXPECT_NEAR(table->RowPosY2 - table->RowPosY1, ImGui::FindWindowByName("Worksheet test")->FontRefSize + ImGui::GetStyle().CellPadding.y * 2, 1);
}
TEST_F(WorksheetUi, EmptyCellDisplayIsBlankWhileCopyKeepsPrecision) {
    doc->Execute(doc->project->setCells(columns[1], 0, std::vector<double>{std::numeric_limits<double>::quiet_NaN(), 1.23456789012345}));
    EXPECT_TRUE(pl::formatValue(std::numeric_limits<double>::quiet_NaN(), {}).empty());
    EXPECT_EQ(pl::fullPrecision(1.23456789012345), "1.23456789012345");
    Frame(); EXPECT_EQ(GImGui->DebugDrawIdConflictsCount, 0);
}
TEST_F(WorksheetUi, NormalRescalesDataAndFormulaEditsWithMarginAndFixedAxisStaysFixed) {
    const auto graph = doc->PlotColumns(sheet, {columns[1]}, plot::SeriesKind::LineScatter);
    GraphFrame(graph); GraphFrame(graph);
    doc->Execute(doc->project->setCells(columns[1], 0, std::vector<double>{0, 100, 200, 300, 400}));
    GraphFrame(graph); ASSERT_TRUE(session->views[Layer(graph)].viewport);
    EXPECT_GT(session->views[Layer(graph)].viewport->maxY, 400);
    pl::Formula formula; formula.expression = "col(A)*.2";
    doc->SetColumnValues(columns[1], formula); doc->project->recompute().wait(); GraphFrame(graph);
    EXPECT_LT(session->views[Layer(graph)].viewport->maxY, 2);
    EXPECT_GT(session->views[Layer(graph)].viewport->maxY, 1);
    const auto layer = doc->project->children(graph).front();
    plot::PlotEdit edit; edit.kind = plot::PlotEditKind::Axis; edit.side = plot::AxisSide::Left;
    edit.axis = std::get<pl::Layer>(doc->project->object(layer).data).spec.y;
    edit.axis->range = std::array<double,2>{-10, 500}; edit.axis->rescale = plot::RescaleMode::Fixed;
    doc->Execute(pl::editPlot(*doc->project, layer, edit)); GraphFrame(graph);
    doc->Execute(doc->project->setCells(columns[0], 0, std::vector<double>{10, 20, 30, 40, 50}));
    doc->project->recompute().wait(); GraphFrame(graph);
    EXPECT_DOUBLE_EQ(session->views[Layer(graph)].viewport->minY, -10); EXPECT_DOUBLE_EQ(session->views[Layer(graph)].viewport->maxY, 500);
    EXPECT_GT(session->views[Layer(graph)].viewport->maxX, 50);
    auto* window = ImGui::FindWindowByName("Graph test"); auto* plot = Chart(graph);
    ASSERT_NE(plot, nullptr);EXPECT_NEAR(plot->FrameRect.GetWidth()/plot->FrameRect.GetHeight(),window->WorkRect.GetWidth()/window->WorkRect.GetHeight(),.6f); /* OWN-30: page = window area, frame fills it. */
    EXPECT_GT(plot->PlotRect.GetWidth(),0);
}
TEST_F(WorksheetUi, GraphNamesAndLayerContentsUseRealDesignatedXAndMaskedStylePersists) {
    const auto graph = doc->PlotColumns(sheet, {columns[1]}, plot::SeriesKind::LineScatter);
    EXPECT_EQ(doc->project->object(graph).name, "Graph1");
    const auto second = doc->PlotColumns(sheet, {columns[1]}, plot::SeriesKind::Scatter);
    EXPECT_EQ(doc->project->object(second).name, "Graph2");
    WorkspaceTestAccess::BeginGraph(panel, graph, 0); EXPECT_EQ(WorkspaceTestAccess::XChoice(panel), columns[0]);
    const auto layer = doc->project->children(graph).front(), series = doc->project->children(layer).front();
    EXPECT_EQ(doc->project->series(series).style.maskedColor, (plot::Color{1,0,0,1}));
    plot::PlotEdit edit; edit.kind = plot::PlotEditKind::Style; edit.series = {std::to_string(series)}; edit.style = doc->project->series(series).style;
    edit.style.maskedColor = {0,1,0,1}; doc->Execute(pl::editPlot(*doc->project, layer, edit));
    auto restored = pl::Project::fromJson(doc->project->toJson()); EXPECT_EQ(restored.series(series).style.maskedColor, edit.style.maskedColor);
    ASSERT_TRUE(undo->Undo()); EXPECT_EQ(doc->project->series(series).style.maskedColor, (plot::Color{1,0,0,1}));
    const auto& spec = std::get<pl::Layer>(doc->project->object(layer).data).spec;
    EXPECT_FALSE(spec.legend.outside); EXPECT_EQ(spec.legend.position, plot::LegendPosition::TopRight);
    WorkspaceTestAccess::NewBook(panel, doc->project->root());
    EXPECT_EQ(doc->project->object(session->selected).name, "Sheet1");
    EXPECT_EQ(doc->project->object(doc->project->object(session->selected).parent).name, "Book1");
    doc->New(); WorkspaceTestAccess::NewBook(panel, doc->project->root());
    const auto newSheet = session->selected; const auto cols = doc->project->children(newSheet);
    EXPECT_EQ(doc->project->object(doc->AddGraph(doc->project->root(), newSheet, cols[0], cols[1])).name, "Graph1");
}
TEST_F(WorksheetUi, CommandMenusHaveShortcutsAndExecuteTypedEditsWithUndo) {
    auto keys = CreateRef<KeymapResolver>(); panel.RegisterCommands(keys);
    EXPECT_TRUE(keys->GetConflicts().empty());
    for (const auto& [id, category, shortcut] : {std::tuple{"values","Column","Ctrl+Q"}, {"properties","Column","F4"}, {"add_columns","Column","Ctrl+D"}, {"add_columns_dialog","Column","Ctrl+Alt+D"}, {"add_rows","Worksheet",""}, {"reimport","File","Ctrl+Alt+4"}, {"rescale","Graph","Ctrl+R"}, {"details","Graph","F2"}, {"save","File","Ctrl+S"}, {"copy","Edit","Ctrl+C"}}) {
        auto meta = registry->GetMeta(CommandID{"plotlab.ui." + std::string(id)}); ASSERT_TRUE(meta);
        EXPECT_EQ(meta->category, category); EXPECT_EQ(meta->description, shortcut);
    }
    WorkspaceTestAccess::SelectCell(panel, sheet, columns[1], rows[1]);
    WorkspaceTestAccess::SelectCell(panel, sheet, columns[2], rows[3], true);
    session->selected = sheet;
    const auto depth = undo->GetUndoDepth(); ASSERT_TRUE(registry->Execute(CommandID{"plotlab.ui.clear"}));
    WorkspaceTestAccess::Process(panel);
    EXPECT_EQ(undo->GetUndoDepth(), depth + 1);
    const auto& values = std::get<std::vector<double>>(std::get<pl::Column>(doc->project->object(columns[1]).data).values());
    EXPECT_DOUBLE_EQ(values[0], 1); EXPECT_TRUE(std::isnan(values[1])); EXPECT_TRUE(std::isnan(values[3])); EXPECT_DOUBLE_EQ(values[4], 5);
    ASSERT_TRUE(undo->Undo());
    EXPECT_DOUBLE_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc->project->object(columns[1]).data).values())[1], 2);
    CommandContext typing(ContextID{"core.keybinding"}); ImGui::GetIO().WantTextInput = true;
    ASSERT_TRUE(registry->Execute(CommandID{"plotlab.ui.add_columns"}, std::move(typing))); WorkspaceTestAccess::Process(panel);
    EXPECT_EQ(doc->project->children(sheet).size(), 3u); ImGui::GetIO().WantTextInput = false;
    ImGui::NewFrame(); ASSERT_TRUE(ImGui::BeginMainMenuBar()); panel.RenderMenus(); panel.RenderMenus(true); ImGui::EndMainMenuBar(); ImGui::Render();
    EXPECT_EQ(GImGui->DebugDrawIdConflictsCount, 0);
}
TEST_F(WorksheetUi, DefaultAndResetLayoutSplitExplorerLeftAndContentInsideMainViewport) {
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    const auto frame = [&] {
        ImGui::NewFrame(); const auto* main = ImGui::GetMainViewport();
        ImGui::DockSpaceOverViewport(main->ID, main);
        const auto docks = WorkspaceTestAccess::Layout(panel);
        ImGui::SetNextWindowDockID(docks.first, ImGuiCond_Always); ImGui::Begin("Explorer dock test"); ImGui::End();
        ImGui::SetNextWindowDockID(docks.second, ImGuiCond_Always); ImGui::Begin("Content dock test"); ImGui::End();
        ImGui::Render(); return docks;
    };
    const auto docks = frame(); frame();
    auto* explorer = ImGui::DockBuilderGetNode(docks.first); auto* content = ImGui::DockBuilderGetNode(docks.second);
    ASSERT_NE(explorer, nullptr); ASSERT_NE(content, nullptr);
    EXPECT_LT(explorer->Pos.x, content->Pos.x); EXPECT_EQ(ImGui::DockNodeGetRootNode(explorer),ImGui::DockNodeGetRootNode(content));
    EXPECT_LT(explorer->Size.x, content->Size.x);
    panel.ResetLayout(); const auto reset = frame(); frame();
    EXPECT_NE(reset.first, 0u); EXPECT_NE(reset.second, 0u);
    EXPECT_EQ(ImGui::GetPlatformIO().Viewports.Size, 1);
}
TEST_F(WorksheetUi, RestoredSplitLayoutDoesNotRedockDocumentsOrReopenExplorer) {
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    ImGui::NewFrame();
    const auto root = ImGui::GetMainViewport()->ID;
    ImGui::DockSpaceOverViewport(root);
    ImGuiID left = 0, center = 0;
    ImGui::DockBuilderSplitNode(root, ImGuiDir_Left, .3f, &left, &center);
    ImGui::DockBuilderFinish(root);
    panel.SetVisible(false);
    const auto docks = WorkspaceTestAccess::Layout(panel);
    EXPECT_EQ(docks.first, left); EXPECT_EQ(docks.second, center);
    EXPECT_FALSE(WorkspaceTestAccess::LayoutRebuilt(panel));
    EXPECT_FALSE(panel.IsVisible());
    panel.ResetLayout(); WorkspaceTestAccess::Layout(panel);
    EXPECT_TRUE(WorkspaceTestAccess::LayoutRebuilt(panel)); EXPECT_TRUE(panel.IsVisible());
    WorkspaceTestAccess::Layout(panel); EXPECT_FALSE(WorkspaceTestAccess::LayoutRebuilt(panel));
    ImGui::Render();
}
TEST_F(WorksheetUi, StaleIniSplitWithoutCentralNodeRebuildsLayout) {
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    const auto root=ImGui::GetMainViewport()->ID;
    char ini[512];
    std::snprintf(ini,sizeof(ini),
        "[Docking][Data]\nDockSpace ID=0x%08X Pos=0,0 Size=1400,900 Split=X\n"
        " DockNode ID=0x00000011 Parent=0x%08X SizeRef=300,900\n"
        " DockNode ID=0x00000012 Parent=0x%08X SizeRef=1100,900\n",root,root,root);
    ImGui::LoadIniSettingsFromMemory(ini);
    auto* stale=ImGui::DockBuilderGetNode(root);
    ASSERT_NE(stale,nullptr);ASSERT_TRUE(stale->IsSplitNode());
    ASSERT_EQ(ImGui::DockBuilderGetCentralNode(root),nullptr);
    ImGui::NewFrame();
    const auto docks=WorkspaceTestAccess::Layout(panel);
    EXPECT_TRUE(WorkspaceTestAccess::LayoutRebuilt(panel));
    EXPECT_NE(docks.first,0u);EXPECT_NE(docks.second,0u);EXPECT_NE(docks.first,docks.second);
    ASSERT_NE(ImGui::DockBuilderGetCentralNode(root),nullptr);
    EXPECT_EQ(ImGui::DockBuilderGetCentralNode(root)->ID,docks.second);
    ImGui::Render();
    ImGui::NewFrame();WorkspaceTestAccess::Layout(panel);
    EXPECT_FALSE(WorkspaceTestAccess::LayoutRebuilt(panel));ImGui::Render();
}
TEST_F(WorksheetUi, PlotDialogsUseOwnerUiFontAndStayInsideMainViewport) {
    const auto graph = doc->PlotColumns(sheet, {columns[1]}, plot::SeriesKind::LineScatter);
    auto& editor = session->plotEditors[Layer(graph)];
    editor.details = true; editor.axisDialog = plot::AxisSide::Bottom;
    editor.Select(std::to_string(doc->project->children(doc->project->children(graph).front()).front()), false);
    ImGui::GetStyle().FontScaleMain = .75f; GraphFrame(graph); GraphFrame(graph);
    const auto* owner = ImGui::FindWindowByName("Graph test"); const auto* main = ImGui::GetMainViewport();
    int dialogs = 0;
    // Details has scrollable child panes; the viewport contract applies to its dialog window.
    for (const auto* window : GImGui->Windows) if (window->Active && !(window->Flags & ImGuiWindowFlags_ChildWindow) && (std::string_view(window->Name).starts_with("Plot Details###") || std::string_view(window->Name).starts_with("Axis editor###"))) {
        ++dialogs; EXPECT_NEAR(window->FontRefSize, owner->FontRefSize, 1);
        EXPECT_GE(window->Pos.x, main->WorkPos.x); EXPECT_GE(window->Pos.y, main->WorkPos.y);
        EXPECT_LE(window->Pos.x + window->Size.x, main->WorkPos.x + main->WorkSize.x);
        EXPECT_LE(window->Pos.y + window->Size.y, main->WorkPos.y + main->WorkSize.y);
        EXPECT_LE(window->ContentSize.y, window->InnerRect.GetHeight());
    }
    EXPECT_EQ(dialogs, 2);
}
TEST_F(WorksheetUi, ExplorerOpenRequestsActivationAndWorkbookShowsExistingSheet) {
    const auto graph = doc->PlotColumns(sheet, {columns[1]}, plot::SeriesKind::LineScatter);
    WorkspaceTestAccess::OpenItem(panel,graph);
    EXPECT_EQ(session->activate, graph); EXPECT_EQ(session->selected, graph); EXPECT_TRUE(session->graphs.contains(graph));
    session->sheets.clear(); const auto book = doc->project->object(sheet).parent; session->Show(book);
    EXPECT_TRUE(session->sheets.contains(sheet)); EXPECT_EQ(session->activate, book);
}
TEST_F(WorksheetUi, FolderDeleteShortcutDoesNotClearWorkbookCellsBeforeConfirmation) {
    const auto book=doc->project->object(sheet).parent;
    const auto before=std::get<pl::Column>(doc->project->object(columns[1]).data).values();
    const auto depth=undo->GetUndoDepth();
    EXPECT_EQ(WorkspaceTestAccess::FolderDelete(panel,book),book);
    EXPECT_EQ(std::get<pl::Column>(doc->project->object(columns[1]).data).values(),before);
    EXPECT_EQ(undo->GetUndoDepth(),depth);
}
TEST_F(WorksheetUi, SaveAndReopenRestoreTheTypedGraphViewport) {
    const auto graph = doc->PlotColumns(sheet, {columns[1]}, plot::SeriesKind::LineScatter);
    session->RefreshWindows(); GraphFrame(graph); GraphFrame(graph);
    session->views[Layer(graph)].viewport = plot::Bounds{1,4,1,6};
    const auto file = std::filesystem::temp_directory_path()/"plotui2-workspace-view.plotlab";
    doc->path = file; ASSERT_TRUE(session->Save()); EXPECT_FALSE(session->recentFiles.empty());
    doc->Open(file); session->RefreshWindows(); ASSERT_TRUE(session->views[Layer(graph)].viewport);
    EXPECT_EQ(*session->views[Layer(graph)].viewport, (plot::Bounds{1,4,1,6}));
    GraphFrame(graph); EXPECT_EQ(*session->views[Layer(graph)].viewport, (plot::Bounds{1,4,1,6}));
    std::filesystem::remove(file);
}

TEST_F(WorksheetUi, PhysicalPageAndFontsCalibrateTheInteractiveGraph) {
    WorkspaceTestAccess::HideOverlayStrips(panel); // OWN1210-4: open strips reserve a band beside the page; these checks calibrate the page itself.
    const auto graph = doc->PlotColumns(sheet,{columns[1]},plot::SeriesKind::LineScatter);
    auto object=doc->project->object(graph); auto& settings=std::get<pl::Graph>(object.data);
    settings.widthMm=300; settings.heightMm=20; settings.fontSizePt=72;
    doc->project->change("Export settings",{object}).apply(*doc->project);
    auto& view=session->views[Layer(graph)];
    for (float scale : {1.f,1.5f}) for (bool expanded : {false,true}) for (float width : {280.f,420.f}) {
        SCOPED_TRACE(::testing::Message()<<"scale="<<scale<<", expanded="<<expanded<<", width="<<width);
        view.curvesColumn=expanded;view.curvesWidth=width;
        ImGui::GetStyle().FontScaleMain=scale; GraphFrame(graph); GraphFrame(graph);
        auto* owner=ImGui::FindWindowByName("Graph test");
        const auto* plot=Chart(graph); ASSERT_NE(plot,nullptr);
        const ImGuiWindow* sidebar=nullptr;
        for(const auto* child:owner->DC.ChildWindows)
            if(child->Active && std::string_view(child->Name).find("##plot-sidebar")!=std::string_view::npos)sidebar=child;
        // OWN1210-46: the N sidebar is an overlay drawn over the page; the page never reflows when it opens, closes or resizes.
        if(expanded) {
            ASSERT_NE(sidebar,nullptr);
            EXPECT_GT(sidebar->Size.x,width);EXPECT_LT(sidebar->Size.x,width+ImGui::GetFontSize()*4); // the column width plus the vertical tab strip
            EXPECT_NEAR(sidebar->Pos.x+sidebar->Size.x,owner->WorkRect.Max.x,1.f);
        } else EXPECT_EQ(sidebar,nullptr);
        EXPECT_NEAR(plot->FrameRect.GetWidth(),owner->WorkRect.GetWidth(),1.f);
        EXPECT_NEAR(plot->FrameRect.Min.x,owner->WorkRect.Min.x,1.f);
        ASSERT_TRUE(session->views[Layer(graph)].legendLayout);
        EXPECT_FLOAT_EQ(view.legendLayout->fontSizePt,72);
        EXPECT_NEAR(view.renderedDpi,96.f*ImGui::GetWindowDpiScale()*ImGui::GetStyle().FontScaleMain,.01); // OWN-30: fixed pixels-per-point (page follows the window), no longer tied to the page width.
    }
    const auto& saved=std::get<pl::Graph>(doc->project->object(graph).data);
    EXPECT_DOUBLE_EQ(saved.widthMm,300); EXPECT_DOUBLE_EQ(saved.heightMm,20); EXPECT_DOUBLE_EQ(saved.fontSizePt,72);
}
TEST_F(WorksheetUi, LayerAndErrorPopupsSurviveRenderingInsetChildren) {
    const auto graph=doc->PlotColumns(sheet,{columns[1],columns[2]},plot::SeriesKind::Waterfall);
    const auto layer=doc->project->children(graph).front();doc->Execute(pl::duplicateLayer(*doc->project,layer,"Inset",{.55,.55,.4,.4}));
    for(const char* popup:{"Layers / inset","Series / errors"})for(int frame=0;frame<3;++frame){
        ImGui::NewFrame();ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize({1300,800});ImGui::Begin("Graph popup test");
        if(frame==0)ImGui::OpenPopup(popup);panel.GraphContents(graph);EXPECT_TRUE(ImGui::IsPopupOpen(popup));
        if(frame>0){const auto* visible=GImGui->OpenPopupStack.back().Window;ASSERT_NE(visible,nullptr);EXPECT_GE(visible->Size.x,500);EXPECT_LT(visible->Size.y,ImGui::GetIO().DisplaySize.y);}
        ImGui::End();ImGui::Render();EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);
    }
}
TEST_F(WorksheetUi, LayerPopupOpensFromCommandAndStaysOpen) {
    const auto graph=doc->PlotColumns(sheet,{columns[1]},plot::SeriesKind::Waterfall);const auto layer=doc->project->children(graph).front();doc->Execute(pl::duplicateLayer(*doc->project,layer,"Inset",{.55,.55,.4,.4}));
    session->selected=graph;WorkspaceTestAccess::Action(panel,"layers");
    for(int frame=0;frame<6;++frame){
        ImGui::NewFrame();ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize({1300,800});ImGui::Begin("Graph click test");
        panel.GraphContents(graph);
        EXPECT_TRUE(ImGui::IsPopupOpen("Layers / inset"));ImGui::End();ImGui::Render();EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);
    }
}

TEST_F(WorksheetUi, HeatmapInsetRoutesEditorsAndZoomToItsOwnLayer) {
    pl::Table table; table.names={"X","Y","Z"}; table.columns.resize(3);
    table.columns[0].values()=std::vector<double>{0,1,0,1};
    table.columns[1].values()=std::vector<double>{0,0,1,1};
    table.columns[2].values()=std::vector<double>{1,2,3,4};
    doc->Execute(pl::importTable(*doc->project,doc->project->root(),"Grid",table));
    auto& p=*doc->project;const auto book=p.children(p.root()).back();const auto grid=p.children(book).front();const auto cols=p.children(grid);
    pl::MapPlotRequest request;request.worksheet=grid;request.x=cols[0];request.y=cols[1];request.z=cols[2];request.gridColumns=2;
    doc->Execute(pl::createMapPlot(p,p.root(),request));
    pl::Id graph=0;for(auto key:p.children(p.root()))if(std::holds_alternative<pl::Graph>(p.object(key).data))graph=key;
    ASSERT_NE(graph,0u);const auto parent=p.children(graph).front();
    GraphFrame(graph);GraphFrame(graph);
    doc->Execute(pl::duplicateLayer(p,parent,"Inset",{.35,.48,.4,.4},&session->views));const auto inset=p.children(graph).back();
    auto parentAxes=p.object(parent),insetAxes=p.object(inset);std::get<pl::Layer>(parentAxes.data).spec.legend.visible=false;std::get<pl::Layer>(insetAxes.data).spec.legend.visible=false;
    doc->Execute(p.change("Zoom fixture without series legend",{parentAxes,insetAxes}));
    GraphFrame(graph);GraphFrame(graph);
    session->plotEditors[inset].axisDialog=plot::AxisSide::Bottom;
    GraphFrame(graph);GraphFrame(graph);
    bool visible=false;for(auto* w:GImGui->Windows)if(w->Active && std::string_view(w->Name).starts_with("Axis editor###"))visible=true;
    EXPECT_TRUE(visible);EXPECT_FALSE(session->plotEditors[Layer(graph)].axisDialog);
    session->plotEditors[inset].axisDialog.reset();GraphFrame(graph);GraphFrame(graph);
    ASSERT_GE(GImPlot->Plots.GetAliveCount(),2);
    auto* a=GImPlot->Plots.GetByIndex(GImPlot->Plots.GetAliveCount()-2);auto* b=GImPlot->Plots.GetByIndex(GImPlot->Plots.GetAliveCount()-1);
    auto* child=a->FrameRect.GetWidth()<b->FrameRect.GetWidth()?a:b;
    const auto parentRange=*session->views[Layer(graph)].viewport;const auto initial=*session->views[inset].viewport;
    auto& io=ImGui::GetIO();const auto centre=ImVec2(child->PlotRect.Min.x+child->PlotRect.GetWidth()*.1f,child->PlotRect.Max.y-child->PlotRect.GetHeight()*.1f);
    io.AddMousePosEvent(centre.x,centre.y);GraphFrame(graph);io.AddMouseWheelEvent(0,1);GraphFrame(graph);GraphFrame(graph);
    const auto zoomed=*session->views[inset].viewport;
    EXPECT_LT(zoomed.maxX-zoomed.minX,initial.maxX-initial.minX);
    EXPECT_DOUBLE_EQ(session->views[Layer(graph)].viewport->minX,parentRange.minX);EXPECT_DOUBLE_EQ(session->views[Layer(graph)].viewport->maxY,parentRange.maxY);
    const auto start=child->PlotRect.GetTL(),extent=child->PlotRect.GetSize();
    io.AddMousePosEvent(start.x+extent.x*.2f,start.y+extent.y*.2f);GraphFrame(graph);
    io.AddMouseButtonEvent(1,true);GraphFrame(graph);
    for(int i=1;i<=4;++i){io.AddMousePosEvent(start.x+extent.x*(.2f+.15f*i),start.y+extent.y*(.2f+.15f*i));GraphFrame(graph);EXPECT_TRUE(GImGui->OpenPopupStack.empty());}
    io.AddMouseButtonEvent(1,false);GraphFrame(graph);GraphFrame(graph);
    const auto boxed=*session->views[inset].viewport;
    EXPECT_LT(boxed.maxX-boxed.minX,zoomed.maxX-zoomed.minX);EXPECT_TRUE(GImGui->OpenPopupStack.empty());
    GraphFrame(graph);EXPECT_DOUBLE_EQ(session->views[inset].viewport->minX,boxed.minX);
    EXPECT_DOUBLE_EQ(session->views[Layer(graph)].viewport->minX,parentRange.minX);EXPECT_DOUBLE_EQ(session->views[Layer(graph)].viewport->maxY,parentRange.maxY);
}
TEST_F(WorksheetUi, DefaultInsetStaysInsideParentDataFrame) {
    const auto graph=doc->PlotColumns(sheet,{columns[1]},plot::SeriesKind::Line);
    auto& p=*doc->project;const auto parent=p.children(graph).front();
    auto object=p.object(parent);std::get<pl::Layer>(object.data).spec.legend.outside=true;
    p.change("Outside legend",{object}).apply(p);
    for(int frame=0;frame<3;++frame){
        ImGui::NewFrame();ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize({1300,800});ImGui::Begin("Inset create test");
        if(frame==0)ImGui::OpenPopup("Layers / inset");panel.GraphContents(graph);ImGui::End();ImGui::Render();
    }
    auto* popup=GImGui->OpenPopupStack.back().Window;ASSERT_NE(popup,nullptr);
    // The default button follows the labelled active-layer row and Add layer button.
    const auto origin=popup->WorkRect.Min;
    const ImVec2 target(origin.x+ImGui::CalcTextSize("Add layer").x+2*ImGui::GetStyle().FramePadding.x+ImGui::GetStyle().ItemSpacing.x+35,origin.y+ImGui::GetFrameHeightWithSpacing()+ImGui::GetStyle().CellPadding.y*2+ImGui::GetTextLineHeightWithSpacing()+ImGui::GetFrameHeight()*.5f);
    auto frame=[&]{ImGui::NewFrame();ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize({1300,800});ImGui::Begin("Inset create test");panel.GraphContents(graph);ImGui::End();ImGui::Render();EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);};
    auto& io=ImGui::GetIO();io.AddMousePosEvent(target.x,target.y);frame();io.AddMouseButtonEvent(0,true);frame();io.AddMouseButtonEvent(0,false);frame();
    ASSERT_EQ(p.children(graph).size(),2u);const auto f=std::get<pl::Layer>(p.object(p.children(graph).back()).data).frame;
    EXPECT_GE(f[0],.16);EXPECT_LE(f[0]+f[2],.71);EXPECT_GE(f[1],.2);EXPECT_LE(f[1]+f[3],.86);
}

TEST_F(WorksheetUi, PublicationLegendReservesTheSamePhysicalPageSpaceInPreviewAndExport) {
    WorkspaceTestAccess::HideOverlayStrips(panel); // OWN1210-4: open strips reserve a band beside the page; these checks calibrate the page itself.
    const auto graph=doc->PlotColumns(sheet,{columns[1]},plot::SeriesKind::Line);
    auto& p=*doc->project;const auto layer=p.children(graph).front();
    auto object=p.object(layer);std::get<pl::Layer>(object.data).spec.legend.outside=true;p.change("Outside legend",{object}).apply(p);
    auto curve=p.object(p.children(layer).front());curve.name="Signal";p.change("Legend label",{curve}).apply(p);
    GraphFrame(graph);GraphFrame(graph);
    const auto before=session->views[Layer(graph)].legendLayout;ASSERT_TRUE(before);// OWN-30: the preview page follows the window; the export uses that same page size (mm at the rendered dpi).
    const auto canvas=*session->plotEditors[Layer(graph)].legendCanvas;const double dpi=session->views[Layer(graph)].renderedDpi;
    const std::array<double,2> pageMm{double(canvas[2]-canvas[0])*25.4/dpi,double(canvas[3]-canvas[1])*25.4/dpi};
    EXPECT_LT(before->boxPt[0]+before->boxPt[2],pageMm[0]*72/25.4);
    const auto snapshot=pl::snapshotGraph(p,graph,session->views[Layer(graph)],pageMm);
    const auto f=*snapshot->frame;const double width=pageMm[0]*72/25.4;
    const auto& measured=*snapshot->legendLayout;
    const double font=snapshot->spec.legend.fontSizePt>0?snapshot->spec.legend.fontSizePt:snapshot->fontSizePt;
    EXPECT_DOUBLE_EQ(measured.fontSizePt,font);
    EXPECT_EQ(measured.boxPt,before->boxPt);
    EXPECT_GE(measured.boxPt[0],0);EXPECT_LE(measured.boxPt[0]+measured.boxPt[2],width-5.9);
    EXPECT_GE(measured.boxPt[1],0);EXPECT_LE(measured.boxPt[1]+measured.boxPt[3],pageMm[1]*72/25.4);
    EXPECT_THROW(pl::snapshotGraph(p,graph,session->views[Layer(graph)],std::array<double,2>{10,10}),std::invalid_argument);
    EXPECT_EQ(session->views[Layer(graph)].legendLayout,before);
    if(const auto* output=std::getenv("AXISUI1_ARTIFACT_DIR")) {
        std::ofstream out(std::filesystem::path(output)/"cpp-outside-legend.json");out<<pl::snapshotJson(*pl::snapshotGraph(p,graph,session->views[Layer(graph)],std::array<double,2>{80,60}));ASSERT_TRUE(out.good()); // fixed 80x60 mm page for the exporter contract tests
    }
    for(auto position:{plot::LegendPosition::OutsideRight,plot::LegendPosition::OutsideTop,plot::LegendPosition::OutsideBottom}) {
        auto changed=p.object(layer);std::get<pl::Layer>(changed.data).spec.legend.position=position;p.change("Legend position",{changed}).apply(p);GraphFrame(graph);GraphFrame(graph);
        const auto publication=pl::snapshotGraph(p,graph,session->views[Layer(graph)],pageMm);
        const auto& box=publication->legendLayout->boxPt;
        EXPECT_GE(box[0],0);EXPECT_LE(box[0]+box[2],width);
        EXPECT_GE(box[1],0);EXPECT_LE(box[1]+box[3],pageMm[1]*72/25.4);
    }
}

TEST_F(WorksheetUi, AxisEditorListsLayersAndKeepsIndependentLayerViewports) {
    const auto graph=doc->PlotColumns(sheet,{columns[1]},plot::SeriesKind::LineScatter);
    const auto first=doc->project->children(graph).front();
    auto second=doc->project->object(first);second.id=doc->project->reserveId();second.name="Second layer";second.order=1;
    std::get<pl::Layer>(second.data).view.viewport=plot::Bounds{10,20,30,40};
    std::get<pl::Layer>(second.data).spec.x.label="Second X";
    doc->Execute(doc->project->change("Second layer",{second}));
    auto& editor=session->plotEditors[first];editor.axisDialog=plot::AxisSide::Bottom;
    GraphFrame(graph);ASSERT_EQ(editor.axisLayers.size(),2u);EXPECT_EQ(editor.layer,first);
    editor.layer=second.id;GraphFrame(graph);EXPECT_EQ(editor.layer,second.id);
    ASSERT_TRUE(editor.axesFor);EXPECT_EQ(editor.axesFor(second.id).x.label,"Second X");
    EXPECT_NE(session->views.find(first),session->views.end());
    ASSERT_TRUE(session->views[second.id].viewport);EXPECT_NEAR(session->views[second.id].viewport->minX,10,1e-9);
}
TEST_F(WorksheetUi, InsetHandlesAndOutsideLegendCommitOneUndoPerGesture) {
    const auto graph=doc->PlotColumns(sheet,{columns[1]},plot::SeriesKind::Line);
    auto& p=*doc->project;const auto parent=Layer(graph);
    doc->Execute(pl::duplicateLayer(p,parent,"Inset",{.35,.35,.4,.4}));
    const auto inset=p.children(graph).back();plot::PlotEdit select;select.kind=plot::PlotEditKind::SelectLayer;
    pl::editPlot(p,inset,select).apply(p);GraphFrame(graph);GraphFrame(graph);
    auto& editor=session->plotEditors[inset];ASSERT_TRUE(editor.dataRect);
    auto& io=ImGui::GetIO();const auto before=std::get<pl::Layer>(p.object(inset).data).frame;
    const auto depth=undo->GetUndoDepth();const auto rect=*editor.dataRect;
    io.AddMousePosEvent(rect[2],(rect[1]+rect[3])*.5f);GraphFrame(graph);
    io.AddMouseButtonEvent(0,true);GraphFrame(graph);ASSERT_TRUE(editor.frameGesture.active);
    io.AddMousePosEvent(rect[2]+35,(rect[1]+rect[3])*.5f);GraphFrame(graph);GraphFrame(graph);
    EXPECT_EQ(undo->GetUndoDepth(),depth);io.AddMouseButtonEvent(0,false);GraphFrame(graph);GraphFrame(graph);
    EXPECT_EQ(undo->GetUndoDepth(),depth+1);EXPECT_GT(std::get<pl::Layer>(p.object(inset).data).frame[2],before[2]);
    ASSERT_TRUE(undo->Undo());GraphFrame(graph);GraphFrame(graph);EXPECT_EQ(std::get<pl::Layer>(p.object(inset).data).frame,before);
    ASSERT_TRUE(editor.legendRect);const auto legend=*editor.legendRect;
    io.AddMousePosEvent((legend[0]+legend[2])*.5f,(legend[1]+legend[3])*.5f);GraphFrame(graph);
    io.AddMouseButtonEvent(0,true);GraphFrame(graph);ASSERT_TRUE(editor.legendDragging);
    io.AddMousePosEvent(80,650);GraphFrame(graph);GraphFrame(graph);EXPECT_EQ(undo->GetUndoDepth(),depth);
    io.AddMouseButtonEvent(0,false);GraphFrame(graph);GraphFrame(graph);
    const auto& spec=std::get<pl::Layer>(p.object(inset).data).spec;
    ASSERT_TRUE(spec.legend.relativePosition);EXPECT_LT((*spec.legend.relativePosition)[0],0);
    EXPECT_EQ(undo->GetUndoDepth(),depth+1);EXPECT_EQ(std::get<pl::Layer>(p.object(inset).data).frame,before);
    ASSERT_TRUE(undo->Undo());GraphFrame(graph);EXPECT_FALSE(std::get<pl::Layer>(p.object(inset).data).spec.legend.relativePosition);
}
TEST_F(WorksheetUi, ColumnMenuBatchActionsHaveOneUndoAndKeepSelection) {
    using A=sst::ui::worksheet::ColumnAction;
    WorkspaceTestAccess::SelectColumn(panel,sheet,columns[1]);WorkspaceTestAccess::SelectColumn(panel,sheet,columns[2],true);
    const auto perform=[&](A action){WorkspaceTestAccess::ColumnAction(panel,sheet,{action});};
    for(auto action:{A::X,A::Y,A::Z,A::YError,A::XError,A::Label,A::Disregard,A::Categorical,A::Rows,A::Uniform,A::Normal,A::Alphabet,A::Hide,A::First,A::Last,A::Left,A::Right,A::Insert,A::Clear}) {
        const bool towardEnd=action==A::Last || action==A::Right;
        WorkspaceTestAccess::SelectColumn(panel,sheet,columns[towardEnd?0:1]);WorkspaceTestAccess::SelectColumn(panel,sheet,columns[towardEnd?1:2],true);
        const auto depth=undo->GetUndoDepth();perform(action);EXPECT_EQ(undo->GetUndoDepth(),depth+1)<<static_cast<int>(action);
        ASSERT_TRUE(undo->Undo());EXPECT_EQ(doc->project->children(sheet),columns);
        Frame();EXPECT_FALSE(std::get<pl::Column>(doc->project->object(columns[1]).data).hidden);
        EXPECT_EQ(WorkspaceTestAccess::View(panel,sheet).columns,(std::set<pl::Id>{columns[towardEnd?0:1],columns[towardEnd?1:2]}));
    }
    const auto depth=undo->GetUndoDepth();perform(A::Copy);EXPECT_EQ(undo->GetUndoDepth(),depth);
    perform(A::Cut);EXPECT_EQ(undo->GetUndoDepth(),depth+1);ASSERT_TRUE(undo->Undo());
    perform(A::Properties);EXPECT_EQ(WorkspaceTestAccess::MetadataColumns(panel).size(),2u);
    perform(A::Values);EXPECT_TRUE(WorkspaceTestAccess::ValuesDialog(panel));
}
TEST_F(WorksheetUi, RightHeaderClickSelectsAndOpensMenuIncludingShiftRange) {
    auto* table=Table();ASSERT_NE(table,nullptr);
    const float y=table->OuterRect.Min.y+ImGui::GetTextLineHeight()/2+3;
    const auto point=[&](int column){return ImVec2((table->Columns[column].MinX+table->Columns[column].MaxX)/2,y);};
    Click(point(2),1);EXPECT_EQ(WorkspaceTestAccess::View(panel,sheet).columns,(std::set<pl::Id>{columns[1]}));
    ASSERT_GT(GImGui->OpenPopupStack.Size,0);Click({1280,770});
    ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift,true);Frame();Click(point(3),1);
    ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift,false);Frame();
    EXPECT_EQ(WorkspaceTestAccess::View(panel,sheet).columns,(std::set<pl::Id>{columns[1],columns[2]}));
    EXPECT_GT(GImGui->OpenPopupStack.Size,0);
}
TEST_F(WorksheetUi, MultiColumnPythonFormulaPublishesOneUndoAndRejectsInvalidTargetAtomically) {
    EnsureWorksheetPython();PythonRequest request;request.action=PythonAction::Formula;request.worksheet=sheet;request.column=columns[1];request.columns={columns[1],columns[2]};request.source="A * 2";
    const auto depth=undo->GetUndoDepth();const auto result=doc->WaitPython(doc->SubmitPython(request));ASSERT_TRUE(result.ok)<<result.error;doc->project->recompute().wait();
    EXPECT_EQ(undo->GetUndoDepth(),depth+1);
    for(auto id:request.columns)EXPECT_EQ(std::get<pl::Column>(doc->project->object(id).data).values(),pl::Values(std::vector<double>{2,4,6,8,10}));
    ASSERT_TRUE(undo->Undo());doc->project->recompute().wait();
    for(auto id:request.columns)EXPECT_FALSE(std::get<pl::Column>(doc->project->object(id).data).formula);
    request.columns.push_back(doc->project->root());const auto failed=doc->WaitPython(doc->SubmitPython(request));EXPECT_FALSE(failed.ok);EXPECT_EQ(undo->GetUndoDepth(),depth);
}
TEST_F(WorksheetUi, ColumnMenuStepAndSplineProduceUndoableExportGeometry) {
    using A=sst::ui::worksheet::ColumnAction;
    WorkspaceTestAccess::SelectColumn(panel,sheet,columns[1]);WorkspaceTestAccess::SelectColumn(panel,sheet,columns[2],true);
    for(auto kind:{plot::SeriesKind::HorizontalStep,plot::SeriesKind::VerticalStep,plot::SeriesKind::Spline}) {
        const auto depth=undo->GetUndoDepth();WorkspaceTestAccess::ColumnAction(panel,sheet,{A::Plot,kind});EXPECT_EQ(undo->GetUndoDepth(),depth+1);
        const auto graph=session->selected;ASSERT_TRUE(std::holds_alternative<pl::Graph>(doc->project->object(graph).data));
        GraphFrame(graph);GraphFrame(graph);const auto snapshot=doc->SnapshotGraph(graph);ASSERT_EQ(snapshot->series.size(),2u);
        for(const auto& curve:snapshot->series){ASSERT_TRUE(curve.chart);EXPECT_FALSE(curve.chart->paths.empty());}
        const auto templateFile=std::filesystem::temp_directory_path()/"orp4-template.json";
        pl::saveGraphTemplate(pl::captureGraphTemplate(*doc->project,graph),templateFile);
        const auto restored=pl::loadGraphTemplate(templateFile);ASSERT_FALSE(restored.layers.empty());EXPECT_EQ(restored.layers.front().series.front().kind,kind);std::filesystem::remove(templateFile);
        ASSERT_TRUE(undo->Undo());EXPECT_FALSE(doc->project->objects().contains(graph));
    }
}

TEST_F(WorksheetUi, ColumnDialogActionsRenderWithoutIdConflictsAndMultiPanelIsAtomic) {
    using A=sst::ui::worksheet::ColumnAction;
    WorkspaceTestAccess::SelectColumn(panel,sheet,columns[1]);WorkspaceTestAccess::SelectColumn(panel,sheet,columns[2],true);
    for(auto action:{A::CopyTo,A::Delete,A::Values,A::Properties,A::Format,A::SortColumnAscending,A::SortColumnDescending,A::SortColumnCustom,A::SortSheetAscending,A::SortSheetDescending,A::SortSheetCustom,A::Normalize,A::Frequency,A::Statistics}) {
        WorkspaceTestAccess::ColumnAction(panel,sheet,{action});Frame(true);Frame(true);Key(ImGuiKey_Escape,false,false,true);WorkspaceTestAccess::CloseDialogs(panel);
    }
    const auto depth=undo->GetUndoDepth();WorkspaceTestAccess::ColumnAction(panel,sheet,{A::MultiPanel});EXPECT_EQ(undo->GetUndoDepth(),depth+1);
    const auto graph=session->selected;const auto layers=doc->project->children(graph);ASSERT_EQ(layers.size(),2u);
    for(auto layer:layers)EXPECT_EQ(doc->project->children(layer).size(),1u);
    GraphFrame(graph);GraphFrame(graph);ASSERT_TRUE(undo->Undo());EXPECT_FALSE(doc->project->objects().contains(graph));
}

TEST_F(WorksheetUi, PasteRespectsDisjointColumnsAndRepeatsOneClipboardColumnAtomically) {
    WorkspaceTestAccess::SelectColumn(panel,sheet,columns[0]);WorkspaceTestAccess::SelectColumn(panel,sheet,columns[2],false,true);
    const auto depth=undo->GetUndoDepth();WorkspaceTestAccess::Paste(panel,sheet,"10\t20\n30\t40");EXPECT_EQ(undo->GetUndoDepth(),depth+1);
    const auto first=[&](pl::Id id){return std::get<std::vector<double>>(std::get<pl::Column>(doc->project->object(id).data).values()).front();};
    EXPECT_DOUBLE_EQ(first(columns[0]),10);EXPECT_DOUBLE_EQ(first(columns[2]),20);EXPECT_DOUBLE_EQ(first(columns[1]),1);ASSERT_TRUE(undo->Undo());
    WorkspaceTestAccess::Paste(panel,sheet,"7\n8");EXPECT_DOUBLE_EQ(first(columns[0]),7);EXPECT_DOUBLE_EQ(first(columns[2]),7);EXPECT_DOUBLE_EQ(first(columns[1]),1);ASSERT_TRUE(undo->Undo());
    EXPECT_THROW(WorkspaceTestAccess::Paste(panel,sheet,"1\t2\t3"),std::invalid_argument);EXPECT_EQ(undo->GetUndoDepth(),depth);
}

TEST_F(WorksheetUi, CutCellRangePreservesOtherRowsAndUndoesOnce) {
    WorkspaceTestAccess::SelectCell(panel,sheet,columns[1],rows[1]);WorkspaceTestAccess::SelectCell(panel,sheet,columns[2],rows[2],true);
    const auto depth=undo->GetUndoDepth();WorkspaceTestAccess::ColumnAction(panel,sheet,{sst::ui::worksheet::ColumnAction::Cut});EXPECT_EQ(undo->GetUndoDepth(),depth+1);
    for(auto id:{columns[1],columns[2]}) {
        const auto& values=std::get<std::vector<double>>(std::get<pl::Column>(doc->project->object(id).data).values());
        EXPECT_DOUBLE_EQ(values[0],1);EXPECT_TRUE(std::isnan(values[1]));EXPECT_TRUE(std::isnan(values[2]));EXPECT_DOUBLE_EQ(values[3],4);
    }
    ASSERT_TRUE(undo->Undo());EXPECT_EQ(clipboard,"2\t2\n3\t3");
}

TEST_F(WorksheetUi, DeletingAnAsymmetricErrorColumnIncludesItsPlotAndUndoesOnce) {
    const auto graph=doc->PlotColumns(sheet,{columns[1]},plot::SeriesKind::Line);
    const auto plotId=doc->project->children(doc->project->children(graph).front()).front();
    const auto plus=doc->AddColumn(sheet);doc->Execute(doc->project->setCells(plus,0,std::vector<double>(rows.size(),.5)));
    auto object=doc->project->object(plotId);auto& curve=std::get<pl::Plot>(object.data);curve.xError=columns[2];curve.xErrorPlus=plus;
    doc->Execute(doc->project->change("Asymmetric errors",{object}));
    for(auto id:{columns[2],plus}) {const auto dependents=doc->RemovalIds(id);EXPECT_NE(std::find(dependents.begin(),dependents.end(),plotId),dependents.end());}
    const auto depth=undo->GetUndoDepth();doc->Delete(plus);EXPECT_EQ(undo->GetUndoDepth(),depth+1);EXPECT_FALSE(doc->project->objects().contains(plotId));
    ASSERT_TRUE(undo->Undo());EXPECT_TRUE(doc->project->objects().contains(plotId));EXPECT_TRUE(doc->project->objects().contains(plus));
}

TEST_F(WorksheetUi, FreshNumericColumnPlotsWithAutomaticXWithoutChangingItsDesignation) {
    const auto column=doc->AddColumn(sheet);doc->Execute(doc->project->setCells(column,0,std::vector<double>{2,4,6,8,10}));
    const auto designation=std::get<pl::Column>(doc->project->object(column).data).role;EXPECT_EQ(designation,pl::Role::Y);
    WorkspaceTestAccess::SelectColumn(panel,sheet,column);const auto depth=undo->GetUndoDepth();
    WorkspaceTestAccess::ColumnAction(panel,sheet,{sst::ui::worksheet::ColumnAction::Plot,plot::SeriesKind::Line});EXPECT_EQ(undo->GetUndoDepth(),depth+1);
    const auto graph=session->selected,curve=doc->project->children(doc->project->children(graph).front()).front();EXPECT_EQ(std::get<pl::Plot>(doc->project->object(curve).data).x,columns[0]);
    EXPECT_EQ(std::get<pl::Column>(doc->project->object(column).data).role,designation);ASSERT_TRUE(undo->Undo());EXPECT_FALSE(doc->project->objects().contains(graph));
}

TEST_F(WorksheetUi, WorksheetCtrlEnterAcceptsOriginEditor) {
    WorkspaceTestAccess::SelectColumn(panel,sheet,columns[1]);Key(ImGuiKey_Q,true,false,true);
    WorkspaceTestAccess::OriginFormula(panel,"sin(col(A))");Frame(true);Frame(true);
    Key(ImGuiKey_Enter,true,false,true);
    EXPECT_FALSE(WorkspaceTestAccess::ValuesDialog(panel) && WorkspaceTestAccess::DialogColumn(panel));
    doc->project->recompute().wait();
    const auto& c=std::get<pl::Column>(doc->project->object(columns[1]).data);
    ASSERT_TRUE(c.formula);EXPECT_NEAR(std::get<std::vector<double>>(c.values())[0],std::sin(1.0),1e-12);
}
TEST_F(WorksheetUi, WorksheetSingleClickTypingEnterTabF2AndEscape) {
    WorkspaceTestAccess::SelectCell(panel,sheet,columns[1],rows[0]);Frame();
    ImGui::SetWindowFocus("Worksheet test");
    ImGui::GetIO().AddInputCharactersUTF8("17");Frame();Frame();
    EXPECT_EQ(WorkspaceTestAccess::CellText(panel),"17")<<"active="<<GImGui->ActiveId<<" popup="<<GImGui->OpenPopupStack.Size<<" focus="<<(GImGui->NavWindow?GImGui->NavWindow->Name:"");
    Key(ImGuiKey_Enter);Frame();
    auto values=[&]()->const auto&{return std::get<std::vector<double>>(std::get<pl::Column>(doc->project->object(columns[1]).data).values());};
    EXPECT_EQ(values()[0],17);EXPECT_EQ(WorkspaceTestAccess::View(panel,sheet).row,rows[1]);
    Key(ImGuiKey_F2);ImGui::GetIO().AddInputCharactersUTF8("9");Frame();Key(ImGuiKey_Escape);Frame();EXPECT_EQ(values()[1],2);
    ImGui::GetIO().AddInputCharactersUTF8("23");Frame();Frame();Key(ImGuiKey_Tab);Frame();EXPECT_EQ(values()[1],23);EXPECT_EQ(WorkspaceTestAccess::View(panel,sheet).column,columns[2]);
}
TEST_F(WorksheetUi, WorksheetMultiColumnRoleFormatClearUndo) {
    using A=sst::ui::worksheet::ColumnAction;
    WorkspaceTestAccess::SelectColumn(panel,sheet,columns[0]);WorkspaceTestAccess::SelectColumn(panel,sheet,columns[2],true);
    ASSERT_EQ(WorkspaceTestAccess::View(panel,sheet).columns.size(),3u);
    auto depth=undo->GetUndoDepth();WorkspaceTestAccess::ColumnAction(panel,sheet,{A::Y});EXPECT_EQ(undo->GetUndoDepth(),depth+1);
    for(auto id:columns)EXPECT_EQ(std::get<pl::Column>(doc->project->object(id).data).role,pl::Role::Y);
    ASSERT_TRUE(undo->Undo());EXPECT_EQ(std::get<pl::Column>(doc->project->object(columns[0]).data).role,pl::Role::X);
    WorkspaceTestAccess::SelectColumn(panel,sheet,columns[0]);WorkspaceTestAccess::SelectColumn(panel,sheet,columns[2],false,true);
    depth=undo->GetUndoDepth();WorkspaceTestAccess::ColumnAction(panel,sheet,{A::Clear});EXPECT_EQ(undo->GetUndoDepth(),depth+1);
    EXPECT_TRUE(std::isnan(std::get<std::vector<double>>(std::get<pl::Column>(doc->project->object(columns[0]).data).values())[0]));
    EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc->project->object(columns[1]).data).values())[0],1);
    ASSERT_TRUE(undo->Undo());EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc->project->object(columns[0]).data).values())[0],1);
}
TEST_F(WorksheetUi, WorksheetFillHandleDragKeepsSelectionAndOneUndo) {
    doc->Execute(doc->project->setCells(columns[1],0,std::vector<double>{1,2,0,0,0}));
    WorkspaceTestAccess::SelectCell(panel,sheet,columns[1],rows[0]);
    WorkspaceTestAccess::SelectCell(panel,sheet,columns[1],rows[1],true);Frame();Frame();
    auto* table=Table();ASSERT_NE(table,nullptr);
    const float h=table->RowPosY2-table->RowPosY1;
    const float top=table->RowPosY1-h*static_cast<float>(rows.size()-1);
    auto& io=ImGui::GetIO();
    const auto width=table->Columns[2].WidthGiven;
    io.AddMousePosEvent(table->Columns[2].MaxX-13,top+2*h-3);Frame();
    const auto depth=undo->GetUndoDepth();io.AddMouseButtonEvent(0,true);Frame();
    io.AddMousePosEvent((table->Columns[2].MinX+table->Columns[2].MaxX)/2,top+4.5f*h);Frame();
    io.AddMouseButtonEvent(0,false);Frame();Frame();
    EXPECT_EQ(undo->GetUndoDepth(),depth+1);
    EXPECT_NEAR(table->Columns[2].WidthGiven,width,.1f);
    EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc->project->object(columns[1]).data).values()),(std::vector<double>{1,2,3,4,5}));
}

TEST_F(WorksheetUi, ApplicationToolbarExistsWithoutAnyDocuments) {
    auto empty=CreateRef<Document>(CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),bus);
    auto state=CreateRef<Session>(empty,nullptr,std::filesystem::path{});state->selected=empty->project->root();
    WorkspacePanel shell(state);
    for(int i=0;i<3;++i) {
        ImGui::NewFrame();shell.RenderToolbar();ImGui::Render();
        const auto* toolbar=ImGui::FindWindowByName("##plotlab-app-toolbar");ASSERT_NE(toolbar,nullptr);EXPECT_TRUE(toolbar->Active);
        EXPECT_GT(toolbar->Size.x,100);EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);
    }
}
TEST_F(WorksheetUi, SharedPlotToolbarFitsNarrowAndWideWindows) {
    for(float width:{180.f,1000.f})for(int frame=0;frame<3;++frame) {
        ImGui::NewFrame();ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize({width,100});ImGui::Begin("Toolbar width test");
        const auto right=ImGui::GetCursorScreenPos().x+ImGui::GetContentRegionAvail().x;
        EXPECT_TRUE(RenderPlotToolbar().empty());EXPECT_LE(ImGui::GetItemRectMax().x,right+1);
        ImGui::End();ImGui::Render();EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);
    }
}

TEST_F(WorksheetUi, RealWorkspaceLayersEqualExportOfTheSameDocumentAtZeroPixelTolerance) {
    SST::Threading::SetMainThread();ASSERT_TRUE(glfwInit());glfwDefaultWindowHints();glfwWindowHint(GLFW_VISIBLE,GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR,3);glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR,3);glfwWindowHint(GLFW_OPENGL_PROFILE,GLFW_OPENGL_CORE_PROFILE);glfwWindowHint(GLFW_SAMPLES,0);
    auto* window=glfwCreateWindow(1400,900,"Workspace pixel gate",nullptr,nullptr);ASSERT_NE(window,nullptr);pixelWindow=window;glfwMakeContextCurrent(window);
    ASSERT_TRUE(gladLoadGL(reinterpret_cast<GLADloadfunc>(glfwGetProcAddress)));
    ASSERT_TRUE(ImGui_ImplOpenGL3_Init("#version 330"));
    struct Cleanup {~Cleanup(){ImGui_ImplOpenGL3_Shutdown();}} cleanup;
    // OWN-28: the Tools / plot-type overlay strips are editor chrome drawn over the page; the page itself is compared with them hidden.
    WorkspaceTestAccess::HideOverlayStrips(panel);
    const auto graph=doc->PlotColumns(sheet,{columns[1],columns[2]},plot::SeriesKind::LineScatter);auto& p=*doc->project;
    auto page=p.object(graph);auto& settings=std::get<pl::Graph>(page.data);settings.fontFamily="Arial";settings.fontFile=(std::filesystem::path(std::getenv("WINDIR"))/"Fonts/arial.ttf").string();settings.background={1,1,1,1};
    auto first=p.object(Layer(graph));auto& left=std::get<pl::Layer>(first.data);left.frame={0,0,.5,1};left.spec.manualFrame=std::array<float,4>{.12f,.13f,.80f,.78f}; /* OWN-30: auto margins are pixel based in the preview, so the zero-tolerance export comparison pins the frame. */ left.spec.legend.columns=2;left.spec.legend.position=plot::LegendPosition::OutsideTop;
    left.spec.annotations={{.3,.8,"workspace annotation",true}};
    left.spec.legend.fontFamily="Times New Roman";left.spec.legend.bold=true;left.spec.legend.italic=true;
    left.spec.legend.textColor={.2f,.3f,.4f,1};left.spec.legend.rotationDeg=12;
    left.spec.x.gridColor={.3f,.4f,.5f,1};left.spec.x.gridStyle=plot::LineStyle::Dashed;
    auto second=first;second.id=p.reserveId();second.name="right";std::get<pl::Layer>(second.data).frame={.5,0,.5,1};
    auto original=p.object(p.children(first.id).front());auto& pointStyle=std::get<pl::Plot>(original.data).style;
    pointStyle.pointColors[0].mode=plot::PointColorMode::YMapping;pointStyle.pointColors[0].colors={{1,0,0,1},{0,0,1,1}};
    pointStyle.pointColors[1].mode=plot::PointColorMode::Increment;pointStyle.pointColors[1].colors={{0,1,0,1},{0,0,1,1}};
    auto curve=original;curve.id=p.reserveId();curve.parent=second.id;std::get<pl::Plot>(curve.data).style.color={1,0,0,1};
    doc->Execute(p.change("Pixel workspace",{page,first,second,original,curve}));
    const auto render=[&] {
        ImGui_ImplOpenGL3_NewFrame();GraphFrame(graph);glBindFramebuffer(GL_FRAMEBUFFER,0);glViewport(0,0,1400,900);glClearColor(1,1,1,1);glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());std::vector<unsigned char> pixels(1400*900*4);glReadPixels(0,0,1400,900,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
        for(int y=0;y<450;++y)for(int x=0;x<1400*4;++x)std::swap(pixels[std::size_t(y)*1400*4+x],pixels[std::size_t(899-y)*1400*4+x]);return pixels;
    };
    render();render();const auto pixels=render();const auto& a=*session->plotEditors[first.id].surface;const auto& b=*session->plotEditors[second.id].surface;
    const auto paper=*session->plotEditors[first.id].legendCanvas;const int width=int(paper[2]-paper[0]),height=int(paper[3]-paper[1]);
    // OWN-30: the page follows the window; set the export page to the shown page size (mm at the rendered dpi) so the comparison stays pixel exact.
    {auto shown=p.object(graph);auto& g=std::get<pl::Graph>(shown.data);g.widthMm=double(paper[2]-paper[0])*25.4/session->views[first.id].renderedDpi;g.heightMm=double(paper[3]-paper[1])*25.4/session->views[first.id].renderedDpi;p.change("Shown page size",{shown}).apply(p);}
    const auto snapshot=doc->SnapshotGraph(graph);plot::ExportOptions options;options.dpi=session->views[first.id].renderedDpi;options.asShown=true;
    const auto expected=PlotRaster::RenderOnUiThread(*snapshot,options);ASSERT_EQ(expected.width,width);ASSERT_EQ(expected.height,height);
    std::size_t mismatches=0;for(int y=0;y<height;++y)for(int x=0;x<width;++x)for(int c=0;c<4;++c)
        mismatches+=pixels[(std::size_t(int(a.frameMin.y)+y)*1400+int(a.frameMin.x)+x)*4+c]!=expected.rgba[(std::size_t(y)*width+x)*4+c];
    if(mismatches) {int x0=1<<30,y0=1<<30,x1=-1,y1=-1;
        for(int y=0;y<height;++y)for(int x=0;x<width;++x)for(int c=0;c<4;++c)
            if(pixels[(std::size_t(int(a.frameMin.y)+y)*1400+int(a.frameMin.x)+x)*4+c]!=expected.rgba[(std::size_t(y)*width+x)*4+c]){x0=std::min(x0,x);x1=std::max(x1,x);y0=std::min(y0,y);y1=std::max(y1,y);}
        ADD_FAILURE()<<"mismatch bbox x["<<x0<<","<<x1<<"] y["<<y0<<","<<y1<<"] page "<<width<<"x"<<height<<" frameMin "<<a.frameMin.x<<","<<a.frameMin.y<<" expected "<<expected.width<<"x"<<expected.height;}
    if(const auto* directory=std::getenv("SST_REAL_DOCUMENT_EVIDENCE_ROOT")) {
        const auto root=std::filesystem::path(directory);std::filesystem::create_directories(root);
        std::ofstream actual(root/"workspace-screen.ppm",std::ios::binary),reference(root/"workspace-export.ppm",std::ios::binary);
        actual<<"P6\n"<<width<<" "<<height<<"\n255\n";reference<<"P6\n"<<width<<" "<<height<<"\n255\n";
        for(int y=0;y<height;++y)for(int x=0;x<width;++x) {
            actual.write(reinterpret_cast<const char*>(pixels.data()+(std::size_t(int(a.frameMin.y)+y)*1400+int(a.frameMin.x)+x)*4),3);
            reference.write(reinterpret_cast<const char*>(expected.rgba.data()+(std::size_t(y)*width+x)*4),3);
        }
        std::ofstream(root/"workspace-snapshot.json")<<pl::snapshotJson(*snapshot);
    }
    EXPECT_EQ(mismatches,0u);EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);
}

TEST_F(WorksheetUi, PL40FilledCurveKeepsPointPickMappedToOriginalPlot) {
    doc->SetValues(columns[2],std::vector<double>{10,20,30,40,50});
    const auto graph=doc->PlotColumns(sheet,{columns[1],columns[2]},plot::SeriesKind::LineScatter);
    const auto layer=Layer(graph);const auto plots=doc->project->children(layer);ASSERT_EQ(plots.size(),2u);
    plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Style;edit.series={std::to_string(plots[0])};
    edit.style=doc->project->series(plots[0]).style;edit.style.fillUnderCurve=true;
    doc->Execute(pl::editPlot(*doc->project,layer,edit));
    GraphFrame(graph);GraphFrame(graph);
    const auto* chart=Chart(graph);ASSERT_NE(chart,nullptr);
    const ImVec2 point{chart->Axes[ImAxis_X1].PlotToPixels(3),chart->Axes[ImAxis_Y1].PlotToPixels(30)};
    auto& io=ImGui::GetIO();io.AddMousePosEvent(point.x,point.y);GraphFrame(graph);
    io.AddKeyEvent(ImGuiMod_Ctrl,true);GraphFrame(graph);
    io.AddMouseButtonEvent(0,true);GraphFrame(graph);
    EXPECT_EQ(doc->project->selection().plot,plots[1]);
    ASSERT_EQ(doc->project->selection().rows.size(),1u);EXPECT_EQ(doc->project->selection().rows.front(),rows[2]);
    io.AddMouseButtonEvent(0,false);io.AddKeyEvent(ImGuiMod_Ctrl,false);GraphFrame(graph);
}


TEST_F(WorksheetUi, GSFIX1SeparateKeystrokesAndEscapeCloseCellPopup) {
    WorkspaceTestAccess::SelectCell(panel,sheet,columns[1],rows[0]);Frame();ImGui::SetWindowFocus("Worksheet test");
    auto& io=ImGui::GetIO();io.AddInputCharactersUTF8("4");Frame();Frame();
    io.AddInputCharactersUTF8("2");Frame();Frame();EXPECT_EQ(WorkspaceTestAccess::CellText(panel),"42");
    Key(ImGuiKey_Enter);Frame();
    EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc->project->object(columns[1]).data).values())[0],42);
    Key(ImGuiKey_F2);io.AddInputCharactersUTF8("88");Frame();Key(ImGuiKey_Escape);Frame();
    EXPECT_TRUE(GImGui->OpenPopupStack.empty());
    EXPECT_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc->project->object(columns[1]).data).values())[1],2);
}
TEST_F(WorksheetUi, OWNFIX1TypingIntoFormulaColumnEditsCellAndDetachesInOneUndo) {
    pl::Formula formula;formula.expression="i";
    doc->Execute(doc->project->worksheetEdit(pl::SetColumnValues{columns[1],formula}));doc->project->recompute().wait();
    WorkspaceTestAccess::SelectCell(panel,sheet,columns[1],rows[0]);Frame();ImGui::SetWindowFocus("Worksheet test");
    ImGui::GetIO().AddInputCharactersUTF8("42");Frame();Frame();
    EXPECT_EQ(ImGui::FindWindowByName("Set Values"),nullptr);
    Key(ImGuiKey_Enter);Frame();
    const auto& edited=std::get<pl::Column>(doc->project->object(columns[1]).data);
    EXPECT_FALSE(edited.formula.has_value());
    EXPECT_EQ(std::get<std::vector<double>>(edited.values())[0],42);
    ASSERT_TRUE(undo->Undo());
    EXPECT_TRUE(std::get<pl::Column>(doc->project->object(columns[1]).data).formula.has_value());
}
TEST_F(WorksheetUi, OWNFIX1OpeningProjectSavedWithAutoRecalculationOffTurnsItOn) {
    const auto file=std::filesystem::temp_directory_path()/("ownfix1-auto-"+std::to_string(doc->project->id())+".plotlab");
    doc->project->setAutoRecompute(false);doc->Save(file);
    doc->Open(file);
    EXPECT_TRUE(doc->project->autoRecompute());
    std::filesystem::remove(file);
}
TEST_F(WorksheetUi, GSFIX1PythonSetValuesGrowthUndoBeforeAndAfterSave) {
    EnsureWorksheetPython();
    PythonRequest request;request.action=PythonAction::Formula;request.column=columns[1];request.worksheet=sheet;request.source="[1, 2, 3]";
    auto run=[&]{const auto result=doc->WaitPython(doc->SubmitPython(request));ASSERT_TRUE(result.ok)<<result.error;doc->project->recompute().wait();};
    run();
    const auto file=std::filesystem::temp_directory_path()/("gsfix1-python-"+std::to_string(doc->project->id())+".plotlab");
    for(bool save:{false,true}) {
        SCOPED_TRACE(save);request.source="list(range(8))";run();
        if(save)doc->Save(file);
        const auto result=undo->Undo();ASSERT_TRUE(result)<<result.Error().technicalDetails;doc->project->recompute().wait();
        EXPECT_EQ(std::get<pl::Worksheet>(doc->project->object(sheet).data).rows.size(),5u);
        const auto& column=std::get<pl::Column>(doc->project->object(columns[1]).data);ASSERT_TRUE(column.formula);
        EXPECT_EQ(column.formula->expression,"[1, 2, 3]");EXPECT_EQ(std::get<std::vector<double>>(column.values())[0],1);
        ASSERT_TRUE(undo->Redo());doc->project->recompute().wait();
        EXPECT_EQ(std::get<pl::Worksheet>(doc->project->object(sheet).data).rows.size(),8u);
        ASSERT_TRUE(undo->Undo());doc->project->recompute().wait();
    }
    std::filesystem::remove(file);
}

TEST_F(WorksheetUi, SharedImportWizardPreviewLeavesProjectAndIdsUnchanged) {
    ImGui::GetIO().DisplaySize=ImVec2(1366,768);
    auto& ui=doc->importUi;ui.recipe=pl::hzbImportRecipe();
    const auto root=std::filesystem::path(std::getenv("SST_JFM_GUI_HZB")?std::getenv("SST_JFM_GUI_HZB"):"D:/SJCM/01_SemiconductorStudio/tools/ui-test/testdata/jfm/HZB");
    session->importPanel=CreateRef<ImportPanel>(*session);session->importPanel->Open({root});
    const auto count=doc->project->objects().size(),depth=undo->GetUndoDepth();
    for(int i=0;i<30;++i){ImGui::NewFrame();session->importPanel->Render();ImGui::Render();EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);}
    auto result=doc->WaitImport();ASSERT_TRUE(result);ASSERT_EQ(result->items.size(),16u);
    for(int i=0;i<3;++i){ImGui::NewFrame();session->importPanel->Render();ImGui::Render();EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);}
    const auto* window=ImGui::FindWindowByName("Import Measurements");ASSERT_NE(window,nullptr);
    const auto* viewport=ImGui::GetMainViewport();
    EXPECT_GE(window->Pos.x,viewport->WorkPos.x);EXPECT_GE(window->Pos.y,viewport->WorkPos.y);
    EXPECT_LE(window->Pos.x+window->Size.x,viewport->WorkPos.x+viewport->WorkSize.x);EXPECT_LE(window->Pos.y+window->Size.y,viewport->WorkPos.y+viewport->WorkSize.y);
    EXPECT_EQ(doc->project->objects().size(),count);EXPECT_EQ(undo->GetUndoDepth(),depth);
}

TEST_F(WorksheetUi, SharedImportPreviewRescalesWhenImmutableTableChanges) {
    const auto source=std::filesystem::temp_directory_path()/("plimp1-preview-"+std::to_string(doc->project->id())+".dat");
    doc->importUi.recipe=pl::hzbImportRecipe();doc->importUi.recipe.variables.clear();
    doc->importUi.focused=15;
    session->importPanel=CreateRef<ImportPanel>(*session);
    const auto objects=doc->project->objects().size(),depth=undo->GetUndoDepth();
    auto preview=[&]{session->importPanel->Open({source});for(int i=0;i<30;++i){ImGui::NewFrame();session->importPanel->Render();ImGui::Render();}doc->WaitImport();for(int i=0;i<3;++i){ImGui::NewFrame();session->importPanel->Render();ImGui::Render();}};
    {std::ofstream out(source);out<<"0\t1\t2\n1\t2\t3\n";}preview();
    const auto& before=WorkspaceTestAccess::ImportView(*session->importPanel);ASSERT_TRUE(before.viewport);EXPECT_LT(before.viewport->maxX,10);
    ASSERT_EQ(before.chartSources.size(),2u);EXPECT_TRUE(std::all_of(before.chartSources.begin(),before.chartSources.end(),[](const auto& entry){return entry.style.color[3]>=0;}));
    {std::ofstream out(source);out<<"1000\t1\t2\n2000\t2\t3\n";}preview();
    const auto& after=WorkspaceTestAccess::ImportView(*session->importPanel);ASSERT_TRUE(after.viewport);EXPECT_GE(after.viewport->maxX,2000);
    EXPECT_EQ(doc->project->objects().size(),objects);EXPECT_EQ(undo->GetUndoDepth(),depth);EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);
    std::filesystem::remove(source);
}
#include "Core/ScientificRuntime/Python/PythonSource.hpp"
#include <gtest/gtest.h>
TEST(PythonSource, QuotesControlBytesAndPreservesUnicodeForReplay) {
    EXPECT_EQ(SST::PythonSource::String(std::string("a\0b\n\r\t",6)),"'a\\x00b\\x0a\\x0d\\x09'");
    EXPECT_EQ(SST::PythonSource::String("owner's\\data"),"'owner\\'s\\\\data'");
    EXPECT_EQ(SST::PythonSource::String("\xc5\xbc"),"'\xc5\xbc'");
    EXPECT_EQ(SST::PythonSource::Literal(nlohmann::json{{"flag",true},{"missing",nullptr}}),"{'flag': True, 'missing': None}");
}

TEST_F(WorksheetUi, SharedColumnSelectionRoleMenuToolbarAndNativePython) {
    auto& p=*doc->project;const auto book=doc->Create(p.root(),1,"Other book"),second=doc->Create(book,2,"Other sheet");
    doc->GrowRows(second,5);const auto other=doc->AddColumn(second);
    WorkspaceTestAccess::SelectColumn(panel,sheet,columns[1]);WorkspaceTestAccess::SelectColumn(panel,second,other,false,true);
    ASSERT_EQ(p.selectedColumns(),(std::vector<pl::Id>{columns[1],other}));
    session->selected=sheet;auto depth=undo->GetUndoDepth();WorkspaceTestAccess::Action(panel,"set_z");
    EXPECT_EQ(undo->GetUndoDepth(),depth+1);for(auto id:p.selectedColumns())EXPECT_EQ(std::get<pl::Column>(p.object(id).data).role,pl::Role::Z);
    ASSERT_TRUE(undo->Undo());WorkspaceTestAccess::ColumnAction(panel,sheet,{sst::ui::worksheet::ColumnAction::X});
    EXPECT_EQ(undo->GetUndoDepth(),depth+1);ASSERT_TRUE(undo->Undo());ASSERT_TRUE(undo->Redo());
    EnsureWorksheetPython();
    auto result=doc->WaitPython(doc->SubmitPython(PythonRequest{.source="assert len(project.selected_columns) == 2\nproject.set_as('Label')",.worksheet=sheet}));
    ASSERT_TRUE(result.ok)<<result.error;
    for(auto id:p.selectedColumns())EXPECT_EQ(std::get<pl::Column>(p.object(id).data).role,pl::Role::Label);
}

TEST_F(WorksheetUi, PasteSpecialBeforeFormulaBindingsSurviveEditorApply) {
    EnsureWorksheetPython();auto& p=*doc->project;
    pl::Formula source;source.expression="scale*i";source.beforeScript="scale = mean(col("+std::to_string(columns[0]) + "))";
    doc->WorksheetCommand(pl::SetColumnValues{columns[1],source});p.recompute().wait();
    const auto target=doc->Create(p.object(sheet).parent,2,"Paste target");doc->GrowRows(target,5);
    const auto x=doc->AddColumn(target),y=doc->AddColumn(target);doc->SetValues(x,std::vector<double>(5,10));
    pl::ColumnPasteFields fields{true,false,false,false,false,false,false};
    doc->WorksheetCommand(pl::PasteSpecial{p.copyColumns({columns[1]}),{y},fields});p.recompute().wait();
    const auto first=[&]{return std::get<std::vector<double>>(std::get<pl::Column>(p.object(y).data).values()).front();};EXPECT_EQ(first(),10);
    source.expression="scale*i+1";doc->WorksheetCommand(pl::SetColumnValues{y,source});p.recompute().wait();EXPECT_EQ(first(),11);
    const auto& formula=*std::get<pl::Column>(p.object(y).data).formula;
    EXPECT_EQ(formula.scriptInputs,(std::vector<pl::Id>{x}));EXPECT_EQ(formula.scriptBindings.at(columns[0]),x);
    ASSERT_TRUE(undo->Undo());p.recompute().wait();EXPECT_EQ(first(),10);
    source.beforeScript.clear();source.expression="i";doc->WorksheetCommand(pl::SetColumnValues{y,source});p.recompute().wait();EXPECT_EQ(first(),1);
    EXPECT_TRUE(std::get<pl::Column>(p.object(y).data).formula->scriptBindings.empty());
}
