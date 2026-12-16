#include "Core/Testing/GuiTestHarness.hpp"
#include "Core/Testing/GuiTestFileDialogs.hpp"
#include "Core/Platform/ProcessRunner.hpp"
#include "Core/Diagnostics/LocalDiagnostics.hpp"
#include "Core/Diagnostics/ActionTrace.hpp"
#include <filesystem>
#include "Core/App/Application.hpp"
#include "Core/Presentation/EditorLayer.hpp"
#include "PlotLabWorkspace.hpp"
#include "PlotWorkflow.hpp"
#include "PlotWorkflowPanel.hpp"
#include <sst/plotlab/GraphSnapshot.hpp>
#include <sst/plotlab/AnalysisPublication.hpp>
#include <sst/ui/Theme/ScientificPlotPreset.hpp>
#include <sst/ui/Plot/SceneGeometry.hpp>
#include <limits>
#include <span>
#include <implot.h>
#include <implot_internal.h>
#include <imgui_te_engine.h>
#include <imgui_te_context.h>
#include <imgui_capture_tool.h>
#include "Core/IO/ProjectRecovery.hpp"
#include "Core/ScientificRuntime/Python/PythonInterpreter.hpp"
#include "Core/ScientificRuntime/Python/PythonBridgeBuildConfig.hpp"
#include "Core/Presentation/Panels/WindowWorkspace.hpp"
#include "Core/Commands/CommandRegistry.hpp"
#include "Core/Input/KeymapResolver.hpp"
#include <sst/plotlab/host/PlotEditing.hpp>
#include <sst/plotlab/GraphTemplates.hpp>
#include <sst/plotlab/PlotEditing.hpp>
#include <stdexcept>
#include <fstream>
#include <cmath>
#include <thread>
#include <atomic>
#include "Vendor/ImGuiNotify/win32Example/fonts/IconsFontAwesome6.h"

namespace SST { void SetupApplication(Application&); }
namespace SST::Prototypes::PlotLab {
struct BatchPanelTestAccess {
    static const auto& Plan(const PlotWorkflowPanel& panel){return panel.plan;}
    static std::size_t Cached(const PlotWorkflowPanel& panel){return panel.batchThumbnails.size();}
    static std::size_t LastCached(const PlotWorkflowPanel& panel){return panel.batchThumbnails.empty()?0:panel.batchThumbnails.rbegin()->first;}
    static std::size_t Selected(const PlotWorkflowPanel& panel){return panel.batchSelected.size();}
};
struct WorkspaceTestAccess {
    static void AddRange(WorkspacePanel& panel,pl::Id layer,bool fit=true) {panel.AddRange(layer,fit);}
    static void AddGadget(WorkspacePanel& panel,pl::Id layer) {panel.AddGadget(layer);}
    static void FitColumns(WorkspacePanel& panel,pl::Id sheet,std::vector<pl::Id> columns) {panel.FitColumnWidths(sheet,std::move(columns));}
    static Ref<Session> State(WorkspacePanel& panel) { return panel.state; }
    static void Select(WorkspacePanel& panel,pl::Id sheet,pl::Id column) { panel.SelectColumn(sheet,column,false,false); }
    static ImGuiID Dock(WorkspacePanel& panel) {return panel.contentDock;}
    static void PreserveLayout(WorkspacePanel& panel) {panel.layoutReady=false;panel.resetLayoutRequested=false;}
    static pl::Id Metadata(WorkspacePanel& panel) {return panel.metadata;}
    static int FormulaMode(const WorkspacePanel& panel) {return panel.formulaMode;}
    static void CellSelect(WorkspacePanel& panel,pl::Id sheet,pl::Id column,pl::Id row,bool extend=false) {panel.SelectCell(sheet,column,row,extend);}
    static bool Filling(WorkspacePanel& panel) {return panel.fillDragging;}
    static auto Effects(WorkspacePanel& panel) {
        return std::tuple{panel.IsVisible(),panel.metadata,panel.rename,panel.remove,panel.operationsSheet,
            panel.targetGraph,panel.sheetChoice,panel.exportGraph,panel.valuesDialog,panel.helpDialog,
            panel.consoleWindow,panel.scriptWindow,panel.historyWindow,panel.layerPopupGraph,panel.errorPopupGraph};
    }
    static void Variables(WorkspacePanel& panel) {if(!panel.variablesPanel)panel.variablesPanel=CreateRef<VariablesPanel>(*panel.state->document);panel.variablesPanel->Open();}
    static void Tags(WorkspacePanel& panel,pl::Id id) {if(!panel.tagPanel)panel.tagPanel=CreateRef<TagPanel>(*panel.state->document);panel.tagPanel->Open(id);}
    static void Browse(WorkspacePanel& panel,pl::Id folder,pl::Id view=0) {panel.contentsFolder=folder;panel.contentsView=view;panel.contentsSelection.clear();}
    static const auto& ContentsSelection(const WorkspacePanel& panel) {return panel.contentsSelection;}
    static const auto& WindowClipboard(const WorkspacePanel& panel) {return panel.windowClipboard;}
    static const std::string& RenameText(const WorkspacePanel& panel) {return panel.name;}
    static void Script(WorkspacePanel& panel,const std::string& source) {panel.OpenScript(0,source);}
    static const std::string& PythonOutput(const WorkspacePanel& panel) {return panel.pythonOutput;}
    static const auto& ContentsRows(const WorkspacePanel& panel) {return panel.contentsRows;}
    static void Columns(WorkspacePanel& panel,pl::Id sheet,const std::vector<pl::Id>& columns) {panel.sheetViews[sheet].columns={columns.begin(),columns.end()};panel.state->document->project->selectColumns(columns);}
    static void PasteSpecial(WorkspacePanel& panel){panel.BeginPasteSpecial();}
    static void Run(WorkspacePanel& panel,const char* action){panel.RunAction(action);}
    static const auto& View(WorkspacePanel& panel,pl::Id sheet){return panel.sheetViews[sheet];}
    static void Copy(WorkspacePanel& panel,pl::Id sheet){panel.CopySelection(sheet);}
    static std::uint64_t ImportGeneration(const ImportPanel& panel){return panel.generation;}
    static bool ImportStale(const ImportPanel& panel){return panel.stale;}
    static int ImportTab(const ImportPanel& panel){return panel.tab;}
    static int ImportErrors(const ImportPanel& panel,int tab){return panel.errors[tab];}
    static const ImportResult* ImportShown(const ImportPanel& panel){return panel.lastPreview.get();}
    static const auto& PasteError(const WorkspacePanel& panel){return panel.pasteError;}
    static const auto& PasteRequest(const WorkspacePanel& panel){return panel.columnPaste;}
    static void ClearDialogs(WorkspacePanel& panel) {
        panel.pendingColumnPlot.reset();panel.pasteSpecialOpen=false;panel.columnPaste={};
        panel.tagPanel.reset();panel.variablesPanel.reset();
        panel.metadata=panel.remove=panel.copySource=panel.operationsSheet=0;
        panel.valuesDialog=false;panel.insertSheet=0;
        panel.rename=panel.exportGraph=panel.targetGraph=panel.sheetChoice=panel.layerPopupGraph=panel.errorPopupGraph=0;
        panel.helpDialog=panel.consoleWindow=panel.historyWindow=panel.scriptWindow=false;
    }
};
}
using namespace SST;
using namespace SST::Prototypes::PlotLab;
namespace {
ImGuiWindow* UiWindow(const char* prefix) {
    for(auto* window:GImGui->Windows)
        if(window->Active && (!(window->Flags&ImGuiWindowFlags_ChildWindow) || window->DockNode) && std::string_view(window->Name).find(prefix)!=std::string_view::npos)return window;
    return nullptr;
}
void FormulaText(ImGuiTestContext* ctx,const char* text) {
    auto* window=UiWindow("Set Values");IM_CHECK(window!=nullptr);
    const auto input=ImHashStr("##code",0,ImHashStr("Column formula",0,window->ID));
    // Shared CodeEditor is a child window without items: the hovered id stays 0, so skip TE hovered-id check.
    ctx->ItemClick(input,0,ImGuiTestOpFlags_NoCheckHoveredId);ctx->KeyCharsReplace(text);
}
struct Fixture {
    Ref<WorkspacePanel> panel;
    Ref<Session> session;
    pl::Id sheet=0, graph=0;
    std::vector<pl::Id> columns;
    void Reset(bool sample) {
        auto& doc=*session->document;
        WorkspaceTestAccess::ClearDialogs(*panel);
        session->pending=FileAction::None; session->plotEditors.clear();
        session->importPanel.reset();session->workflowPanel.reset();
        GuiTests::SetFileDialogAnswers({});
        doc.New();session->RefreshWindows();session->selected=doc.project->root();
        panel->ResetLayout();
        if(sample) {
            pl::Table table;table.names={"X","Y"};table.columns.resize(2);
            table.columns[0].role=pl::Role::X;table.columns[0].values()=std::vector<double>{1,2,3,4};
            table.columns[1].role=pl::Role::Y;table.columns[1].values()=std::vector<double>{2,4,6,8};
            doc.Execute(pl::importTable(*doc.project,doc.project->root(),"QA sample",table));
            const auto book=doc.project->children(doc.project->root()).front();
            sheet=doc.project->children(book).front();columns=doc.project->children(sheet);
            graph=doc.AddGraph(doc.project->root(),sheet,columns[0],columns[1]);
            session->selected=sheet;session->RefreshWindows();
            WorkspaceTestAccess::Select(*panel,sheet,columns[1]);
        }
        doc.undo->MarkClean();
    }
};
ImGuiID Item(ImGuiTestContext* ctx,const char* label) {
    std::vector<ImGuiID> windows;
    if(!GImGui->OpenPopupStack.empty() && GImGui->OpenPopupStack.back().Window)windows.push_back(GImGui->OpenPopupStack.back().Window->ID);
    if(ctx->RefWindowID)windows.push_back(ctx->RefWindowID);
    for(auto* window:GImGui->Windows)if(window->Active && std::find(windows.begin(),windows.end(),window->ID)==windows.end())windows.push_back(window->ID);
    for(auto id:windows) {
        ImGuiTestItemList items;ctx->GatherItems(&items,id);
        for(const auto& item:items)if(std::string_view(item.DebugLabel)==label || (item.ParentID && item.ID==ImHashStr(label,0,item.ParentID)))return item.ID;
    }
    return 0;
}
void Choose(ImGuiTestContext* ctx,ImGuiTestRef combo,const char* choice) {
    ctx->ItemClick(combo);ctx->Yield();const auto item=Item(ctx,choice);IM_CHECK_NE(item,0u);ctx->ItemClick(item);
}
std::string UiText(ImGuiTestContext* ctx) {
    std::string text;ImGuiID begin=0,end=0;
    GuiTests::RunOnMainThread(ctx,[&] {
        ImGuiContextHook hook{};hook.Type=ImGuiContextHookType_NewFramePost;
        hook.Callback=[](ImGuiContext*,ImGuiContextHook*){ImGui::LogToBuffer(0);};
        begin=ImGui::AddContextHook(GImGui,&hook);
        hook.Type=ImGuiContextHookType_EndFramePre;hook.UserData=&text;
        hook.Callback=[](ImGuiContext* g,ImGuiContextHook* h){*static_cast<std::string*>(h->UserData)=g->LogBuffer.c_str();ImGui::LogFinish();};
        end=ImGui::AddContextHook(GImGui,&hook);
    });ctx->Yield(2);
    GuiTests::RunOnMainThread(ctx,[&]{ImGui::RemoveContextHook(GImGui,begin);ImGui::RemoveContextHook(GImGui,end);});
    return text;
}
void CheckAnalysisWindow(ImGuiTestContext* ctx,const char* title,std::initializer_list<const char*> controls) {
    const auto* window=UiWindow(title);IM_CHECK(window!=nullptr);
    IM_CHECK_EQ(window->Flags&ImGuiWindowFlags_NoBackground,0);
    auto background=ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);background.w=1;
    const auto color=ImGui::ColorConvertFloat4ToU32(background);
    IM_CHECK(std::any_of(window->DrawList->VtxBuffer.begin(),window->DrawList->VtxBuffer.end(),[&](const auto& v){return v.col==color;}));
    IM_CHECK_LE(window->Size.x,ImGui::GetIO().DisplaySize.x);
    ImGuiTestItemList items;ctx->GatherItems(&items,window->ID);
    float left=0;
    for(const auto* label:controls) {
        const ImGuiTestItemInfo* info=nullptr;
        for(const auto& item:items)if(std::string_view(item.DebugLabel)==label || (item.ParentID && item.ID==ImHashStr(label,0,item.ParentID))){info=&item;break;}
        IM_CHECK(info!=nullptr);IM_CHECK(info->Window!=nullptr);
        IM_CHECK_LT(std::abs(info->RectFull.Max.x-info->Window->WorkRect.Max.x),12.f);
        if(left)IM_CHECK_LT(std::abs(info->RectFull.Min.x-left),1.f);
        left=info->RectFull.Min.x;
    }
    ctx->MouseMoveToPos({window->Pos.x+window->Size.x*.5f,window->Pos.y+6});ctx->Yield(2);
}

ImGuiTable* WorksheetTable() {
    for(int i=0;i<GImGui->Tables.GetMapSize();++i) {
        auto* table=GImGui->Tables.TryGetMapData(i);
        if(table && table->ColumnsCount>=3 && table->LastFrameActive>=GImGui->FrameCount-2 && table->OuterWindow && std::string_view(table->OuterWindow->Name).find("Workbook:")!=std::string_view::npos)return table;
    }
    return nullptr;
}
ImVec2 Cell(ImGuiTable& table,int column,int row) {
    const float h=table.RowPosY2-table.RowPosY1;
    return {(table.Columns[column+1].MinX+table.Columns[column+1].MaxX)*.5f,table.RowPosY1-h*(3-row)+h*.5f};
}
const std::vector<double>& Values(Fixture& f,int column=1) {
    return std::get<std::vector<double>>(std::get<pl::Column>(f.session->document->project->object(f.columns[column]).data).values());
}

void FocusSheet(ImGuiTestContext* ctx,Fixture& f) {
    auto* window=UiWindow("Workbook:");if(!window)throw std::runtime_error("Missing workbook window");
    ctx->WindowFocus(window->ID);ctx->Yield(2);WorkspaceTestAccess::Select(*f.panel,f.sheet,f.columns[1]);
}
void FocusGraph(ImGuiTestContext* ctx,Fixture& f) {
    const auto key="###Graph: "+std::to_string(f.session->document->project->id())+":"+std::to_string(f.graph);
    ImGuiWindow* window=nullptr;for(auto* candidate:GImGui->Windows)if(candidate->Active && std::string_view(candidate->Name).ends_with(key))window=candidate;
    if(!window)throw std::runtime_error("Missing graph window");
    ctx->WindowFocus(window->ID);ctx->Yield(2);
    const bool locked=Application::Get().GetEditorLayer().GetWindows()->IsLocked();
    if(!window->DockNode && !locked){ctx->WindowMove(window->ID,{340,60});ctx->WindowResize(window->ID,{1000,680});ctx->Yield(3);}
    f.session->selected=f.graph;
}

void DockDocuments(ImGuiTestContext* ctx,Fixture& f) {
    const auto dock=WorkspaceTestAccess::Dock(*f.panel);IM_CHECK_NE(dock,0u);
    for(auto* window:GImGui->Windows)if(window->Active && (!(window->Flags&ImGuiWindowFlags_ChildWindow) || window->DockNode) && (std::string_view(window->Name).find("Workbook:")!=std::string_view::npos || std::string_view(window->Name).find("Graph:")!=std::string_view::npos))ImGui::DockBuilderDockWindow(window->Name,dock);
    ImGui::DockBuilderFinish(ImGui::GetMainViewport()->ID);ctx->Yield(6);
}

auto Effects(Fixture& f) {
    const auto& doc=*f.session->document;
    std::vector<std::tuple<pl::Id,bool,bool,std::optional<plot::AxisSide>>> editors;
    for(const auto& [id,editor]:f.session->plotEditors)editors.emplace_back(id,editor.details,editor.legendDialog,editor.axisDialog);
    std::vector<std::string> windows;
    for(const auto* window:GImGui->Windows)
        if(window->Active && !(window->Flags&(ImGuiWindowFlags_ChildWindow|ImGuiWindowFlags_ChildMenu)) && std::string_view(window->Name)!="##MainMenuBar")windows.emplace_back(window->Name);
    return std::tuple{doc.project.get(),doc.project->revision(),doc.project->objects().size(),doc.undo->GetUndoDepth(),
        doc.undo->GetRedoDepth(),f.session->selected,f.session->sheets,f.session->graphs,f.session->status,
        f.session->importPanel.get(),f.session->workflowPanel.get(),WorkspaceTestAccess::Effects(*f.panel),editors,windows,
        plot::GetFormatClipboard(),std::string(ImGui::GetClipboardText()),GuiTests::FileDialogRequests()};
}

void ObjectCapture(ImGuiTestContext* ctx,const char* name) {
    ctx->Sleep(.1f);ctx->Yield(3);ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,name,IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
}
ImVec2 ReaderPixel(Fixture& f,pl::Id layer,double x,double y) {
    const auto& surface=f.session->plotEditors.at(layer).surface;
    if(!surface)throw std::runtime_error("Missing reader plot surface");
    const auto* chart=GImPlot->Plots.GetByKey(surface->inputId);
    if(!chart)throw std::runtime_error("Missing reader input plot");
    return {chart->Axes[ImAxis_X1].PlotToPixels(x),chart->Axes[ImAxis_Y1].PlotToPixels(y)};
}
void ReaderClick(ImGuiTestContext* ctx,Fixture& f,pl::Id layer,double x,double y,bool control=false) {
    ctx->MouseMoveToPos(ReaderPixel(f,layer,x,y));ctx->Yield(2);
    if(control)ctx->KeyDown(ImGuiMod_Ctrl);
    ctx->MouseClick();if(control)ctx->KeyUp(ImGuiMod_Ctrl);ctx->Yield(4);
}
bool ReaderLine(Fixture& f,pl::Id layer,double x,ImU32 color) {
    const auto pixel=ReaderPixel(f,layer,x,2);const auto& r=*f.session->plotEditors.at(layer).dataRect;
    for(const auto* window:GImGui->Windows)if(window->Active)for(const auto& vertex:window->DrawList->VtxBuffer)
        if(vertex.col==color && std::abs(vertex.pos.x-pixel.x)<2 && vertex.pos.y>=r[1] && vertex.pos.y<=r[3])return true;
    return false;
}
void ReaderCapture(ImGuiTestContext* ctx,Fixture& f,pl::Id first,pl::Id second,const char* name) {
    ImGuiCaptureImageBuf captured;ctx->Yield(3);ctx->CaptureReset();ctx->CaptureArgs->InOutputImageBuf=&captured;
    ImStrncpy(ctx->CaptureArgs->InOutputFile,name,IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));
    const bool ok=ctx->CaptureScreenshot();ctx->CaptureArgs->InOutputImageBuf=nullptr;IM_CHECK(ok);
    IM_CHECK(captured.SaveFile(name));
    const auto background=[&](pl::Id layer) {
        const auto& r=*f.session->plotEditors.at(layer).dataRect;
        const int x=int(r[0]+(r[2]-r[0])*.85f),y=int(r[1]+(r[3]-r[1])*.77f);
        return captured.Data[y*captured.Width+x];
    };
    const auto a=background(first),b=background(second);
    for(int channel=0;channel<3;++channel)IM_CHECK_LE(std::abs(int((a>>(channel*8))&255)-int((b>>(channel*8))&255)),2);
}
// lapfix1 (owner's 12-15 laptop test): one graph, Layer1 with two curves (Y and C636), Layer2 = Right-Y overlay with linked X holding an
// exp() curve (C637). Layer2 is active, as after Graph > New Layer (Axes).
struct TwoLayers {pl::Id first=0,second=0,expCurve=0;};
TwoLayers OwnerTwoLayers(ImGuiTestContext* ctx,Fixture& f) {
    auto& doc=*f.session->document;auto& p=*doc.project;TwoLayers t;t.first=pl::activeLayer(p,f.graph);
    const auto column=[&](std::vector<double> values) {
        doc.WorksheetCommand(pl::WorksheetInsert{f.sheet,1,false,p.children(f.sheet).back()});
        const auto id=p.children(f.sheet).back();doc.SetValues(id,std::move(values));return id;
    };
    const auto c636=column({1,3,2,5});doc.AddSeries(f.graph,f.sheet,f.columns[0],c636);
    const auto c637=column({std::exp(1.),std::exp(2.),std::exp(3.),std::exp(4.)});
    t.second=doc.AddLayer(f.graph,"Layer2");t.expCurve=doc.AddSeries(f.graph,f.sheet,f.columns[0],c637);
    FocusGraph(ctx,f);ctx->Yield(8);return t;
}
void ActivateLayer(ImGuiTestContext* ctx,Fixture& f,pl::Id layer) {
    auto& doc=*f.session->document;auto& p=*doc.project;auto l=std::get<pl::Layer>(p.object(layer).data);l.active=true;
    doc.Execute(pl::editLayer(p,layer,std::move(l)));ctx->Yield(3);
}
// Mouse press, move in steps, release: one drag gesture as the owner makes it.
void Drag(ImGuiTestContext* ctx,ImVec2 from,ImVec2 to,ImGuiMouseButton button=0) {
    ctx->MouseMoveToPos(from);ctx->Yield(2);ctx->MouseDown(button);
    ctx->MouseMoveToPos({(from.x+to.x)*.5f,(from.y+to.y)*.5f});ctx->Yield(2);ctx->MouseMoveToPos(to);ctx->Yield(2);ctx->MouseUp(button);ctx->Yield(4);
}
// The n-th item with this debug label in a window (tree lists repeat "Right" once per layer).
ImGuiID NthItem(ImGuiTestContext* ctx,const char* window,const char* label,int n) {
    auto* host=UiWindow(window);if(!host)return 0;
    ImGuiTestItemList items;ctx->GatherItems(&items,host->ID,-1);int seen=0;
    for(const auto& item:items)if(std::string_view(item.DebugLabel)==label && seen++==n)return item.ID;
    return 0;
}
ImGuiID ObjectItem(pl::Id layer,pl::Id curve,const char* label,const char* group=nullptr) {
    auto* window=UiWindow("Object Manager");if(!window)return 0;
    auto key=ImHashStr("##object-tree",0,window->ID);key=ImHashStr("##graph-node",0,key);
    if(!layer && !curve && std::string_view(label)=="##graph-node")return key;
    if(layer){key=ImHashStr(std::to_string(layer).c_str(),0,key);key=ImHashStr("##layer-node",0,key);}
    if(!curve && std::string_view(label)=="##layer-node")return key;
    if(group){key=ImHashStr(group,0,key);key=ImHashStr("##group",0,key);if(std::string_view(label)=="##group")return key;}
    if(curve)key=ImHashStr(std::to_string(curve).c_str(),0,key);
    return ImHashStr(label,0,key);
}
// OWN-28: the Tools / plot-type palettes are child strips of the graph (or worksheet) window, found by their child name.
ImGuiWindow* OverlayWindow(const char* name) {
    for(auto* window:GImGui->Windows)
        if(window->Active && (window->Flags&ImGuiWindowFlags_ChildWindow) && std::string_view(window->Name).find(name)!=std::string_view::npos)return window;
    return nullptr;
}
// The plot-type strip owned by the window of the given graph (every open graph and worksheet has its own strip).
ImGuiID PlotTypeItemOfGraph(const std::string& graphName,const char* action) {
    for(auto* window:GImGui->Windows)
        if(window->Active && (window->Flags&ImGuiWindowFlags_ChildWindow) && std::string_view(window->Name).find("##plot-types-overlay")!=std::string_view::npos
            && window->RootWindow && std::string_view(window->RootWindow->Name).find("Graph: "+graphName)!=std::string_view::npos)return ImHashStr("##plot-type",0,ImHashStr(action,0,window->ID));
    return 0;
}
ImGuiID PlotTypeItem(const char* action) {
    auto* window=OverlayWindow("##plot-types-overlay");return window?ImHashStr("##plot-type",0,ImHashStr(action,0,window->ID)):0;
}
void Register(ImGuiTestEngine* engine,Application& app) {
    GuiTests::RegisterAppearanceTest(engine, app, "PlotLab");
    auto f=std::make_shared<Fixture>();
    for(const auto& item:app.GetEditorLayer().PanelsForTesting())
        if(auto panel=std::dynamic_pointer_cast<WorkspacePanel>(item.panel)) f->panel=panel;
    if(!f->panel) throw std::runtime_error("Normal PlotLab setup did not register WorkspacePanel");
    f->session=WorkspaceTestAccess::State(*f->panel);
    auto* startup=IM_REGISTER_TEST(engine,"PlotLab","PL_01_GSFIX1_StartupPythonCapability");
    startup->TestFunc=[f,&app](ImGuiTestContext* ctx) {
        ctx->Yield(2);
        const bool ready=app.GetCapabilityService().IsAvailable(PythonBridgeCapabilityId);
        IM_CHECK(app.GetCapabilityService().IsLocked());
        IM_CHECK_EQ(ready,PythonInterpreter::IsRuntimeInitialized());
        IM_CHECK_EQ(f->session->status.find("Python is unavailable")==std::string::npos,ready);
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"GSFIX1-startup-after.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
    };
    auto add=[&](const char* name,bool sample,ImFuncPtr(ImGuiTestTestFunc) body) {
        auto* test=IM_REGISTER_TEST(engine,"PlotLab",name);
        test->TestFunc=[f,sample,body,name](ImGuiTestContext* ctx) {
            try { f->Reset(sample);ctx->Yield(6);if(sample){FocusSheet(ctx,*f);ctx->Yield(2);}body(ctx);if((std::string_view(name).size()==5 || std::string_view(name).starts_with("IMP-")) && !ctx->IsError()){ctx->Yield(2);ctx->CaptureReset();ImFormatString(ctx->CaptureArgs->InOutputFile,IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile),"%s.png",name);IM_CHECK(ctx->CaptureScreenshot());} }
            catch(const std::exception& e) {ctx->LogError("Unhandled test/app exception: %s",e.what());IM_CHECK(false);}
            catch(...) {ctx->LogError("Unhandled nonstandard test/app exception");IM_CHECK(false);}
        };
        test->TeardownFunc=[f](ImGuiTestContext* ctx) {
            WorkspaceTestAccess::ClearDialogs(*f->panel);
            ctx->PopupCloseAll();ctx->Yield(2);
        };
    };


    add("DEP-01_ChainCycle",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;
        pl::AnalysisRecipe recipe;recipe.worksheet=f->sheet;recipe.xColumn=f->columns[0];recipe.yColumn=f->columns[1];recipe.settings.operation=pl::ScientificOperation::Differentiate;
        const auto output=doc.Derive(recipe);auto node=std::get<pl::Column>(p.object(output).data).producer;
        auto second=node->recipe;second.id.clear();second.worksheet=p.object(output).parent;second.yColumn=output;second.settings.operation=pl::ScientificOperation::Integrate;
        for(auto out:node->outputs)if(out.channel==pl::DerivedChannel::X)second.xColumn=out.column;
        const auto integral=doc.Derive(second);bool rejected=false;try{pl::Formula formula;formula.expression="Dependent";formula.bindings={{"Dependent",integral}};doc.Execute(p.setFormula(f->columns[0],formula));}catch(const std::exception&){rejected=true;}IM_CHECK(rejected);
        doc.Workflow().panel.OpenLinked(integral);ctx->Yield(5);ctx->SetRef("Scientific analysis");
        IM_CHECK(UiText(ctx).find("Numeric results destination")==std::string::npos);
        ObjectCapture(ctx,"DEP-01-dark.png");const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);ObjectCapture(ctx,"DEP-01-light.png");ImGui::GetStyle()=style;IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("DEP-02_EditStaleRecalculateUndo",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;
        pl::AnalysisRecipe recipe;recipe.worksheet=f->sheet;recipe.xColumn=f->columns[0];recipe.yColumn=f->columns[1];recipe.settings.operation=pl::ScientificOperation::Differentiate;
        const auto output=doc.Derive(recipe);doc.Workflow().panel.OpenLinked(output);doc.SetValues(f->columns[1],std::vector<double>{3,6,9,12});IM_CHECK(p.recomputeInfo(output).stale);
        ctx->Yield(5);ctx->SetRef("Scientific analysis");ObjectCapture(ctx,"DEP-02-stale-dark.png");const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);ObjectCapture(ctx,"DEP-02-stale-light.png");ImGui::GetStyle()=style;
        const auto depth=doc.undo->GetUndoDepth();ctx->ItemClick(Item(ctx,"Recalculate"));
        for(int n=0;n<200 && p.recomputeInfo(output).stale;++n)ctx->Yield();
        IM_CHECK(!p.recomputeInfo(output).stale);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        IM_CHECK(std::abs(std::get<std::vector<double>>(std::get<pl::Column>(p.object(output).data).values())[1]-3.)<1e-10);
        ObjectCapture(ctx,"DEP-02-clean.png");IM_CHECK(doc.undo->Undo());IM_CHECK(p.recomputeInfo(output).stale);IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("FIT-01_StaleBadgeRecalculateFitUpdatesOutputsInPlace",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;
        pl::AnalysisRecipe recipe;recipe.id="fit-gui";recipe.name="Linear fit";recipe.worksheet=f->sheet;recipe.xColumn=f->columns[0];recipe.yColumn=f->columns[1];recipe.settings.operation=pl::ScientificOperation::LinearFit;
        auto source=pl::captureAnalysisSource(p,recipe);
        auto result=std::make_shared<const pl::ScientificResult>(pl::analyze(source.View(),recipe.settings));IM_CHECK(result->ok());
        pl::AnalysisBatchResult item{recipe.id,recipe.id,result};
        auto publication=pl::publishAnalysis(p,std::span(&item,1),std::span(&recipe,1));doc.Execute(std::move(publication.operation));
        pl::Id report=0;for(auto id:publication.worksheets)if(p.object(id).name=="Fit report")report=id;IM_CHECK(report!=0);
        // A re-import flags the report through the same field; the badge and button read it.
        auto marked=p.object(report);std::get<pl::Worksheet>(marked.data).analysisOutdated=true;doc.Execute(p.change("Mark fit outdated",{std::move(marked)}));
        f->session->selected=report;f->session->activate=report;f->session->RefreshWindows();ctx->Yield(3);
        WorkspaceTestAccess::Select(*f->panel,report,p.children(report).front());ctx->Yield(5);
        ObjectCapture(ctx,"FIT-01-stale.png");
        const auto depth=doc.undo->GetUndoDepth();ctx->ItemClick(Item(ctx,"Recalculate fit"));
        for(int n=0;n<200 && std::get<pl::Worksheet>(p.object(report).data).analysisOutdated;++n)ctx->Yield();
        IM_CHECK(!std::get<pl::Worksheet>(p.object(report).data).analysisOutdated);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        const auto valueOf=[&](const char* name){for(auto id:p.children(report))if(p.object(id).name==name)return std::get<std::vector<double>>(std::get<pl::Column>(p.object(id).data).values()).front();return std::numeric_limits<double>::quiet_NaN();};
        IM_CHECK(std::abs(valueOf("slope")-result->parameters[1])<1e-9);IM_CHECK(std::abs(valueOf("intercept")-result->parameters[0])<1e-9);
        ObjectCapture(ctx,"FIT-01-clean.png");IM_CHECK(doc.undo->Undo());IM_CHECK(std::get<pl::Worksheet>(p.object(report).data).analysisOutdated);IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("TPL-01_SaveTemplateThenApplyFromImportWindow",false,[f](ImGuiTestContext* ctx) {
        // plreimp4: chain Y=2+3X -> Z=2Y -> linear fit on Z, saved through File menu; applied from the Import window
        // to a file without Y (blocked, listed) and to Y=20+30X (new book, intercept 40, slope 60), one undo step.
        auto& doc=*f->session->document;auto& p=*doc.project;
        const auto write=[](const char* name,const std::string& text){const auto path=std::filesystem::absolute(name);std::ofstream out(path,std::ios::binary);out<<text;return path;};
        const auto linear=[](int a,int b){std::string text="X,Y\n[V],[A]\n";for(int x=0;x<4;++x)text+=std::to_string(x)+","+std::to_string(a+b*x)+"\n";return text;};
        const auto source=write("tpl01-source.csv",linear(2,3)),missing=write("tpl01-missing.csv","X,W\n[V],[A]\n0,1\n1,2\n2,3\n3,4\n"),good=write("tpl01-good.csv",linear(20,30));
        const auto file=std::filesystem::absolute("tpl01.plotanalysis");std::error_code ignored;std::filesystem::remove(file,ignored);
        pl::ImportRecipe recipe;recipe.mapping={{"X","X","V",pl::Role::X},{"Y","Y","A",pl::Role::Y}};doc.importUi.recipe=recipe;
        ImportRequest request;request.paths={source};request.recipe=recipe;request.validate=true;doc.ImportCommand(request);doc.CommitImport(doc.WaitImport());
        const auto sheet=doc.WaitImport()->items[0].worksheet;IM_CHECK(sheet!=0);if(!sheet)return;
        pl::Id x=0,y=0;for(auto id:p.children(sheet)){if(p.object(id).name=="X")x=id;if(p.object(id).name=="Y")y=id;}
        const auto z=p.reserveId();{pl::Column c;c.role=pl::Role::Y;c.values()=std::vector<double>(4,0.0);doc.Execute(p.change("Add column",{pl::Object{z,sheet,"Z",0,std::move(c),p.children(sheet).size()}}));}
        {pl::Formula twice;twice.expression="Y*2";twice.bindings={{"Y",y}};doc.Execute(p.setFormula(z,twice));}
        p.recompute().wait();
        pl::AnalysisRecipe fit;fit.id="tpl01-fit";fit.name="tpl01-fit";fit.worksheet=sheet;fit.xColumn=x;fit.yColumn=z;fit.settings.operation=pl::ScientificOperation::LinearFit;
        {auto captured=pl::captureAnalysisSource(p,fit);auto result=std::make_shared<const pl::ScientificResult>(pl::analyze(captured.View(),fit.settings));IM_CHECK(result->ok());
         pl::AnalysisBatchResult item{fit.id,fit.id,result};doc.Execute(pl::publishAnalysis(p,std::span(&item,1),std::span(&fit,1)).operation);}
        // The menu item runs this action on the current sheet; the fit publication focused its own book, so select the imported sheet here.
        GuiTests::SetFileDialogAnswers({Path(file)});f->session->selected=sheet;
        try{WorkspaceTestAccess::Run(*f->panel,"save_analysis_template");}catch(const std::exception& e){ctx->LogError("save_analysis_template: %s",e.what());}
        ctx->Yield(3);
        IM_CHECK(std::filesystem::is_regular_file(file));if(!std::filesystem::is_regular_file(file))return;
        const auto saved=pl::loadAnalysisTemplateFile(file);IM_CHECK_EQ(saved.formulas.size(),1u);IM_CHECK_EQ(saved.fits.size(),1u);

        f->session->importPanel=CreateRef<ImportPanel>(*f->session);f->session->importPanel->Open({missing,good});ctx->Yield(30);doc.WaitImport();ctx->Yield(3);
        const auto depth=doc.undo->GetUndoDepth();const auto books=p.children(p.root()).size();
        GuiTests::SetFileDialogAnswers({Path(file)});ctx->ItemClick(Item(ctx,"Apply analysis template..."));
        auto& jobs=doc.Workflow().templateJobs;for(int n=0;n<2000 && jobs.Status().stage==SnapshotStage::Running;++n)ctx->Yield();
        const auto& status=jobs.Status();IM_CHECK_EQ(static_cast<int>(status.stage),static_cast<int>(SnapshotStage::Published));IM_CHECK_EQ(status.files.size(),2u);if(status.files.size()!=2)return;
        IM_CHECK(status.files[0].status==pl::ReplayStatus::Blocked);IM_CHECK(!status.files[0].message.empty());
        IM_CHECK(status.files[1].status==pl::ReplayStatus::Done);IM_CHECK_EQ(status.files[1].reports.size(),1u);
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);IM_CHECK_GT(p.children(p.root()).size(),books);IM_CHECK(p.object(status.files[1].workbook).parent==p.root()); // new book (+ the fit plot graph)
        const auto report=status.files[1].reports.front();
        const auto valueOf=[&](const char* name){for(auto id:p.children(report))if(p.object(id).name==name)return std::get<std::vector<double>>(std::get<pl::Column>(p.object(id).data).values()).front();return std::numeric_limits<double>::quiet_NaN();};
        IM_CHECK(std::abs(valueOf("intercept")-40)<1e-9);IM_CHECK(std::abs(valueOf("slope")-60)<1e-9);
        ctx->Yield(5);ObjectCapture(ctx,"TPL-01-import-window.png");
        IM_CHECK(doc.undo->Undo());IM_CHECK_EQ(p.children(p.root()).size(),books);IM_CHECK(!p.objects().contains(report));
        for(const auto& path:{source,missing,good,file})std::filesystem::remove(path,ignored);
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("DEP-03_SaveMoveReopenDelete",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;
        pl::AnalysisRecipe recipe;recipe.worksheet=f->sheet;recipe.xColumn=f->columns[0];recipe.yColumn=f->columns[1];recipe.settings.operation=pl::ScientificOperation::Mean3;
        const auto output=doc.Derive(recipe),folder=doc.Create(p.root(),0,"Derived sources");doc.MoveObjects({p.object(f->sheet).parent},folder);doc.Rename(f->columns[1],"Signal");
        const auto file=GuiTests::EvidenceDirectory()/"derived-linked.plotlab";doc.Save(file);doc.Open(file);IM_CHECK(doc.project->objects().contains(output));
        doc.Workflow().panel.OpenLinked(output);ctx->Yield(5);ctx->SetRef("Scientific analysis");ObjectCapture(ctx,"DEP-03-dark.png");const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);ObjectCapture(ctx,"DEP-03-light.png");ImGui::GetStyle()=style;
        doc.Delete(f->columns[1]);IM_CHECK(!doc.project->objects().contains(output));IM_CHECK(doc.undo->Undo());IM_CHECK(doc.project->objects().contains(output));IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("PST-01_FieldMaskComments",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;
        pl::ColumnSettings settings;settings.column=f->columns[1];settings.comments="Calibration checked at 300 K";settings.units="A";settings.longName="Photocurrent";
        doc.WorksheetCommand(settings);doc.WorksheetCommand(pl::HeaderVisibility{f->sheet,"Comments",false});
        WorkspaceTestAccess::Copy(*f->panel,f->sheet);const auto target=doc.AddColumn(f->sheet);doc.SetValues(target,std::vector<double>{10,20,30,40});
        WorkspaceTestAccess::Select(*f->panel,f->sheet,target);ctx->Yield(3);
        ctx->MenuClick("//##MainMenuBar/Column/Paste Special...");ctx->Yield(3);
        IM_CHECK(!WorkspaceTestAccess::PasteRequest(*f->panel).fields.values);
        for(const char* label:{"Formula","Units","Long Name","Set As","Display format"})ctx->ItemClick(Item(ctx,label));ctx->Yield(3);
        IM_CHECK(WorkspaceTestAccess::PasteError(*f->panel).empty());
        ObjectCapture(ctx,"PST-01-dark.png");const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);ObjectCapture(ctx,"PST-01-light.png");ImGui::GetStyle()=style;
        const auto depth=doc.undo->GetUndoDepth();ctx->ItemClick(Item(ctx,"Apply"));ctx->Yield(3);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        const auto& column=std::get<pl::Column>(p.object(target).data);IM_CHECK_EQ(column.comments,*settings.comments);IM_CHECK(column.units.empty());IM_CHECK(column.longName.empty());
        IM_CHECK_EQ(std::get<std::vector<double>>(column.values())[0],10);
        IM_CHECK(std::get<pl::Worksheet>(p.object(f->sheet).data).hiddenHeaders==std::vector<std::string>{"Comments"});IM_CHECK(doc.undo->Undo());
        IM_CHECK(std::get<pl::Column>(p.object(target).data).comments.empty());IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("PST-02_RebindCycleMissing",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;pl::Formula formula;formula.expression="col(A)*2";
        doc.WorksheetCommand(pl::SetColumnValues{f->columns[1],formula});p.recompute().wait();WorkspaceTestAccess::Copy(*f->panel,f->sheet);
        const auto sheet=doc.Create(p.object(f->sheet).parent,2,"Counterpart sheet");doc.GrowRows(sheet,4);const auto x=doc.AddColumn(sheet),y=doc.AddColumn(sheet);
        doc.SetValues(x,std::vector<double>{10,20,30,40});doc.SetValues(y,std::vector<double>{1,1,1,1});doc.Rename(x,"Local X");
        f->session->Show(sheet);ctx->Yield(4);WorkspaceTestAccess::Select(*f->panel,sheet,y);WorkspaceTestAccess::PasteSpecial(*f->panel);ctx->Yield(3);
        IM_CHECK(WorkspaceTestAccess::PasteError(*f->panel).empty());IM_CHECK(UiText(ctx).find("Local X")!=std::string::npos);
        ObjectCapture(ctx,"PST-02-rebind-dark.png");const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);ObjectCapture(ctx,"PST-02-rebind-light.png");ImGui::GetStyle()=style;
        ctx->ItemClick(Item(ctx,"Apply"));ctx->Yield(3);p.recompute().wait();IM_CHECK_EQ(std::get<pl::Column>(p.object(y).data).formula->bindings.at("col(A)"),x);
        IM_CHECK(doc.undo->Undo());ctx->Yield(2);WorkspaceTestAccess::Select(*f->panel,sheet,x);WorkspaceTestAccess::PasteSpecial(*f->panel);ctx->Yield(3);
        const auto depth=doc.undo->GetUndoDepth(),revision=p.revision();IM_CHECK(WorkspaceTestAccess::PasteError(*f->panel).find("cycle")!=std::string::npos);
        ObjectCapture(ctx,"PST-02-cycle.png");ctx->ItemClick(Item(ctx,"Keep source links"));ctx->Yield(3);IM_CHECK(WorkspaceTestAccess::PasteError(*f->panel).empty());
        ctx->ItemClick(Item(ctx,"Apply"));ctx->Yield(3);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);IM_CHECK_GT(p.revision(),revision);
        IM_CHECK_EQ(std::get<pl::Column>(p.object(x).data).formula->bindings.at("col(A)"),f->columns[0]);IM_CHECK(doc.undo->Undo());
        const auto last=doc.AddColumn(f->sheet);doc.SetValues(last,std::vector<double>{1,2,3,4});formula.expression="col(C)";
        doc.WorksheetCommand(pl::SetColumnValues{f->columns[1],formula});p.recompute().wait();WorkspaceTestAccess::Columns(*f->panel,f->sheet,{f->columns[1]});WorkspaceTestAccess::Copy(*f->panel,f->sheet);
        WorkspaceTestAccess::Columns(*f->panel,sheet,{y});WorkspaceTestAccess::PasteSpecial(*f->panel);ctx->Yield(3);IM_CHECK(WorkspaceTestAccess::PasteError(*f->panel).find("Missing counterpart")!=std::string::npos);
        ObjectCapture(ctx,"PST-02-missing.png");ctx->ItemClick(Item(ctx,"Cancel"));ctx->Yield(2);IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("PST-03_OneToManyUndoReopen",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;pl::ColumnSettings settings;settings.column=f->columns[1];settings.comments="One command, two targets";settings.longName="Repeated signal";doc.WorksheetCommand(settings);
        WorkspaceTestAccess::Copy(*f->panel,f->sheet);const auto a=doc.AddColumn(f->sheet),b=doc.AddColumn(f->sheet);
        WorkspaceTestAccess::Columns(*f->panel,f->sheet,{b,a});WorkspaceTestAccess::PasteSpecial(*f->panel);ctx->Yield(3);
        IM_CHECK(WorkspaceTestAccess::PasteError(*f->panel).empty());ObjectCapture(ctx,"PST-03-dark.png");const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);ObjectCapture(ctx,"PST-03-light.png");ImGui::GetStyle()=style;
        const auto depth=doc.undo->GetUndoDepth();ctx->ItemClick(Item(ctx,"Apply"));ctx->Yield(3);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        for(auto id:{a,b})IM_CHECK_EQ(std::get<pl::Column>(p.object(id).data).comments,*settings.comments);
        IM_CHECK(doc.undo->Undo());for(auto id:{a,b})IM_CHECK(std::get<pl::Column>(p.object(id).data).comments.empty());IM_CHECK(doc.undo->Redo());
        const auto path=GuiTests::EvidenceDirectory()/"paste-special.plotlab";doc.Save(path);doc.Open(path);f->session->RefreshWindows();ctx->Yield(4);
        for(auto id:{a,b})IM_CHECK_EQ(std::get<pl::Column>(doc.project->object(id).data).comments,*settings.comments);
        FocusSheet(ctx,*f);ObjectCapture(ctx,"PST-03-reopen.png");IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("WIN-01_TileVerticalOwnerState",false,[f](ImGuiTestContext* ctx) {
        const auto fixture=std::filesystem::path(__FILE__).parent_path()/"fixtures/window-owner";
        f->session->document->Open(fixture/"project.plotlab");
        f->session->RefreshWindows();ctx->Yield(6);
        WorkspaceTestAccess::PreserveLayout(*f->panel);
        GuiTests::RunOnMainThread(ctx,[&]{ImGui::LoadIniSettingsFromDisk((fixture/"layout.ini").string().c_str());});
        ctx->Yield(8);
        auto* explorer=UiWindow("Project Explorer");IM_CHECK(explorer!=nullptr);
        const auto dock=explorer->DockId;
        ctx->MenuClick("//##MainMenuBar/Window/Tile vertically");ctx->Yield(6);
        IM_CHECK_EQ(explorer->DockId,dock);
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
        ObjectCapture(ctx,"WIN-01-tile-vertical-dark.png");
        const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);
        ObjectCapture(ctx,"WIN-01-tile-vertical-light.png");ImGui::GetStyle()=style;
    });

    add("SEL-01_TwoBooksThreeSheets",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;
        const auto book=p.object(f->sheet).parent,otherBook=doc.Create(p.root(),1,"Second book");
        const auto second=doc.Create(book,2,"Second sheet"),third=doc.Create(otherBook,2,"Third sheet");
        doc.GrowRows(second,4);doc.GrowRows(third,4);const auto a=doc.AddColumn(second),b=doc.AddColumn(third);
        p.selectColumns({b,f->columns[1],a,b});f->session->Show(f->sheet);ctx->Yield(5);
        IM_CHECK(p.selectedColumns()==std::vector<pl::Id>({f->columns[1],a,b}));
        IM_CHECK(UiText(ctx).find("3 columns / 3 sheets")!=std::string::npos);
        const auto before=doc.undo->GetUndoDepth();ctx->MenuClick("//##MainMenuBar/Column/Set As.../Z");ctx->Yield(3);
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),before+1);for(auto id:p.selectedColumns())IM_CHECK_EQ(std::get<pl::Column>(p.object(id).data).role,pl::Role::Z);
        ObjectCapture(ctx,"SEL-01-dark.png");const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);ObjectCapture(ctx,"SEL-01-light.png");ImGui::GetStyle()=style;
        const auto focus=f->session->selected;ctx->ItemClick(Item(ctx,"Clear selection"));ctx->Yield(3);IM_CHECK(p.selectedColumns().empty());
        IM_CHECK_EQ(f->session->selected,focus);ctx->ItemClick(Item(ctx,"Add sheet columns"));ctx->Yield(3);IM_CHECK(!p.selectedColumns().empty());
        std::set<pl::Id> parents;for(auto id:p.selectedColumns())parents.insert(p.object(id).parent);IM_CHECK_EQ(parents.size(),1u);
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("SEL-02_RenameReorderDelete",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto extra=doc.AddColumn(f->sheet);
        p.selectColumns({extra,f->columns[0]});doc.Rename(extra,"Selected stable ID");
        pl::ColumnBatch move;move.worksheet=f->sheet;move.columns={extra};move.action=pl::ColumnBatchAction::First;doc.WorksheetCommand(move);ctx->Yield(3);
        IM_CHECK(p.selectedColumns()==std::vector<pl::Id>({extra,f->columns[0]}));
        ObjectCapture(ctx,"SEL-02-dark.png");const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);ObjectCapture(ctx,"SEL-02-light.png");ImGui::GetStyle()=style;
        doc.Delete(extra);ctx->Yield(3);IM_CHECK(p.selectedColumns()==std::vector<pl::Id>({f->columns[0]}));
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK(p.selectedColumns()==std::vector<pl::Id>({f->columns[0]}));
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("SEL-03_RolesAtomicUndo",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;p.selectColumns(f->columns);ctx->Yield(3);
        const auto before=doc.undo->GetUndoDepth(),revision=p.revision();bool rejected=false;
        try{doc.WorksheetCommand(pl::SetColumnRoles{{f->columns[0],0},pl::Role::Z});}catch(const std::exception&){rejected=true;}
        IM_CHECK(rejected);IM_CHECK_EQ(doc.undo->GetUndoDepth(),before);IM_CHECK_EQ(p.revision(),revision);
        const auto* data=std::get<std::vector<double>>(std::get<pl::Column>(p.object(f->columns[0]).data).values()).data();
        Choose(ctx,Item(ctx,"##selection-role"),"Label");ctx->Yield(3);
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),before+1);for(auto id:f->columns)IM_CHECK_EQ(std::get<pl::Column>(p.object(id).data).role,pl::Role::Label);
        IM_CHECK(std::get<std::vector<double>>(std::get<pl::Column>(p.object(f->columns[0]).data).values()).data()==data);
        IM_CHECK(doc.undo->Undo());ctx->Yield(2);IM_CHECK_EQ(std::get<pl::Column>(p.object(f->columns[0]).data).role,pl::Role::X);
        IM_CHECK(doc.undo->Redo());ctx->Yield(3);
        ObjectCapture(ctx,"SEL-03-dark.png");const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);ObjectCapture(ctx,"SEL-03-light.png");ImGui::GetStyle()=style;
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("COL-01_XGroups",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;
        for(int i=0;i<3;++i){const auto id=doc.AddColumn(f->sheet);doc.SetValues(id,std::vector<double>{1,3,5,7});f->columns.push_back(id);}
        pl::ColumnSettings x;x.column=f->columns[3];x.role=pl::Role::X;doc.Execute(p.worksheetEdit(x));
        WorkspaceTestAccess::Columns(*f->panel,f->sheet,f->columns);ctx->Yield(3);const auto depth=doc.undo->GetUndoDepth();
        ctx->ItemClick(PlotTypeItem("line"));ctx->Yield(5);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        for(auto id:f->session->graphs)if(id!=f->graph)f->graph=id;
        const auto curves=p.children(pl::activeLayer(p,f->graph));IM_CHECK_EQ(curves.size(),3u);
        for(std::size_t n=0;n<curves.size();++n)IM_CHECK_EQ(std::get<pl::Plot>(p.object(curves[n]).data).x,f->columns[n==2?3:0]);
        FocusGraph(ctx,*f);ctx->Yield(4);ObjectCapture(ctx,"COL-01-dark.png");
        const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);ObjectCapture(ctx,"COL-01-light.png");ImGui::GetStyle()=style;
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("COL-02_RolesErrorsRow",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;
        pl::ColumnSettings role;role.column=f->columns[0];role.role=pl::Role::Y;doc.Execute(p.worksheetEdit(role));
        const auto error=doc.AddColumn(f->sheet);doc.SetValues(error,std::vector<double>{.1,.2,.3,.4});role.column=error;role.role=pl::Role::YError;doc.Execute(p.worksheetEdit(role));
        WorkspaceTestAccess::Columns(*f->panel,f->sheet,f->columns);ctx->Yield(3);const auto depth=doc.undo->GetUndoDepth();
        ctx->ItemClick(PlotTypeItem("line"));ctx->Yield(4);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth);IM_CHECK_NE(Item(ctx,"Apply mapping"),0u);
        ObjectCapture(ctx,"COL-02-mapping-dark.png");const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);ObjectCapture(ctx,"COL-02-mapping-light.png");ImGui::GetStyle()=style;
        const auto combo=[&](pl::Id id){return Item(ctx,("###"+p.object(id).name+" / "+pl::roleTag(pl::Role::YError)).c_str());};
        Choose(ctx,combo(f->columns[0]),"None");Choose(ctx,combo(f->columns[1]),(p.object(error).name+"##"+std::to_string(error)).c_str());
        ctx->ItemClick(Item(ctx,"Apply mapping"));ctx->Yield(5);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        for(auto id:f->session->graphs)if(id!=f->graph)f->graph=id;
        const auto curves=p.children(pl::activeLayer(p,f->graph));IM_CHECK_EQ(curves.size(),2u);
        IM_CHECK_EQ(std::get<pl::Plot>(p.object(curves[0]).data).x,0u);IM_CHECK_EQ(std::get<pl::Plot>(p.object(curves[1]).data).yError,error);
        FocusGraph(ctx,*f);ctx->Yield(3);ObjectCapture(ctx,"COL-02-row-index.png");IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("DRG-01_MultiSheetPairs",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;
        const auto book=p.object(f->sheet).parent,other=doc.Create(p.root(),1,"Other book");
        const auto second=doc.Create(book,2,"Second sheet"),third=doc.Create(other,2,"Third sheet");
        doc.GrowRows(second,4);doc.GrowRows(third,4);const auto x=doc.AddColumn(second),y=doc.AddColumn(second),rowY=doc.AddColumn(third);
        doc.SetValues(x,std::vector<double>{10,20,30,40});doc.SetValues(y,std::vector<double>{4,3,2,1});doc.SetValues(rowY,std::vector<double>{3,5,7,9});
        pl::ColumnSettings role;role.column=x;role.role=pl::Role::X;doc.Execute(p.worksheetEdit(role));
        p.selectColumns({rowY,y,f->columns[1]});
        auto windows=Application::Get().GetEditorLayer().GetWindows();if(windows->IsLocked())ctx->MenuClick("//##MainMenuBar/Window/Lock layout");
        DockDocuments(ctx,*f);ctx->MenuClick("//##MainMenuBar/Window/Tile vertically");ctx->Yield(5);FocusSheet(ctx,*f);
        const auto source=Item(ctx,"Drag selection");IM_CHECK_NE(source,0u);
        FocusGraph(ctx,*f);const auto target=ctx->ItemInfo(Item(ctx,"Drop: New graph")).RectFull.GetCenter();FocusSheet(ctx,*f);
        p.selectColumns({rowY,y,f->columns[1]});ctx->Yield(2);
        const auto depth=doc.undo->GetUndoDepth();const auto before=p.children(p.root());
        ctx->MouseMove(source);ctx->MouseDown();ctx->MouseMoveToPos(target);ctx->Yield(3);IM_CHECK(ImGui::GetDragDropPayload()!=nullptr);ctx->MouseUp();ctx->Yield(6);
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);pl::Id graph=0;
        for(auto id:p.children(p.root()))if(std::find(before.begin(),before.end(),id)==before.end())graph=id;
        IM_CHECK_NE(graph,0u);const auto layer=pl::activeLayer(p,graph);const auto curves=p.children(layer);IM_CHECK_EQ(curves.size(),3u);
        const std::vector<pl::Id> xs{f->columns[0],x,0};for(std::size_t n=0;n<curves.size();++n)IM_CHECK_EQ(std::get<pl::Plot>(p.object(curves[n]).data).x,xs[n]);
        f->graph=graph;FocusGraph(ctx,*f);ObjectCapture(ctx,"DRG-01-dark.png");const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);ObjectCapture(ctx,"DRG-01-light.png");ImGui::GetStyle()=style;
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK(!p.objects().contains(graph));IM_CHECK(doc.undo->Redo());ctx->Yield(3);IM_CHECK(p.children(layer)==curves);IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("DRG-02_TargetLayerUndo",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto first=pl::activeLayer(p,f->graph);
        pl::Layer settings;settings.active=true;settings.frame={.55,.1,.4,.8};const auto beforeLayers=p.children(f->graph);
        doc.Execute(pl::createLayer(p,f->graph,"Drop target",settings));const auto targetLayer=pl::activeLayer(p,f->graph);
        auto firstObject=p.object(first);std::get<pl::Layer>(firstObject.data).frame={.05,.1,.4,.8};doc.Execute(p.change("Split frames",{firstObject}));
        auto windows=Application::Get().GetEditorLayer().GetWindows();if(windows->IsLocked())ctx->MenuClick("//##MainMenuBar/Window/Lock layout");
        DockDocuments(ctx,*f);ctx->MenuClick("//##MainMenuBar/Window/Tile vertically");ctx->Yield(5);FocusSheet(ctx,*f);p.selectColumns({f->columns[1]});ctx->Yield(3);
        auto drag=[&](ImVec2 target) {ctx->MouseMove(Item(ctx,"Drag selection"));ctx->MouseDown();ctx->MouseMoveToPos(target);ctx->Yield(3);ctx->MouseUp();ctx->Yield(5);};
        const auto& editor=f->session->plotEditors[targetLayer];IM_CHECK(editor.surface.has_value());
        const auto target=ImVec2((editor.surface->dataMin.x+editor.surface->dataMax.x)*.5f,(editor.surface->dataMin.y+editor.surface->dataMax.y)*.5f);
        const auto initial=p.children(first);auto depth=doc.undo->GetUndoDepth();drag(target);
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);IM_CHECK_EQ(p.children(targetLayer).size(),1u);IM_CHECK(p.children(first)==initial);
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK(p.children(targetLayer).empty());IM_CHECK(doc.undo->Redo());ctx->Yield(3);
        FocusGraph(ctx,*f);const auto newLayer=ctx->ItemInfo(Item(ctx,"Drop: New layer")).RectFull.GetCenter();FocusSheet(ctx,*f);depth=doc.undo->GetUndoDepth();
        const auto layers=p.children(f->graph);drag(newLayer);IM_CHECK_EQ(p.children(f->graph).size(),layers.size()+1);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        FocusGraph(ctx,*f);ObjectCapture(ctx,"DRG-02-dark.png");const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);ObjectCapture(ctx,"DRG-02-light.png");ImGui::GetStyle()=style;
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK(p.children(f->graph)==layers);IM_CHECK(doc.undo->Redo());ctx->Yield(3);IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("DRG-03_RejectForeignProjectUnits",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);pl::Id sourceColumn=f->columns[1];
        auto windows=Application::Get().GetEditorLayer().GetWindows();if(windows->IsLocked())ctx->MenuClick("//##MainMenuBar/Window/Lock layout");
        DockDocuments(ctx,*f);ctx->MenuClick("//##MainMenuBar/Window/Tile vertically");ctx->Yield(5);FocusSheet(ctx,*f);
        auto rejected=[&](bool foreign) {
            p.selectColumns({sourceColumn});ctx->Yield(2);const auto before=p.children(layer);const auto depth=doc.undo->GetUndoDepth();const auto revision=p.revision();
            const auto& editor=f->session->plotEditors[layer];IM_CHECK(editor.surface.has_value());
            const auto target=ImVec2((editor.surface->dataMin.x+editor.surface->dataMax.x)*.5f,(editor.surface->dataMin.y+editor.surface->dataMax.y)*.5f);
            ctx->MouseMove(Item(ctx,"Drag selection"));ctx->MouseDown();ctx->MouseMoveToPos(target);ctx->Yield(3);
            auto* payload=ImGui::GetDragDropPayload();IM_CHECK(payload!=nullptr);
            if(foreign)static_cast<pl::Id*>(payload->Data)[0]=p.id()+1;
            ctx->MouseUp();ctx->Yield(5);IM_CHECK(p.children(layer)==before);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth);IM_CHECK_EQ(p.revision(),revision);
            IM_CHECK(f->session->status.find(foreign?"another project":"Y units")!=std::string::npos);
        };
        rejected(true);ObjectCapture(ctx,"DRG-03-foreign.png");
        sourceColumn=doc.AddColumn(f->sheet);doc.SetValues(sourceColumn,std::vector<double>{4,3,2,1});
        pl::ColumnSettings units;units.column=sourceColumn;units.units="A";doc.Execute(p.worksheetEdit(units));FocusSheet(ctx,*f);rejected(false);
        ObjectCapture(ctx,"DRG-03-dark.png");const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);ObjectCapture(ctx,"DRG-03-light.png");ImGui::GetStyle()=style;IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("COL-03_DropOneUndo",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;
        const auto extra=doc.AddColumn(f->sheet);doc.SetValues(extra,std::vector<double>{3,6,9,12});f->columns.push_back(extra);
        auto windows=Application::Get().GetEditorLayer().GetWindows();if(windows->IsLocked())ctx->MenuClick("//##MainMenuBar/Window/Lock layout");
        DockDocuments(ctx,*f);ctx->MenuClick("//##MainMenuBar/Window/Tile vertically");ctx->Yield(5);FocusSheet(ctx,*f);
        WorkspaceTestAccess::Columns(*f->panel,f->sheet,f->columns);ctx->Yield(3);
        const auto layer=pl::activeLayer(p,f->graph);const auto before=p.children(layer);const auto depth=doc.undo->GetUndoDepth();
        const auto icon=Item(ctx,"##plot-selection");IM_CHECK_NE(icon,0u);const auto& editor=f->session->plotEditors[layer];IM_CHECK(editor.surface.has_value());
        const auto target=ImVec2((editor.surface->dataMin.x+editor.surface->dataMax.x)*.5f,(editor.surface->dataMin.y+editor.surface->dataMax.y)*.5f);
        ctx->MouseMove(icon);ctx->MouseDown();ctx->MouseMoveToPos(target);ctx->Yield(3);IM_CHECK(ImGui::GetDragDropPayload()!=nullptr);ctx->MouseUp();ctx->Yield(5);
        IM_CHECK_EQ(p.children(layer).size(),before.size()+2);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        for(auto curve:p.children(layer))IM_CHECK_NE(std::get<pl::Plot>(p.object(curve).data).y,f->columns[0]);
        ObjectCapture(ctx,"COL-03-drop-dark.png");const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);ObjectCapture(ctx,"COL-03-drop-light.png");ImGui::GetStyle()=style;
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK(p.children(layer)==before);IM_CHECK(doc.undo->Redo());ctx->Yield(3);IM_CHECK_EQ(p.children(layer).size(),before.size()+2);IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("FLD-01_FolderContents",false,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto root=p.root();
        const auto archive=doc.Create(root,0,"Archive");std::vector<pl::Object> notes;std::vector<pl::Id> ids;
        for(int i=0;i<220;++i){const auto id=p.reserveId();ids.push_back(id);char name[32];std::snprintf(name,sizeof(name),"Measurement %03d",i);notes.push_back({id,root,name,0,pl::Note{}});}
        doc.Execute(p.change("Folder fixture",std::move(notes)));WorkspaceTestAccess::Browse(*f->panel,root);ctx->Yield(6);
        IM_CHECK_EQ(WorkspaceTestAccess::ContentsRows(*f->panel).size(),221u);
        ctx->ItemClick(Item(ctx,"Name"));ctx->Yield(2);IM_CHECK_EQ(WorkspaceTestAccess::ContentsRows(*f->panel).front().id,ids.back());
        ctx->ItemClick(Item(ctx,"Name"));ctx->Yield(2);IM_CHECK_EQ(WorkspaceTestAccess::ContentsRows(*f->panel).front().id,archive);
        const auto first="##item:"+std::to_string(ids[0]),second="##item:"+std::to_string(ids[1]);
        ctx->ItemClick(Item(ctx,first.c_str()));ctx->KeyDown(ImGuiMod_Shift);ctx->ItemClick(Item(ctx,second.c_str()));ctx->KeyUp(ImGuiMod_Shift);
        IM_CHECK_EQ(WorkspaceTestAccess::ContentsSelection(*f->panel).size(),2u);
        ctx->ItemClick(Item(ctx,first.c_str()));ctx->KeyDown(ImGuiMod_Ctrl);ctx->ItemClick(Item(ctx,second.c_str()));ctx->KeyUp(ImGuiMod_Ctrl);
        IM_CHECK_EQ(WorkspaceTestAccess::ContentsSelection(*f->panel).size(),2u);
        ctx->ItemClick(Item(ctx,first.c_str()),ImGuiMouseButton_Right);ctx->Yield(2);ctx->ItemClick(Item(ctx,"Move to folder..."));ctx->Yield(3);
        Choose(ctx,Item(ctx,"###Destination"),("Archive ["+std::to_string(archive)+"]").c_str());ctx->ItemClick(Item(ctx,"Move"));ctx->Yield(3);
        IM_CHECK_EQ(p.object(ids[0]).parent,archive);IM_CHECK_EQ(p.object(ids[1]).parent,archive);IM_CHECK(doc.undo->Undo());ctx->Yield(3);
        ctx->ItemClick(Item(ctx,first.c_str()),ImGuiMouseButton_Right);ctx->Yield(2);ctx->ItemClick(Item(ctx,"Rename"));ctx->Yield(3);
        ctx->ItemInput(Item(ctx,"###Name"));ctx->KeyCharsReplace("Renamed measurement");ctx->ItemClick(Item(ctx,"Apply"));ctx->Yield(3);
        IM_CHECK_EQ(p.object(ids[0]).name,"Renamed measurement");IM_CHECK(doc.undo->Undo());ctx->Yield(3);
        ctx->ItemClick(Item(ctx,first.c_str()));ctx->KeyDown(ImGuiMod_Ctrl);ctx->ItemClick(Item(ctx,second.c_str()));ctx->KeyUp(ImGuiMod_Ctrl);
        ctx->ItemClick(Item(ctx,first.c_str()),ImGuiMouseButton_Right);ctx->Yield(2);ctx->ItemClick(Item(ctx,"Delete..."));ctx->Yield(3);
        ctx->ItemClick(Item(ctx,"Delete all listed"));ctx->Yield(3);IM_CHECK(!p.objects().contains(ids[0]));IM_CHECK(!p.objects().contains(ids[1]));
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK(p.objects().contains(ids[0]));IM_CHECK(p.objects().contains(ids[1]));
        ctx->ItemClick(Item(ctx,first.c_str()));ctx->KeyDown(ImGuiMod_Ctrl);ctx->KeyPress(ImGuiKey_A);ctx->KeyUp(ImGuiMod_Ctrl);ctx->Yield(2);
        IM_CHECK_EQ(WorkspaceTestAccess::ContentsSelection(*f->panel).size(),221u);
        ctx->KeyPress(ImGuiKey_Delete);ctx->Yield(3);
        ObjectCapture(ctx,"FLD-01-delete-221.png");ctx->ItemClick(Item(ctx,"Delete all listed"));ctx->Yield(3);IM_CHECK_EQ(pl::folderContents(p,root).size(),0u);
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK_EQ(pl::folderContents(p,root).size(),221u);
        ctx->ItemDoubleClick(Item(ctx,first.c_str()));ctx->Yield(4);IM_CHECK(f->session->notes.contains(ids[0]));
        doc.SetNote(ids[0],"Measurement notes\nOriginal samples retained; folder actions are undoable.");ctx->Yield(3);
        ObjectCapture(ctx,"FLD-01-dark.png");const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);ObjectCapture(ctx,"FLD-01-light.png");ImGui::GetStyle()=style;
    });
    add("FLD-02_SavedTagView",false,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto root=doc.project->root();const auto note=doc.Create(root,8,"Accepted note"),other=doc.Create(root,8,"Pending note");
        pl::TagEdit edit;edit.target=note;pl::MetadataField field;field.name="Review state";field.value=std::string{"OK"};field.manual=true;field.status=pl::MetadataStatus::Confirmed;edit.fields.push_back(field);IM_CHECK(!doc.TagCommand(edit).error);
        WorkspaceTestAccess::Browse(*f->panel,root);ctx->Yield(5);ctx->ItemClick(Item(ctx,"Save tag view..."));ctx->Yield(3);
        ctx->ItemInput(Item(ctx,"###Name"));ctx->KeyCharsReplace("Accepted");ctx->ItemInput(Item(ctx,"###Tag"));ctx->KeyCharsReplace("Review state");ctx->ItemInput(Item(ctx,"###Value"));ctx->KeyCharsReplace("OK");ctx->ItemClick(Item(ctx,"Save view"));ctx->Yield(4);
        IM_CHECK_EQ(pl::savedTagViews(*doc.project).size(),1u);const auto view=pl::savedTagViews(*doc.project).front().id;
        IM_CHECK_EQ(WorkspaceTestAccess::ContentsRows(*f->panel).size(),1u);
        edit.target=other;IM_CHECK(!doc.TagCommand(edit).error);ctx->Yield(4);IM_CHECK_EQ(WorkspaceTestAccess::ContentsRows(*f->panel).size(),2u);
        const auto path=GuiTests::EvidenceDirectory()/"saved-view.plotlab";doc.Save(path);doc.Open(path);f->session->RefreshWindows();ctx->Yield(5);WorkspaceTestAccess::Browse(*f->panel,root,view);ctx->Yield(4);
        IM_CHECK_EQ(WorkspaceTestAccess::ContentsRows(*f->panel).size(),2u);ObjectCapture(ctx,"FLD-02-dark.png");
        const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);ObjectCapture(ctx,"FLD-02-light.png");ImGui::GetStyle()=style;
    });
    add("FLD-03_EnterSubproject",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto root=doc.project->root(),folder=doc.Create(root,0,"Series"),book=doc.project->object(f->sheet).parent;
        const auto inside=doc.Create(folder,8,"Lab note"),outside=doc.Create(root,8,"Outside note");doc.MoveObjects({book,f->graph},folder);f->session->Show(outside);
        WorkspaceTestAccess::Browse(*f->panel,root);ctx->Yield(5);
        ctx->ItemClick(Item(ctx,("##item:"+std::to_string(folder)).c_str()),ImGuiMouseButton_Right);ctx->Yield(2);ctx->ItemClick(Item(ctx,"Enter subproject"));ctx->Yield(5);
        IM_CHECK_EQ(pl::enteredFolder(*doc.project),folder);IM_CHECK(pl::windowInSubproject(*doc.project,f->sheet));IM_CHECK(pl::windowInSubproject(*doc.project,f->graph));IM_CHECK(pl::windowInSubproject(*doc.project,inside));IM_CHECK(!pl::windowInSubproject(*doc.project,outside));
        for(auto* window:GImGui->Windows)if(window->Active && !(window->Flags&ImGuiWindowFlags_ChildWindow))IM_CHECK(std::string_view(window->Name).find("Outside note")==std::string_view::npos);
        ObjectCapture(ctx,"FLD-03-dark.png");const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);ObjectCapture(ctx,"FLD-03-light.png");ImGui::GetStyle()=style;
        ctx->ItemClick(Item(ctx,"Show whole project"));ctx->Yield(4);IM_CHECK_EQ(pl::enteredFolder(*doc.project),root);
        bool restored=false;for(auto* window:GImGui->Windows)restored|=window->Active && std::string_view(window->Name).find("Outside note")!=std::string_view::npos;IM_CHECK(restored);
    });
    add("REC-01_CandidatesConfirmationUndoThemes",false,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto root=GuiTests::EvidenceDirectory()/"recognition-input";std::filesystem::create_directories(root);
        std::ofstream(root/"source.dat")<<"U\tI\nV\tA\n1\t.1\n2\t.1\n3\t.1\n4\t.08\n";
        doc.importUi.recipe={};GuiTests::SetFileDialogAnswers({Path(root)});ctx->MenuClick("//##MainMenuBar/File/Import...");ctx->Yield(30);auto preview=doc.WaitImport();ctx->Yield(5);
        IM_CHECK_EQ(preview->items[0].plan->measurement.selected,"iv");IM_CHECK(!preview->items[0].plan->ready());IM_CHECK_EQ(doc.undo->GetUndoDepth(),0u);
        ctx->ItemClick(Item(ctx,"###import.tab.columns"));ctx->Yield(3);ctx->ItemClick(Item(ctx,"Recognition evidence"));ctx->MouseMoveToPos({20,20});ctx->Yield(3);ObjectCapture(ctx,"REC-01-dark-candidates.png");
        ctx->ItemClick(Item(ctx,"Confirm processing"));ctx->Yield(30);preview=doc.WaitImport();ctx->Yield(4);IM_CHECK(preview->items[0].plan->ready());
        const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->ScrollToItemY(Item(ctx,"Confirm processing"));ctx->MouseMoveToPos({20,20});ctx->Yield(3);ObjectCapture(ctx,"REC-01-light-confirmed.png");
        ctx->ItemClick(Item(ctx,"Validate All"));ctx->Yield(3);doc.WaitImport();ctx->Yield(4);ctx->ItemClick(Item(ctx,"Import selected files"));ctx->Yield(3);auto result=doc.WaitImport();ctx->Yield(4);
        IM_CHECK_NE(result->items[0].worksheet,0u);IM_CHECK_EQ(doc.undo->GetUndoDepth(),1u);IM_CHECK(doc.undo->Undo());IM_CHECK_EQ(doc.project->objects().size(),1u);IM_CHECK(doc.undo->Redo());
        ImGui::GetStyle()=style;IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("REC-02_ContradictionGenericGroupThemes",false,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto root=GuiTests::EvidenceDirectory()/"contradiction-input";std::filesystem::create_directories(root);
        for(const auto* name:{"one.dat","two.dat"})std::ofstream(root/name)<<"Frequency [Hz]\tCapacitance [F]\tConductance [S]\n.5\t1e16\t-1\n.4\t2e16\t-.9\n";
        doc.importUi.recipe={};GuiTests::SetFileDialogAnswers({Path(root)});ctx->MenuClick("//##MainMenuBar/File/Import...");ctx->Yield(30);auto preview=doc.WaitImport();ctx->Yield(5);
        for(const auto& item:preview->items)IM_CHECK(item.plan->measurement.selected.empty());
        ctx->ItemClick(Item(ctx,"###import.tab.columns"));ctx->Yield(3);ctx->ItemClick(Item(ctx,"Recognition evidence"));ctx->MouseMoveToPos({20,20});ctx->Yield(3);ObjectCapture(ctx,"REC-02-dark-contradiction.png");
        ctx->ItemClick(Item(ctx,"Group profile"));ctx->Yield(2);ctx->ItemClick("//**/Generic Table");ctx->Yield(30);preview=doc.WaitImport();ctx->Yield(5);
        for(const auto& item:preview->items){IM_CHECK_EQ(item.plan->measurement.selected,"generic");IM_CHECK(item.plan->ready());}
        const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->MouseMoveToPos({20,20});ctx->Yield(3);ObjectCapture(ctx,"REC-02-light-generic.png");ImGui::GetStyle()=style;
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("TAGF-01_FolderTreePreviewUndoThemes",false,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto root=GuiTests::EvidenceDirectory()/"folder-input";
        std::filesystem::create_directories(root/"after");std::filesystem::create_directories(root/"empty");
        std::ofstream(root/"tags.yaml")<<"define: {Reading: {unit: K, use_as: temperature}}\nnames: ['{Device}_P{Reading}K_*dark']\ntags: {Stage: before}\nfiles: {'after/**': {Stage: after}}\n";
        for(const auto& folder:{root,root/"after"})std::ofstream(folder/"a_P300K_+blueLED100_dark.dat")<<"X\tY\nV\tA\n1\t2\n3\t4\n";
        doc.importUi.recipe.mapping={{"X","X","V",pl::Role::X},{"Y","Y","A",pl::Role::Y}};
        GuiTests::SetFileDialogAnswers({Path(root)});ctx->MenuClick("//##MainMenuBar/File/Import...");ctx->Yield(30);auto preview=doc.WaitImport();ctx->Yield(4);
        IM_CHECK_EQ(preview->items.size(),2u);IM_CHECK_EQ(doc.project->objects().size(),1u);IM_CHECK_EQ(preview->items[0].plan->unreadName,"+blueLED100_");
        ctx->MouseMoveToPos({20,20});ctx->Yield(3);ObjectCapture(ctx,"TAGF-01-dark-preview.png");const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);ctx->MouseMoveToPos({20,20});ctx->Yield(3);ObjectCapture(ctx,"TAGF-01-light-preview.png");
        ctx->ItemClick(Item(ctx,"Validate All"));ctx->Yield(3);doc.WaitImport();ctx->Yield(4);ctx->ItemClick(Item(ctx,"Import selected files"));ctx->Yield(3);auto result=doc.WaitImport();ctx->Yield(4);
        IM_CHECK_NE(result->items[0].worksheet,0u);IM_CHECK_NE(doc.project->object(result->items[0].workbook).parent,doc.project->root());IM_CHECK_EQ(doc.undo->GetUndoDepth(),1u);ctx->MouseMoveToPos({20,20});ctx->Yield(3);ObjectCapture(ctx,"TAGF-01-light-imported.png");
        IM_CHECK(doc.undo->Undo());IM_CHECK_EQ(doc.project->objects().size(),1u);IM_CHECK(doc.undo->Redo());ImGui::GetStyle()=style;ctx->Yield(3);ctx->MouseMoveToPos({20,20});ctx->Yield(3);ObjectCapture(ctx,"TAGF-01-dark-redo.png");IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("TAGF-02_GroupConflictYaml",false,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto root=GuiTests::EvidenceDirectory()/"conflict-input";std::filesystem::create_directories(root);
        std::ofstream(root/"tags.yaml")<<"define: {Reading: {unit: K, use_as: temperature}}\nnames: ['{Device}_{Reading}K']\n";
        for(const auto* name:{"one_300K.dat","two_300K.dat"})std::ofstream(root/name)<<"Sensor: 301\nX\tY\nV\tA\n1\t2\n";
        auto& recipe=doc.importUi.recipe;recipe.preambleLines=1;recipe.mapping={{"X","X","V",pl::Role::X},{"Y","Y","A",pl::Role::Y}};pl::MetadataRule rule;rule.id="header-sensor";rule.field="Reading";rule.source=pl::MetadataSource::HeaderKey;rule.key="Sensor";rule.units="K";rule.numeric=true;recipe.variables.push_back(rule);
        GuiTests::SetFileDialogAnswers({Path(root)});ctx->MenuClick("//##MainMenuBar/File/Import...");ctx->Yield(30);auto preview=doc.WaitImport();ctx->Yield(4);
        IM_CHECK_EQ(preview->items.size(),2u);IM_CHECK(preview->items[0].plan->conflictGroups==preview->items[1].plan->conflictGroups);ctx->MouseMoveToPos({20,20});ctx->Yield(3);ObjectCapture(ctx,"TAGF-02-dark-conflict.png");
        ctx->ItemClick(Item(ctx,"###import.tab.variables"));ctx->Yield(3);ctx->ItemClick(Item(ctx,"Use candidate"));ctx->Yield(30);preview=doc.WaitImport();ctx->Yield(4);
        for(const auto& item:preview->items)IM_CHECK(item.plan->ready());
        const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);ctx->MouseMoveToPos({20,20});ctx->Yield(3);ObjectCapture(ctx,"TAGF-02-light-resolved.png");ImGui::GetStyle()=style;IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("OWN1211_65_VariablesPanelAddDeleteUndo",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;WorkspaceTestAccess::Variables(*f->panel);ctx->Yield(4);ctx->SetRef("//###PlotLabVariables");
        const auto depth=doc.undo->GetUndoDepth();const auto before=std::get<pl::Worksheet>(doc.project->object(f->sheet).data).variables.size();
        ctx->ItemClick(Item(ctx,"Add"));ctx->Yield(3);
        IM_CHECK_EQ(std::get<pl::Worksheet>(doc.project->object(f->sheet).data).variables.size(),before+1);
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        // Row buttons are "Delete##<variable id>"; the new variable is the last one in the sheet.
        const auto added=std::get<pl::Worksheet>(doc.project->object(f->sheet).data).variables.back().id;
        ctx->ItemClick(Item(ctx,("Delete##"+std::to_string(added)).c_str()));ctx->Yield(3);
        IM_CHECK_EQ(std::get<pl::Worksheet>(doc.project->object(f->sheet).data).variables.size(),before);
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+2);
    });
    add("OWN1211_65b_LookupPreviewMatchesEngine",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;WorkspaceTestAccess::Variables(*f->panel);ctx->Yield(4);ctx->SetRef("//###PlotLabVariables");
        const auto column=doc.project->children(f->sheet).front();
        // The preview calls the same engine lookup; a value far outside the data matches nothing.
        IM_CHECK_EQ(pl::lookupIndexOf(*doc.project,column,1e30,0,0,0).total,0u);
        ctx->Yield(2);
    });
    add("TAG-01_ManualEditUndoThemes",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;WorkspaceTestAccess::Tags(*f->panel,doc.project->root());ctx->Yield(5);ctx->SetRef("//###PlotLabTags");
        ObjectCapture(ctx,"TAG-01-dark-before.png");ctx->ItemInput(Item(ctx,"###Tag name"));ctx->KeyCharsReplace("Device code");ctx->ItemInput(ImHashStr("Value",0,UiWindow("Tags")->ID));ctx->KeyCharsReplace("001");ctx->ItemClick(Item(ctx,"Apply value"));ctx->Yield(5);
        IM_CHECK_EQ(pl::tagText(pl::resolveTag(*doc.project,f->sheet,"Device code")),"001");ObjectCapture(ctx,"TAG-01-dark-after.png");
        const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);ObjectCapture(ctx,"TAG-01-light-before.png");ctx->ItemClick(Item(ctx,"Undo"));ctx->Yield(3);
        IM_CHECK(pl::resolveTag(*doc.project,f->sheet,"Device code").state==pl::TagState::Missing);ObjectCapture(ctx,"TAG-01-light-after.png");ImGui::GetStyle()=style;
    });
    add("TAG-02_YamlPreviewSaveApply",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto path=(GuiTests::EvidenceDirectory()/"tag-input.yaml");
        std::ofstream(path)<<"define:\n  Thermal reading: {unit: K, use_as: temperature}\n  Review: {values: [OK, rejected]}\ntags:\n  Thermal reading: 300 K\n  Review: OK\n";
        WorkspaceTestAccess::Tags(*f->panel,doc.project->root());ctx->Yield(4);ctx->SetRef("//###PlotLabTags");GuiTests::SetFileDialogAnswers({path});ctx->ItemClick(Item(ctx,"Preview tags.yaml..."));ctx->Yield(4);
        IM_CHECK(pl::resolveTagRole(*doc.project,f->sheet,"temperature").state==pl::TagState::Missing);ObjectCapture(ctx,"TAG-02-dark-preview.png");
        const auto saved=(GuiTests::EvidenceDirectory()/"tags.yaml");GuiTests::SetFileDialogAnswers({saved});ctx->ItemClick(Item(ctx,"Save as tags.yaml..."));ctx->Yield(3);IM_CHECK(std::filesystem::exists(saved));
        ctx->ItemClick(Item(ctx,"Apply tags.yaml"));ctx->Yield(4);IM_CHECK_EQ(std::get<double>(*pl::resolveTagRole(*doc.project,f->sheet,"temperature").field.value),300.);
        const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(4);ObjectCapture(ctx,"TAG-02-light-applied.png");ImGui::GetStyle()=style;
        IM_CHECK(doc.undo->Undo());IM_CHECK(pl::resolveTagRole(*doc.project,f->sheet,"temperature").state==pl::TagState::Missing);
    });
    add("TAG-03_InheritedNullAndProvenance",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;pl::TagEdit edit;edit.target=doc.project->root();pl::MetadataField field;field.name="Device code";field.value=std::string{"001"};field.manual=true;field.status=pl::MetadataStatus::Confirmed;field.candidates.push_back({*field.value,"manual","project root",pl::MetadataSource::Manual});edit.fields.push_back(field);IM_CHECK(!doc.TagCommand(edit).error);
        WorkspaceTestAccess::Tags(*f->panel,f->columns[1]);ctx->Yield(4);ctx->SetRef("//###PlotLabTags");IM_CHECK(pl::resolveTag(*doc.project,f->columns[1],"Device code").inherited);ObjectCapture(ctx,"TAG-03-dark-inherited.png");
        ctx->ItemClick(Item(ctx,"##tag"));ctx->ItemClick(Item(ctx,"###Stop inheritance (null)"));ctx->ItemClick(Item(ctx,"Apply value"));ctx->Yield(4);
        IM_CHECK(pl::resolveTag(*doc.project,f->columns[1],"Device code").state==pl::TagState::Suppressed);
        const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);ObjectCapture(ctx,"TAG-03-light-null.png");ImGui::GetStyle()=style;
    });
    add("TAG-04_LiteralNamesAndSuggestionIds",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;pl::TagEdit edit;edit.target=doc.project->root();
        for(const auto* name:{"alpha###tail","beta###tail"}){pl::MetadataField field;field.name=name;field.value=std::string{"1"};field.status=pl::MetadataStatus::Confirmed;field.manual=true;edit.fields.push_back(field);}IM_CHECK(!doc.TagCommand(edit).error);
        edit.target=f->columns[1];edit.fields.resize(1);edit.fields[0].value=1.;IM_CHECK(!doc.TagCommand(edit).error);
        WorkspaceTestAccess::Tags(*f->panel,doc.project->root());ctx->Yield(4);ctx->SetRef("//###PlotLabTags");ctx->ItemClick(Item(ctx,"##tag"));ctx->ItemClick(Item(ctx,"###Existing values"));ctx->Yield(3);
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);ObjectCapture(ctx,"TAG-04-literal-names.png");ctx->PopupCloseAll();
    });
    add("PL_21_HistogramSettingsGeometryUndoAndFile",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;
        FocusSheet(ctx,*f);ctx->MenuClick("//##MainMenuBar/Plot/Histogram");ctx->Yield(4);
        f->graph=f->session->selected;const auto layer=pl::activeLayer(*doc.project,f->graph);
        const auto curve=doc.project->children(layer).front();
        FocusGraph(ctx,*f);ctx->MenuClick("//##MainMenuBar/Graph/Plot Details...");ctx->Yield(3);
        ctx->SetRef(UiWindow("Plot Details"));
        ctx->ItemClick(Item(ctx,"Fill"));ctx->Yield(3);
        Choose(ctx,Item(ctx,"###Data height"),"Relative frequency");ctx->Yield(2);
        IM_CHECK(f->session->views[layer].viewport.has_value());IM_CHECK_LT(f->session->views[layer].viewport->maxY,.5);
        ctx->ItemClick(Item(ctx,"###Custom bin range"));ctx->Yield(2);
        ctx->ItemInputValue(Item(ctx,"###End (sample units)"),8.f);ctx->Yield(2);
        ctx->ItemClick(Item(ctx,"###By bin width"));ctx->Yield(2);
        ctx->ItemInputValue(Item(ctx,"###Bin width (sample units)"),4.f);ctx->Yield(3);
        IM_CHECK_EQ(doc.project->series(curve).style.histogramNormalization,plot::HistogramNormalization::RelativeFrequency);
        auto entry=doc.project->series(curve);const auto geometry=plot::BuildChartGeometry(&entry,1,0);IM_CHECK_EQ(geometry.paths.size(),2u);
        IM_CHECK_EQ(geometry.paths[0].points[2][1],.25);IM_CHECK_EQ(geometry.paths[1].points[2][1],.75);
        doc.undo->Undo();IM_CHECK_EQ(*doc.project->series(curve).style.histogramBinWidth,1.);
        doc.undo->Redo();ctx->Yield(2);
        ctx->ItemClick(Item(ctx,"###Explicit bin edges"));ctx->Yield(2);
        ctx->ItemInputValue(Item(ctx,"###Edge 2 (sample units)"),8.f);ctx->Yield(2);
        Choose(ctx,Item(ctx,"###Data height"),"Density");ctx->Yield(2);
        IM_CHECK_EQ(doc.project->series(curve).style.histogramEdges,(std::vector<double>{0,8}));
        entry=doc.project->series(curve);const auto density=plot::BuildChartGeometry(&entry,1,0);IM_CHECK_EQ(density.paths[0].points[2][1]*8,1.);
        const auto file=std::filesystem::temp_directory_path()/"placcept1-histogram.plotlab";doc.Save(file);
        auto loaded=pl::Project::load(file);IM_CHECK(loaded.series(curve).style==doc.project->series(curve).style);std::filesystem::remove(file);
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"PL_21-histogram-settings.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
    });
    add("PL_44_GroupMetadataSixteenCurvesAndControls",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;
        for(int i=1;i<16;++i){const auto column=doc.AddColumn(f->sheet);doc.SetValues(column,std::vector<double>{double(i),double(i+1),double(i+2),double(i+3)});doc.PlotColumns(f->sheet,{column},plot::SeriesKind::Line,f->graph);}
        const auto layer=pl::activeLayer(*doc.project,f->graph);const auto ids=doc.project->children(layer);
        auto appearance=std::get<pl::Layer>(doc.project->object(layer).data);appearance.spec.legend.columns=2;doc.Execute(pl::editLayer(*doc.project,layer,std::move(appearance)));
        IM_CHECK_EQ(ids.size(),16u);plot::PlotEdit group;group.kind=plot::PlotEditKind::Group;group.text="IV";
        for(auto id:ids)group.series.push_back(std::to_string(id));IM_CHECK(ExecutePlotEdit(*doc.commands,doc.project,layer,group));
        for(unsigned i=0;i<ids.size();++i)doc.Execute(pl::setSeriesMetadata(*doc.project,ids[i],{{"T_K",{181+149.*i/15,"K"}}}));
        f->session->plotEditors[layer].selected={std::to_string(ids.front())};
        FocusGraph(ctx,*f);ctx->MenuClick(R"(//##MainMenuBar/Graph/Series \/ errors...)");ctx->Yield(3);
        IM_CHECK_NE(Item(ctx,"Edit source tags..."),0u);
        ctx->ItemClick(Item(ctx,"Group rules"));ctx->Yield(3);
        Choose(ctx,Item(ctx,"###Colour assignment"),"Position (Origin)");ctx->Yield(2);
        IM_CHECK_EQ(std::get<pl::Layer>(doc.project->object(layer).data).groupRules.at("IV").index,pl::GroupIndex::Position);
        Choose(ctx,Item(ctx,"###Colour assignment"),"Stable identity");ctx->Yield(2);
        ctx->ItemClick(Item(ctx,"###Map tag to colour"));ctx->Yield(3);
        const auto bars=pl::groupColorbars(*doc.project,layer);IM_CHECK_EQ(bars.size(),1u);IM_CHECK_EQ(bars[0].unit,"K");IM_CHECK_EQ(bars[0].minimum,181.);IM_CHECK_EQ(bars[0].maximum,330.);
        auto snapshot=doc.SnapshotGraph(f->graph);IM_CHECK_EQ(snapshot->series.size(),16u);
        IM_CHECK(snapshot->series.front().style.color!=snapshot->series.back().style.color);
        IM_CHECK(std::any_of(snapshot->overlays.begin(),snapshot->overlays.end(),[](const auto& overlay){return overlay.text=="IV: T_K (K)";}));
        ctx->ItemClick(Item(ctx,"###Metadata palette"));ctx->Yield(2);IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);ctx->PopupCloseAll();ctx->Yield(3);
        const auto& color=snapshot->overlays.front().color;const auto expected=ImGui::ColorConvertFloat4ToU32({color[0],color[1],color[2],color[3]});
        ImGuiCaptureImageBuf captured;ctx->CaptureReset();ctx->CaptureArgs->InOutputImageBuf=&captured;
        const bool capturedOk=ctx->CaptureScreenshot();ctx->CaptureArgs->InOutputImageBuf=nullptr;IM_CHECK(capturedOk);
        IM_CHECK(captured.SaveFile("PL_44-temperature-group.png"));
        IM_CHECK(std::any_of(captured.Data,captured.Data+captured.Width*captured.Height,[&](auto pixel){return (pixel&0x00ffffff)==(expected&0x00ffffff);}));
    });
    auto batchSetup=[f](ImGuiTestContext* ctx,bool mismatch) {
        auto& doc=*f->session->document;auto& p=*doc.project;
        pl::TagEdit definitions;definitions.target=p.root();definitions.definitions={{"","Device series"},{"","Sweep temperature","K"}};doc.Execute(pl::editTags(p,std::move(definitions)));
        std::vector<pl::Id> sheets{f->sheet};
        const int count=mismatch?40:16;
        for(int i=1;i<count;++i) {
            pl::Table table;table.names={"X","Y"};table.columns.resize(2);table.columns[0].role=pl::Role::X;table.columns[1].role=pl::Role::Y;
            table.columns[0].values()=std::vector<double>{1,2,3,4};table.columns[1].values()=std::vector<double>{2.+i,4.+i,6.+i,8.+i};
            doc.Execute(pl::importTable(p,p.root(),"Sweep "+std::to_string(i),table));
            for(const auto& [id,o]:p.objects())if(std::holds_alternative<pl::Worksheet>(o->data) && std::find(sheets.begin(),sheets.end(),id)==sheets.end())sheets.push_back(id);
        }
        for(int i=0;i<count;++i) {
            pl::TagEdit edit;edit.target=sheets[i];
            pl::MetadataField group;group.name="Device series";group.value=mismatch?std::string("Series ")+std::to_string(i):std::string(i<8?"001":"002");group.status=pl::MetadataStatus::Confirmed;group.manual=true;
            pl::MetadataField order;order.name="Sweep temperature";order.units="K";order.value=double(370-(i%8)*10);order.status=pl::MetadataStatus::Confirmed;order.manual=true;
            if(mismatch && i==0)group.value.reset();if(mismatch && i==1)group.status=pl::MetadataStatus::Conflict;if(mismatch && i==2)order.units="quux";
            edit.fields={group,order};doc.Execute(pl::editTags(p,std::move(edit)));
        }
        FocusGraph(ctx,*f);ctx->MenuClick(R"(//##MainMenuBar/Graph/Graph templates \/ batch...)");ctx->Yield(3);ctx->SetRef(UiWindow("Graph templates / batch"));
        ctx->ItemClick(Item(ctx,"Capture selected graph"));ctx->Yield(2);
        Choose(ctx,Item(ctx,"###One graph per tag"),"Device series");Choose(ctx,Item(ctx,"###Order curves by tag"),"Sweep temperature");
        ctx->ItemInputValue(Item(ctx,"###Name pattern"),"{group}");ctx->ItemClick(Item(ctx,"Select matching sheets"));
        ctx->ItemClick(Item(ctx,"Preflight mapping / destinations"));ctx->Yield(3);ctx->ItemClick(Item(ctx,"###Show thumbnail grid"));ctx->Yield(4);
        return sheets;
    };
    add("BPT-01_GroupByTag",true,[f,batchSetup](ImGuiTestContext* ctx) {
        const auto sheets=batchSetup(ctx,false);const auto& plan=BatchPanelTestAccess::Plan(*f->session->workflowPanel);
        IM_CHECK(plan.has_value());IM_CHECK(plan->valid());IM_CHECK_EQ(plan->items.size(),2u);
        for(const auto& item:plan->items){IM_CHECK_EQ(item.members.size(),8u);IM_CHECK_EQ(pl::tagText(pl::resolveTag(*f->session->document->project,item.members.front().worksheet,"Sweep temperature")),"300");}
        ctx->ScrollToItemY(Item(ctx,"###Show thumbnail grid"));ctx->Yield(3);
        ctx->ItemClick(Item(ctx,"001##graph"));ctx->KeyDown(ImGuiKey_LeftCtrl);ctx->ItemClick(Item(ctx,"002##graph"));ctx->KeyUp(ImGuiKey_LeftCtrl);ctx->Yield(2);IM_CHECK_EQ(BatchPanelTestAccess::Selected(*f->session->workflowPanel),2u);
        ObjectCapture(ctx,"BPT-01-dark.png");const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);ObjectCapture(ctx,"BPT-01-light.png");ImGui::GetStyle()=style;
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);IM_CHECK(BatchPanelTestAccess::Cached(*f->session->workflowPanel)<=2u);
    });
    add("BPT-02_GridMismatch",true,[f,batchSetup](ImGuiTestContext* ctx) {
        batchSetup(ctx,true);const auto& plan=BatchPanelTestAccess::Plan(*f->session->workflowPanel);IM_CHECK(plan.has_value());IM_CHECK(!plan->valid());IM_CHECK_EQ(plan->items.size(),40u);
        IM_CHECK(BatchPanelTestAccess::Cached(*f->session->workflowPanel)<plan->items.size());
        ctx->ScrollToItemY(Item(ctx,"###Show thumbnail grid"));ctx->Yield(3);ObjectCapture(ctx,"BPT-02-dark.png");
        const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);ObjectCapture(ctx,"BPT-02-light.png");ImGui::GetStyle()=style;
        GuiTests::RunOnMainThread(ctx,[&]{for(auto* window:GImGui->Windows)if(window->Active && std::string_view(window->Name).find("Batch thumbnail grid")!=std::string_view::npos)ImGui::SetScrollY(window,window->ScrollMax.y);});ctx->Yield(5);
        IM_CHECK_EQ(BatchPanelTestAccess::LastCached(*f->session->workflowPanel),39u);IM_CHECK(BatchPanelTestAccess::Cached(*f->session->workflowPanel)<10u);
        ObjectCapture(ctx,"BPT-02-scrolled-dark.png");ImGui::StyleColorsLight();ctx->Yield(3);ObjectCapture(ctx,"BPT-02-scrolled-light.png");ImGui::GetStyle()=style;IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("BPT-03_AcceptUndo",true,[f,batchSetup](ImGuiTestContext* ctx) {
        batchSetup(ctx,false);auto& doc=*f->session->document;auto& p=*doc.project;const auto before=p.objects().size(),depth=doc.undo->GetUndoDepth();
        ctx->ScrollToItemY(Item(ctx,"Run template batch"));ctx->ItemClick(Item(ctx,"Run template batch"));ctx->Yield(8);
        const auto graphs=doc.Workflow().PollBatch().graphs;IM_CHECK_EQ(graphs.size(),2u);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+2);
        auto changed=p.object(f->graph);std::get<pl::Graph>(changed.data).fontSizePt=17;doc.Execute(p.change("Source style",{changed}));
        Choose(ctx,Item(ctx,"###Style source"),p.object(f->graph).name.c_str());
        for(int i=0;i<2;++i){const auto parent=ImHashStr("batch-status",0,ImHashData(&i,sizeof(i),ctx->RefWindowID));ctx->ItemClick(ImHashStr("###Select for style",0,parent));}
        const auto styleDepth=doc.undo->GetUndoDepth();ctx->ScrollToItemY(Item(ctx,"Apply style to selected"));ctx->ItemClick(Item(ctx,"Apply style to selected"));ctx->Yield(3);
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),styleDepth+1);for(auto graph:graphs)IM_CHECK_EQ(std::get<pl::Graph>(p.object(graph).data).fontSizePt,17.);
        ObjectCapture(ctx,"BPT-03-dark.png");const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);ObjectCapture(ctx,"BPT-03-light.png");ImGui::GetStyle()=style;
        IM_CHECK(doc.undo->Undo());IM_CHECK(doc.undo->Undo());IM_CHECK(doc.undo->Undo());IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK_EQ(p.objects().size(),before);
        IM_CHECK(doc.undo->Redo());IM_CHECK(doc.undo->Redo());ctx->Yield(3);IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("PL_40_TemplateBatchControlsAndPublication",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;
        FocusGraph(ctx,*f);ctx->MenuClick(R"(//##MainMenuBar/Graph/Graph templates \/ batch...)");ctx->Yield(3);
        ctx->SetRef(UiWindow("Graph templates / batch"));
        ctx->ItemClick(Item(ctx,"Capture selected graph"));ctx->Yield(2);
        ctx->ItemInputValue(Item(ctx,"###Name pattern"),"{book}_{sheet}");
        ctx->ItemInputValue(Item(ctx,"###Width [mm]"),90.f);ctx->ItemInputValue(Item(ctx,"###Height [mm]"),70.f);
        ctx->ItemClick(Item(ctx,"Select matching sheets"));ctx->Yield(2);
        ctx->ItemClick(Item(ctx,"Preflight mapping / destinations"));ctx->Yield(3);
        IM_CHECK(doc.Workflow().PollBatch().graphs.empty());
        const auto output=std::filesystem::temp_directory_path()/"placcept1-batch";std::filesystem::create_directories(output);
        GuiTests::SetFileDialogAnswers({Path(output/"batch.png")});ctx->ItemClick(Item(ctx,"Output directory..."));ctx->Yield(2);
        ctx->ItemClick(Item(ctx,"Preflight mapping / destinations"));ctx->Yield(3);
        ctx->ItemClick(Item(ctx,"Preview thumbnail"));ctx->Yield(3);
        ctx->ItemClick(Item(ctx,"Run template batch"));
        for(int frame=0;frame<1200 && doc.Workflow().PollBatch().running;++frame){std::this_thread::sleep_for(std::chrono::milliseconds(2));ctx->Yield();}
        const auto& status=doc.Workflow().PollBatch();IM_CHECK(!status.running);IM_CHECK(status.errors.empty());IM_CHECK_EQ(status.graphs.size(),1u);
        const auto& graph=std::get<pl::Graph>(doc.project->object(status.graphs.front()).data);IM_CHECK_EQ(graph.widthMm,90.);IM_CHECK_EQ(graph.heightMm,70.);
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
        for(const auto& item:status.items)std::filesystem::remove(item.destination);std::filesystem::remove(output);
    });
    add("PL_01_EmptyStartNewProject",false,[f](ImGuiTestContext* ctx) {
        IM_CHECK_EQ(f->session->document->project->objects().size(),1u);
        const auto old=f->session->document->project;
        GuiTests::ClickAndCheck(ctx,"//##MainMenuBar/File/New Project",[&]{return f->session->document->project!=old;});
        IM_CHECK_EQ(f->session->document->project->objects().size(),1u);
    });
    add("PL_01_SampleProjectStarts",true,[f](ImGuiTestContext* ctx) {
        IM_CHECK(f->session->graphs.contains(f->graph));
        IM_CHECK(f->session->sheets.contains(f->sheet));
        IM_CHECK_GT(f->session->document->project->objects().size(),1u);
    });
    add("OBJ-01_VisibilityAndUndo",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(5);auto& doc=*f->session->document;
        const auto layer=pl::activeLayer(*doc.project,f->graph),curve=doc.project->children(layer).front();
        ObjectCapture(ctx,"OBJ-01-before.png");const auto depth=doc.undo->GetUndoDepth();
        ctx->ItemClick(ObjectItem(layer,curve,"##visible"));ctx->Yield(4);
        IM_CHECK(!std::get<pl::Plot>(doc.project->object(curve).data).visible);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        ObjectCapture(ctx,"OBJ-01-after.png");ctx->MenuClick("//##MainMenuBar/Edit/Undo");ctx->Yield(4);
        IM_CHECK(std::get<pl::Plot>(doc.project->object(curve).data).visible);
        ctx->ItemClick(ObjectItem(layer,0,"##visible"));ctx->Yield(3);IM_CHECK(!std::get<pl::Plot>(doc.project->object(curve).data).visible);
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);
    });
    add("OBJ-02_DragReorderPreservesColour",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto layer=pl::activeLayer(*doc.project,f->graph),a=doc.project->children(layer).front();
        const auto b=doc.AddSeries(f->graph,f->sheet,f->columns[0],f->columns[1]);doc.Rename(b,"Second curve");
        auto ca=doc.project->series(a).style.color,cb=doc.project->series(b).style.color;if(ca[3]<0)ca=plot::ScientificColor(0);if(cb[3]<0)cb=plot::ScientificColor(1);
        FocusGraph(ctx,*f);ctx->Yield(5);ObjectCapture(ctx,"OBJ-02-before.png");const auto depth=doc.undo->GetUndoDepth();
        const auto source=ctx->ItemInfo(ObjectItem(layer,b,"##curve")).RectFull.GetCenter(),target=ctx->ItemInfo(ObjectItem(layer,a,"##curve")).RectFull.GetCenter();
        ctx->MouseMoveToPos(source);ctx->MouseDown();ctx->MouseMoveToPos({source.x+12,source.y});ctx->Yield(2);ctx->MouseMoveToPos(target);ctx->Yield(2);ctx->MouseUp();ctx->Yield(5);
        IM_CHECK_EQ(doc.project->children(layer).front(),b);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        IM_CHECK(doc.project->series(a).style.color==ca);IM_CHECK(doc.project->series(b).style.color==cb);
        ObjectCapture(ctx,"OBJ-02-after.png");IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK_EQ(doc.project->children(layer).front(),a);
    });
    add("OBJ-03_DragBetweenLayers",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto layer=pl::activeLayer(*doc.project,f->graph),curve=doc.project->children(layer).front();
        doc.Execute(pl::createOverlayLayer(*doc.project,f->graph,"Layer2",&f->session->views));const auto targetLayer=doc.project->children(f->graph).back();
        auto color=doc.project->series(curve).style.color;if(color[3]<0)color=plot::ScientificColor(0);FocusGraph(ctx,*f);ctx->Yield(5);ObjectCapture(ctx,"OBJ-03-before.png");const auto depth=doc.undo->GetUndoDepth();
        const auto source=ctx->ItemInfo(ObjectItem(layer,curve,"##curve")).RectFull.GetCenter(),target=ctx->ItemInfo(ObjectItem(targetLayer,0,"##layer-node")).RectFull.GetCenter();
        ctx->MouseMoveToPos(source);ctx->MouseDown();ctx->MouseMoveToPos({source.x+12,source.y});ctx->Yield(2);ctx->MouseMoveToPos(target);ctx->Yield(2);ctx->MouseUp();ctx->Yield(5);
        IM_CHECK_EQ(doc.project->object(curve).parent,targetLayer);IM_CHECK_EQ(pl::activeLayer(*doc.project,f->graph),targetLayer);IM_CHECK(f->session->plotEditors[targetLayer].selected==std::vector<std::string>{std::to_string(curve)});IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);IM_CHECK(doc.project->series(curve).style.color==color);
        ObjectCapture(ctx,"OBJ-03-after.png");IM_CHECK(doc.undo->Undo());ctx->Yield(4);IM_CHECK_EQ(doc.project->object(curve).parent,layer);IM_CHECK(f->session->plotEditors[layer].selected==std::vector<std::string>{std::to_string(curve)});
    });
    add("OBJ-04_SelectionBothWaysAndDetails",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(4);auto& doc=*f->session->document;const auto layer=pl::activeLayer(*doc.project,f->graph),curve=doc.project->children(layer).front();
        auto& editor=f->session->plotEditors[layer];ObjectCapture(ctx,"OBJ-04-before.png");ctx->ItemClick(ObjectItem(layer,curve,"##curve"));ctx->Yield(3);
        IM_CHECK(editor.selected==std::vector<std::string>{std::to_string(curve)});
        editor.selected.clear();FocusGraph(ctx,*f);ctx->Yield(3);IM_CHECK(editor.legendRect.has_value());
        const auto r=*editor.legendRect;ctx->MouseMoveToPos({(r[0]+r[2])*.5f,(r[1]+r[3])*.5f});ctx->MouseClick();ctx->Yield(4);
        IM_CHECK(editor.selected==std::vector<std::string>{std::to_string(curve)});IM_CHECK_EQ(editor.detailsNode,curve);
        ctx->ItemClick(ObjectItem(layer,curve,"##curve"));ctx->MouseDoubleClick();ctx->Yield(5);
        IM_CHECK(editor.details);IM_CHECK_EQ(editor.detailsLevel,2);IM_CHECK_EQ(editor.detailsNode,curve);
        ObjectCapture(ctx,"OBJ-04-after.png");ctx->ItemClick(Item(ctx,"OK"));ctx->Yield(3);
        ctx->WindowFocus(UiWindow("Object Manager")->ID);ctx->KeyPress(ImGuiKey_F2);ctx->Yield(3);IM_CHECK(editor.details);ctx->ItemClick(Item(ctx,"OK"));ctx->Yield(3);
        ctx->ItemDoubleClick(ObjectItem(layer,0,"##layer-node"));ctx->Yield(5);IM_CHECK(editor.details);IM_CHECK_EQ(editor.detailsLevel,1);IM_CHECK_EQ(editor.detailsNode,layer);IM_CHECK(editor.frameGesture.selected);ctx->ItemClick(Item(ctx,"OK"));ctx->Yield(3);
        ctx->ItemDoubleClick(ObjectItem(0,0,"##graph-node"));ctx->Yield(5);IM_CHECK(editor.details);IM_CHECK_EQ(editor.detailsLevel,0);IM_CHECK_EQ(editor.detailsNode,f->graph);ctx->ItemClick(Item(ctx,"OK"));ctx->Yield(3);
    });
    add("OBJ-05_WorksheetToolbarAndGraphType",true,[f](ImGuiTestContext* ctx) {
        FocusSheet(ctx,*f);ctx->Yield(4);
        IM_CHECK(ctx->ItemInfo(PlotTypeItem("chart.18")).ItemFlags & ImGuiItemFlags_Disabled);
        WorkspaceTestAccess::Select(*f->panel,f->sheet,f->columns[0]);ctx->Yield(3);IM_CHECK(ctx->ItemInfo(PlotTypeItem("line")).ItemFlags & ImGuiItemFlags_Disabled);
        WorkspaceTestAccess::Select(*f->panel,f->sheet,f->columns[1]);ctx->Yield(3);IM_CHECK(!(ctx->ItemInfo(PlotTypeItem("scatter")).ItemFlags & ImGuiItemFlags_Disabled));
        ObjectCapture(ctx,"OBJ-05-before.png");const auto count=f->session->graphs.size();auto& doc=*f->session->document;const auto depth=doc.undo->GetUndoDepth();
        ctx->ItemClick(PlotTypeItem("scatter"));ctx->Yield(6);IM_CHECK_EQ(f->session->graphs.size(),count+1);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        pl::Id graph=0;for(auto id:f->session->graphs)if(id!=f->graph)graph=id;IM_CHECK_NE(graph,0u);
        const auto layer=pl::activeLayer(*doc.project,graph),curve=doc.project->children(layer).front();IM_CHECK(std::get<pl::Plot>(doc.project->object(curve).data).kind==plot::SeriesKind::Scatter);
        f->session->selected=graph;f->session->activate=graph;ctx->Yield(5);ctx->ItemClick(ObjectItem(layer,curve,"##curve","Worksheet selection"));ctx->Yield(3);
        const auto before=doc.undo->GetUndoDepth();ctx->ItemClick(PlotTypeItemOfGraph(doc.project->object(graph).name,"line"));ctx->Yield(5);
        IM_CHECK(std::get<pl::Plot>(doc.project->object(curve).data).kind==plot::SeriesKind::Line);IM_CHECK(std::get<pl::Plot>(doc.project->object(curve).data).style.marker==plot::Marker::None);IM_CHECK_EQ(doc.undo->GetUndoDepth(),before+1);
        ObjectCapture(ctx,"OBJ-05-after.png");IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK(std::get<pl::Plot>(doc.project->object(curve).data).kind==plot::SeriesKind::Scatter);
    });
    add("OBJ-06_ViewPersistenceAndThemes",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(4);ObjectCapture(ctx,"OBJ-06-dark-before.png");auto workspace=Application::Get().GetEditorLayer().GetWindows();
        auto* manager=UiWindow("Object Manager");auto* toolbar=OverlayWindow("##plot-types-overlay");IM_CHECK(manager && toolbar);IM_CHECK_NE(manager->DockId,0u);IM_CHECK_EQ(toolbar->DockId,0u);
        const auto dock=manager->DockId;const auto size=manager->Size;
        ctx->MenuClick("//##MainMenuBar/View/Object Manager");ctx->Yield(4);IM_CHECK(!UiWindow("Object Manager"));
        ctx->MenuClick("//##MainMenuBar/View/2D Graphs Toolbar");ctx->Yield(4);IM_CHECK(!OverlayWindow("##plot-types-overlay"));
        const auto saved=workspace->CaptureLayout();IM_CHECK(workspace->LoadLayout(saved));ctx->Yield(3);
        ctx->MenuClick("//##MainMenuBar/View/Object Manager");ctx->MenuClick("//##MainMenuBar/View/2D Graphs Toolbar");ctx->Yield(5);
        manager=UiWindow("Object Manager");IM_CHECK(manager!=nullptr);IM_CHECK_EQ(manager->DockId,dock);IM_CHECK_LT(std::abs(manager->Size.x-size.x),2.f);
        ObjectCapture(ctx,"OBJ-06-dark-after.png");
        const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(5);ObjectCapture(ctx,"OBJ-06-light-before.png");
        auto& doc=*f->session->document;const auto layer=pl::activeLayer(*doc.project,f->graph),curve=doc.project->children(layer).front();
        ctx->ItemClick(ObjectItem(layer,curve,"##visible"));ctx->Yield(4);IM_CHECK(!std::get<pl::Plot>(doc.project->object(curve).data).visible);
        IM_CHECK(doc.undo->Undo());ctx->Yield(4);ObjectCapture(ctx,"OBJ-06-light-after.png");ImGui::GetStyle()=style;
    });
    add("OBJ-07_GroupsContextAndUndo",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto layer=pl::activeLayer(*doc.project,f->graph),a=doc.project->children(layer).front();const auto b=doc.AddSeries(f->graph,f->sheet,f->columns[0],f->columns[1]);
        doc.Rename(b,"Second curve");FocusGraph(ctx,*f);ctx->Yield(4);ObjectCapture(ctx,"OBJ-07-before.png");
        ctx->ItemClick(ObjectItem(layer,a,"##curve"));ctx->KeyDown(ImGuiMod_Ctrl);ctx->ItemClick(ObjectItem(layer,b,"##curve"));ctx->KeyUp(ImGuiMod_Ctrl);ctx->Yield(3);
        IM_CHECK_EQ(f->session->plotEditors[layer].selected.size(),2u);const auto depth=doc.undo->GetUndoDepth();
        ctx->ItemClick(ObjectItem(layer,b,"##curve"),ImGuiMouseButton_Right);ctx->Yield(3);ctx->ItemClick(Item(ctx,"Group"));ctx->Yield(4);
        const auto group=std::get<pl::Plot>(doc.project->object(a).data).group;IM_CHECK(!group.empty());IM_CHECK_EQ(std::get<pl::Plot>(doc.project->object(b).data).group,group);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        ctx->ItemClick(ObjectItem(layer,0,"##visible",group.c_str()));ctx->Yield(3);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+2);
        IM_CHECK(!std::get<pl::Plot>(doc.project->object(a).data).visible && !std::get<pl::Plot>(doc.project->object(b).data).visible);
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);
        ctx->ItemClick(ObjectItem(layer,0,"##group",group.c_str()),ImGuiMouseButton_Right);ctx->Yield(3);ctx->ItemClick(Item(ctx,"Ungroup"));ctx->Yield(4);
        IM_CHECK(std::get<pl::Plot>(doc.project->object(a).data).group.empty());IM_CHECK(std::get<pl::Plot>(doc.project->object(b).data).group.empty());
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);ObjectCapture(ctx,"OBJ-07-after.png");
        ctx->ItemDoubleClick(ObjectItem(layer,0,"##group",group.c_str()));ctx->Yield(5);auto& editor=f->session->plotEditors[layer];IM_CHECK(editor.details);IM_CHECK_EQ(editor.objectGroup,group);
        ctx->ItemClick(Item(ctx,"OK"));ctx->Yield(3);
    });
    add("OBJ-08_AddLayerAndPreserveSavedLayout",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(4);auto& doc=*f->session->document;ObjectCapture(ctx,"OBJ-08-before.png");const auto depth=doc.undo->GetUndoDepth();
        ctx->ItemClick(Item(ctx,"##add-layer"));ctx->Yield(4);IM_CHECK_EQ(doc.project->children(f->graph).size(),2u);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        const auto added=pl::activeLayer(*doc.project,f->graph);const auto& overlay=std::get<pl::Layer>(doc.project->object(added).data);IM_CHECK(overlay.spec.right.has_value());IM_CHECK(!overlay.spec.x.visible && !overlay.spec.y.visible);IM_CHECK_NE(overlay.sharedX,0u);
        IM_CHECK(doc.undo->Undo());ctx->Yield(4);IM_CHECK_EQ(doc.project->children(f->graph).size(),1u);
        auto workspace=Application::Get().GetEditorLayer().GetWindows();Ref<EditorWindow> manager;
        for(const auto& window:workspace->Windows())if(window->GetType()=="hosted.Object Manager")manager=window;
        IM_CHECK(manager!=nullptr);IM_CHECK(manager->Capabilities().home==DockZone::Right);
        IM_CHECK(workspace->Execute({WindowAction::Float,manager->GetId()}));ctx->Yield(4);
        auto state=manager->GetState();state.x=990;state.y=110;state.width=320;state.height=420;manager->ApplyState(state);ctx->Yield(4);
        const auto saved=workspace->CaptureLayout();IM_CHECK(workspace->LoadLayout(saved));ctx->Yield(4);
        WorkspaceTestAccess::PreserveLayout(*f->panel);ctx->Yield(4);
        IM_CHECK_EQ(manager->GetState().dockId,0u);IM_CHECK_EQ(manager->GetState().width,320);IM_CHECK_EQ(manager->GetState().height,420);
        ObjectCapture(ctx,"OBJ-08-after.png");
    });
    add("PL_16_FileExamplesLoad",false,[f](ImGuiTestContext* ctx) {
        ctx->MenuClick("//##MainMenuBar/File/Examples/diode-iv-log");
        for(int frame=0;frame<600 && f->session->graphs.empty();++frame)ctx->Yield();
        IM_CHECK_EQ(f->session->graphs.size(),1u);IM_CHECK(!f->session->sheets.empty());
        const auto graph=*f->session->graphs.begin();
        IM_CHECK(!f->session->document->SnapshotGraph(graph)->series.empty());
    });
    add("PL_02_ColumnDefinitionEditable",true,[f](ImGuiTestContext* ctx) {
        WorkspaceTestAccess::Select(*f->panel,f->sheet,f->columns.front());ctx->Yield();
        GuiTests::ClickAndCheck(ctx,"//##MainMenuBar/Column/Properties...",[&]{return ctx->WindowInfo("Column Properties",ImGuiTestOpFlags_NoError).ID!=0;});
    });
    add("PL_03_SetColumnValuesShortcut",true,[f](ImGuiTestContext* ctx) {
        WorkspaceTestAccess::Select(*f->panel,f->sheet,f->columns[1]);ctx->Yield();
        GuiTests::ClickAndCheck(ctx,"//##MainMenuBar/Column/Set Column Values...",[&]{return ctx->WindowInfo("Set Values",ImGuiTestOpFlags_NoError).ID!=0;});
    });
    add("PL_20_LegendEditorMenu",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield();
        GuiTests::ClickAndCheck(ctx,"//##MainMenuBar/Graph/Legend...",[&] {
            const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
            return f->session->plotEditors[layer].legendDialog;
        });
    });
    add("PL_02_ColumnDefinitionEditsPersist",true,[f](ImGuiTestContext* ctx) {
        ctx->MenuClick("//##MainMenuBar/Column/Properties...");
        ctx->SetRef("Column Properties");
        ctx->ItemInputValue("###Long Name","QA edited signal");
        ctx->ItemInputValue("###Units","mA");
        GuiTests::ClickAndCheck(ctx,"OK",[&] {
            const auto& col=std::get<pl::Column>(f->session->document->project->object(f->columns[1]).data);
            return col.longName=="QA edited signal" && col.units=="mA";
        },false);
    });
    add("PL_02_ClickOutsideDismissesColumnDefinition",true,[f](ImGuiTestContext* ctx) {
        ctx->MenuClick("//##MainMenuBar/Column/Properties...");
        ctx->MouseMoveToPos({5,ImGui::GetIO().DisplaySize.y-5});ctx->MouseClick();ctx->Yield(3);
        IM_CHECK(!UiWindow("Column Properties") || !UiWindow("Column Properties")->WasActive);
    });
    add("PL_03_WorksheetManualRecalculation",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;
        pl::Formula formula;formula.expression="col(X)*3";formula.recalculate=pl::RecalculateMode::Manual;
        doc.SetColumnValues(f->columns[1],formula);doc.project->recompute().wait();
        doc.SetValues(f->columns[0],std::vector<double>{10,20,30,40});
        ctx->MenuClick("//##MainMenuBar/Column/Set Column Values...");ctx->SetRef("Set Values");ctx->Yield(3);
        ctx->ItemClick("Recalculate now");
        for(int frame=0;frame<600 && Values(*f).front()!=30;++frame)ctx->Yield();
        IM_CHECK_EQ(Values(*f).front(),30.);
    });
    add("PL_05_MaskAndOneUndo",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto before=doc.undo->GetUndoDepth();
        GuiTests::ClickAndCheck(ctx,"//##MainMenuBar/Column/Mask",[&] {
            return !std::get<pl::Column>(doc.project->object(f->columns[1]).data).masks.empty();
        });
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),before+1);
        GuiTests::ClickAndCheck(ctx,"//##MainMenuBar/Edit/Undo",[&] {
            return std::get<pl::Column>(doc.project->object(f->columns[1]).data).masks.empty();
        });
    });
    add("PL_06_SecondGraphFromWorksheet",true,[f](ImGuiTestContext* ctx) {
        const auto count=f->session->graphs.size();
        GuiTests::ClickAndCheck(ctx,"//##MainMenuBar/Plot/Line",[&]{return f->session->graphs.size()==count+1;});
    });
    add("PL_08_AxesEditorOpens",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield();
        GuiTests::ClickAndCheck(ctx,"//##MainMenuBar/Graph/Axes...",[&] {
            const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
            return f->session->plotEditors[layer].axisDialog.has_value();
        });
    });
    add("PL_09_EmptyAppToolbar",false,[f](ImGuiTestContext* ctx) {
        auto* toolbar=UiWindow("##plotlab-app-toolbar");IM_CHECK(toolbar!=nullptr);
        IM_CHECK(toolbar->Flags&ImGuiWindowFlags_NoTitleBar);
        const auto button=ImHashStr(ICON_FA_TABLE,0,ImHashStr("new_book",0,toolbar->ID));
        ctx->ItemClick(button);ctx->Yield(3);
        IM_CHECK_EQ(f->session->document->project->children(f->session->document->project->root()).size(),1u);
        IM_CHECK(!f->session->sheets.empty());
    });
    add("OWN26_AppToolbar",false,[f](ImGuiTestContext* ctx) {
        // OWN-26: Origin "Standard toolbar" - slim strip on the main frame, not a dock window, usable before any document window is open.
        auto* toolbar=UiWindow("##plotlab-app-toolbar");IM_CHECK(toolbar!=nullptr);
        const auto* main=ImGui::GetMainViewport();
        IM_CHECK(toolbar->Flags&ImGuiWindowFlags_NoTitleBar);IM_CHECK(!toolbar->DockIsActive);
        IM_CHECK(toolbar->Size.y<=ImGui::GetFrameHeight()+8.f);IM_CHECK(toolbar->Size.x>=main->Size.x-2.f);
        const auto icon=[&](const char* action,const char* glyph){return ImHashStr(glyph,0,ImHashStr(action,0,toolbar->ID));};
        for(const auto& [action,glyph]:{std::pair{"new",ICON_FA_FILE},{"new_book",ICON_FA_TABLE},{"new_graph",ICON_FA_CHART_LINE},{"import",ICON_FA_FILE_IMPORT},{"open",ICON_FA_FOLDER_OPEN},{"save",ICON_FA_FLOPPY_DISK}})
            IM_CHECK(ctx->ItemInfo(icon(action,glyph),ImGuiTestOpFlags_NoError).ID!=0);
        auto& p=*f->session->document->project;const auto before=p.children(p.root()).size();
        ctx->ItemClick(icon("new_book",ICON_FA_TABLE));ctx->Yield(3);
        IM_CHECK_EQ(p.children(p.root()).size(),before+1);
        ctx->SetRef(toolbar->ID);ObjectCapture(ctx,"OWN-26-app-toolbar.png");
    });
    add("PL_19_SetValuesCtrlEnter",true,[f](ImGuiTestContext* ctx) {
        ctx->MenuClick("//##MainMenuBar/Column/Set Column Values...");ctx->SetRef("Set Values");ctx->Yield(3);
        FormulaText(ctx,"col(X)*4");
        ctx->KeyPress(ImGuiMod_Ctrl|ImGuiKey_Enter);ctx->Yield(4);
        const auto& col=std::get<pl::Column>(f->session->document->project->object(f->columns[1]).data);
        IM_CHECK(col.formula.has_value());
        IM_CHECK_EQ(col.formula->expression,"col(X)*4");
    });
    add("CODEPAIR-01_WrapSelectionUndo",true,[f](ImGuiTestContext* ctx) {
        // codeedit3 (owner 12-12): typing ( over a selection wraps it in one undo step; an empty caret types only "(".
        const auto expression=[&]{return std::get<pl::Column>(f->session->document->project->object(f->columns[1]).data).formula->expression;};
        ctx->MenuClick("//##MainMenuBar/Column/Set Column Values...");ctx->SetRef("Set Values");ctx->Yield(3);
        FormulaText(ctx,"col(X)*4");ctx->KeyPress(ImGuiMod_Ctrl|ImGuiKey_A);ctx->KeyChars("(");ctx->Yield(2);
        ctx->KeyPress(ImGuiMod_Ctrl|ImGuiKey_Z);ctx->Yield(2);ctx->KeyPress(ImGuiMod_Ctrl|ImGuiKey_Enter);ctx->Yield(4);
        IM_CHECK_EQ(expression(),"col(X)*4");   // one Ctrl+Z took the whole wrap back
        ctx->MenuClick("//##MainMenuBar/Column/Set Column Values...");ctx->SetRef("Set Values");ctx->Yield(3);
        FormulaText(ctx,"col(X)*4");ctx->KeyPress(ImGuiMod_Ctrl|ImGuiKey_A);ctx->KeyChars("(");ctx->Yield(2);
        ObjectCapture(ctx,"CODEPAIR-01-wrapped.png");
        ctx->KeyPress(ImGuiMod_Ctrl|ImGuiKey_Enter);ctx->Yield(4);
        IM_CHECK_EQ(expression(),"(col(X)*4)");
        ctx->MenuClick("//##MainMenuBar/Column/Set Column Values...");ctx->SetRef("Set Values");ctx->Yield(3);
        FormulaText(ctx,"col(X)*4");ctx->KeyPress(ImGuiKey_End);ctx->KeyChars("+(");ctx->KeyChars("1)");ctx->Yield(2);
        ctx->KeyPress(ImGuiMod_Ctrl|ImGuiKey_Enter);ctx->Yield(4);
        IM_CHECK_EQ(expression(),"col(X)*4+(1)");  // no auto-pair on an empty caret
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("PL_23_FloatingWindowAndDockingDrag",true,[f](ImGuiTestContext* ctx) {
        std::string graph,book;
        for(const auto& item:Application::Get().GetEditorLayer().GetWindows()->Windows()) {
            if(item->ImGuiName().find("Graph:")!=std::string::npos)graph=item->ImGuiName();
            if(item->ImGuiName().find("Workbook:")!=std::string::npos)book=item->ImGuiName();
        }
        IM_CHECK(!graph.empty());IM_CHECK(!book.empty());
        ctx->UndockWindow(graph.c_str());ctx->WindowMove(graph.c_str(),{100,100});ctx->Yield();
        IM_CHECK_EQ(ctx->WindowInfo(graph.c_str()).Window->DockId,0u);
        ctx->DockInto(graph.c_str(),book.c_str(),ImGuiDir_Right);ctx->Yield(3);
        IM_CHECK_NE(ctx->WindowInfo(graph.c_str()).Window->DockId,0u);
    });
    add("PL_28_LayoutLockAllowsPlotDetails",true,[f](ImGuiTestContext* ctx) {
        auto windows=Application::Get().GetEditorLayer().GetWindows();
        if(!windows->IsLocked())ctx->MenuClick("//##MainMenuBar/Window/Lock layout");
        IM_CHECK(windows->IsLocked());FocusGraph(ctx,*f);ctx->Yield();
        GuiTests::ClickAndCheck(ctx,"//##MainMenuBar/Graph/Plot Details...",[&] {
            const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
            return f->session->plotEditors[layer].details;
        });
        ctx->MenuClick("//##MainMenuBar/Window/Lock layout");
    });
    add("PL_28_RightClickPlotMenu",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];IM_CHECK(editor.surface.has_value());
        const auto surface=*editor.surface;
        ctx->MouseMoveToPos({(surface.dataMin.x+surface.dataMax.x)*.5f,(surface.dataMin.y+surface.dataMax.y)*.5f});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);
        IM_CHECK(!GImGui->OpenPopupStack.empty());ctx->SetRef(GImGui->OpenPopupStack.back().Window);
        GuiTests::ClickAndCheck(ctx,"Plot Details",[&]{return editor.details;},false);
    });
    add("PL_20_RightClickLegendMenu",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];IM_CHECK(editor.legendRect.has_value());
        const auto r=*editor.legendRect;
        ctx->MouseMoveToPos({r[0]+2,r[1]+2});ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);
        IM_CHECK(!GImGui->OpenPopupStack.empty());ctx->SetRef(GImGui->OpenPopupStack.back().Window);
        GuiTests::ClickAndCheck(ctx,"Legend properties",[&]{return editor.legendDialog;},false);
    });
    add("PL_20_CopyPasteFormatThenLegendOverride",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;FocusGraph(ctx,*f);ctx->Yield(3);
        GuiTests::ClickAndCheck(ctx,"//##MainMenuBar/Edit/Copy Format",[]{return bool(plot::GetFormatClipboard());});
        const auto target=doc.AddGraph(doc.project->root(),f->sheet,f->columns[0],f->columns[1]);
        f->session->selected=target;f->session->RefreshWindows();ctx->Yield(4);
        const auto layer=pl::activeLayer(*doc.project,target);const auto series=doc.project->children(layer).front();
        const auto before=doc.undo->GetUndoDepth();
        GuiTests::ClickAndCheck(ctx,"//##MainMenuBar/Edit/Paste Format/All/All series in active plot",[&]{return doc.undo->GetUndoDepth()>before;});
        ctx->MenuClick("//##MainMenuBar/Graph/Plot Details...");ctx->Yield(2);
        auto& editor=f->session->plotEditors[layer];
        // Select a real series; edits still go through the public Details widgets and command path.
        editor.selected={std::to_string(series)};editor.detailsNode=series;editor.detailsLevel=2;editor.detailsSection=0;ctx->Yield(3);
        auto* details=UiWindow("Plot Details");IM_CHECK(details!=nullptr);
        ctx->SetRef(details);auto main=ctx->WindowInfo("##details-main");IM_CHECK(main.Window!=nullptr);
        ctx->SetRef(main.Window);auto properties=ctx->WindowInfo("##details-properties");IM_CHECK(properties.Window!=nullptr);
        ctx->SetRef(properties.Window);ctx->ItemInputValue(Item(ctx,"###Legend text"),"QA override after paste");
        ctx->Yield(3);
        IM_CHECK_EQ(doc.project->object(series).name,"QA override after paste");
        IM_CHECK(std::get<pl::Plot>(doc.project->object(series).data).legendNameOverridden);
    });

    add("PL_25_FitAcceptParameterBoxOneUndo",true,[f](ImGuiTestContext* ctx) {
        ctx->MenuClick(R"(//##MainMenuBar/Analysis/Fit model \/ scientific analysis...)");ctx->Yield(2);
        auto& doc=*f->session->document;auto& workflow=doc.Workflow();
        const auto before=doc.undo->GetUndoDepth();const auto objects=doc.project->objects().size();
        ctx->ItemClick(Item(ctx,"Recalculate"));
        for(int frame=0;frame<600 && workflow.analysis.Status().stage==AnalysisStage::Running;++frame)ctx->Yield();
        IM_CHECK_EQ(workflow.analysis.Status().stage,AnalysisStage::PreviewReady);
        const auto accept=Item(ctx,"Accept");IM_CHECK_NE(accept,0u);ctx->ItemClick(accept);ctx->Yield(3);
        IM_CHECK_EQ(workflow.analysis.Status().stage,AnalysisStage::Accepted);
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),before+1);
        bool box=false;
        for(const auto& [id,object]:doc.project->objects())if(std::holds_alternative<pl::Graph>(object->data)) {
            ctx->LogInfo("Parameter box snapshot: %s (%llu)",object->name.c_str(),static_cast<unsigned long long>(id));
            for(auto layer:doc.project->children(id))for(auto curve:doc.project->children(layer)) {
                const auto series=doc.project->series(curve);
                ctx->LogInfo("Series %llu: count=%zu x0=%.9g y0=%.9g",static_cast<unsigned long long>(curve),series.data.count,series.data.count?series.data.x[0]:0,series.data.count?series.data.y[0]:0);
            }
            box|=!doc.SnapshotGraph(id)->annotations.empty();
        }
        // Always perform Undo, even if the published parameter box is missing.
        ctx->MenuClick("//##MainMenuBar/Edit/Undo");ctx->Yield();
        IM_CHECK_EQ(doc.project->objects().size(),objects);
        IM_CHECK(box);
    });

    add("PL_28_Menu_import",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/File/Import...)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_export",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/File/Export...)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_export_data",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/File/Export worksheet data...)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_image_map",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/File/Import calibrated image...)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_cut",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Edit/Cut)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_copy",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Edit/Copy)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_paste",true,[f](ImGuiTestContext* ctx) {
        ImGui::SetClipboardText("12\n24\n36\n48");
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Edit/Paste)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_clear",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Edit/Delete)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_explorer",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/View/Project Explorer)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_python_console",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/View/Python Console)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_python_script",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/View/Python Script)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_python_history",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/View/History as Python)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_line",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Plot/Line)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_scatter",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Plot/Scatter)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_line_symbol",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Plot/Line + Symbol)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_column",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Plot/Column)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_chart_9",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Plot/Horizontal bar)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_chart_10",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Plot/Stacked column)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_chart_11",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Plot/100% column)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_chart_12",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Plot/Stacked bar)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_chart_13",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Plot/100% bar)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_chart_14",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Plot/Histogram)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_chart_15",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Plot/Box)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_chart_16",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Plot/Filled area)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_chart_17",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Plot/Waterfall)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_chart_18",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Plot/Error band)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_map",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Plot/Heatmap \/ 3D gallery...)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_templates",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Graph/Graph templates \/ batch...)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_map_settings",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Graph/Map \/ contour settings...)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_layers",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Graph/Layers \/ inset...)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_uncertainty",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Graph/Series \/ errors...)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_analysis",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Analysis/Fit model \/ scientific analysis...)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_global_fit",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Analysis/Global fit (shared \/ local)...)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_extrapolate",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Analysis/Extrapolate (explicit range)...)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_multi_peak",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Analysis/Multi-peak fit...)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_set_none",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Column/Set As.../None)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_set_x",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Column/Set As.../X)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_set_y",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Column/Set As.../Y)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_set_z",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Column/Set As.../Z)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_set_yerr",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Column/Set As.../yErr)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_set_xerr",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Column/Set As.../xErr)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_set_label",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Column/Set As.../Label)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_set_disregard",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Column/Set As.../Disregard)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_values",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Column/Set Column Values...)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_properties",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Column/Properties...)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_add_columns",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Column/Add New Column)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_mask",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Column/Mask)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_unmask",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;doc.SetMasks(f->columns[1],{true,true,true,true});ctx->Yield(2);
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Column/Unmask)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_sort_column",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Column/Sort...)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_fill_sequence",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Column/Fill/Row Numbers)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_fill_random",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Column/Fill/Uniform Random)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_add_sheet",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Worksheet/Add Sheet)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_sort_sheet",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Worksheet/Sort Worksheet...)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_statistics",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Worksheet/Statistics...)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_contents",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Graph/Layer Contents...)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_details",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Graph/Plot Details...)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_axes",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Graph/Axes...)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_legend",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Graph/Legend...)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_new_folder",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        ImGuiWindow* explorer=nullptr;
        for(const auto& hosted:Application::Get().GetEditorLayer().GetWindows()->Windows())
            if(hosted->GetTitle()=="Project Explorer")explorer=ImGui::FindWindowByName(hosted->ImGuiName().c_str());
        IM_CHECK(explorer!=nullptr);ctx->SetRef(explorer);
        const auto label=std::string(ICON_FA_FOLDER " ")+f->session->document->project->object(f->session->document->project->root()).name+"##"+std::to_string(f->session->document->project->root());
        ctx->ItemClick(Item(ctx,label.c_str()),ImGuiMouseButton_Right);ctx->Yield(2);
        IM_CHECK(!GImGui->OpenPopupStack.empty());ctx->SetRef(GImGui->OpenPopupStack.back().Window);
        GuiTests::ClickAndCheck(ctx,"New Folder",[&]{return Effects(*f)!=before;},false);
    });
    add("PL_28_Menu_new_book",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        ImGuiWindow* explorer=nullptr;
        for(const auto& hosted:Application::Get().GetEditorLayer().GetWindows()->Windows())
            if(hosted->GetTitle()=="Project Explorer")explorer=ImGui::FindWindowByName(hosted->ImGuiName().c_str());
        IM_CHECK(explorer!=nullptr);ctx->SetRef(explorer);
        const auto label=std::string(ICON_FA_FOLDER " ")+f->session->document->project->object(f->session->document->project->root()).name+"##"+std::to_string(f->session->document->project->root());
        ctx->ItemClick(Item(ctx,label.c_str()),ImGuiMouseButton_Right);ctx->Yield(2);
        IM_CHECK(!GImGui->OpenPopupStack.empty());ctx->SetRef(GImGui->OpenPopupStack.back().Window);
        GuiTests::ClickAndCheck(ctx,"New Workbook",[&]{return Effects(*f)!=before;},false);
    });
    add("PL_28_Menu_new_graph",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        ImGuiWindow* explorer=nullptr;
        for(const auto& hosted:Application::Get().GetEditorLayer().GetWindows()->Windows())
            if(hosted->GetTitle()=="Project Explorer")explorer=ImGui::FindWindowByName(hosted->ImGuiName().c_str());
        IM_CHECK(explorer!=nullptr);ctx->SetRef(explorer);
        const auto label=std::string(ICON_FA_FOLDER " ")+f->session->document->project->object(f->session->document->project->root()).name+"##"+std::to_string(f->session->document->project->root());
        ctx->ItemClick(Item(ctx,label.c_str()),ImGuiMouseButton_Right);ctx->Yield(2);
        IM_CHECK(!GImGui->OpenPopupStack.empty());ctx->SetRef(GImGui->OpenPopupStack.back().Window);
        GuiTests::ClickAndCheck(ctx,"New Graph...",[&]{return Effects(*f)!=before;},false);
    });
    add("PL_28_Menu_rename",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        ImGuiWindow* explorer=nullptr;
        for(const auto& hosted:Application::Get().GetEditorLayer().GetWindows()->Windows())
            if(hosted->GetTitle()=="Project Explorer")explorer=ImGui::FindWindowByName(hosted->ImGuiName().c_str());
        IM_CHECK(explorer!=nullptr);ctx->SetRef(explorer);
        const auto& project=*f->session->document->project;
        const auto row="##item:"+std::to_string(project.object(f->sheet).parent);
        ctx->ItemClick(Item(ctx,row.c_str()),ImGuiMouseButton_Right);ctx->Yield(2);
        IM_CHECK(!GImGui->OpenPopupStack.empty());ctx->SetRef(GImGui->OpenPopupStack.back().Window);
        GuiTests::ClickAndCheck(ctx,"Rename",[&]{return Effects(*f)!=before;},false);
    });
    add("PL_28_Menu_delete_object",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        ImGuiWindow* explorer=nullptr;
        for(const auto& hosted:Application::Get().GetEditorLayer().GetWindows()->Windows())
            if(hosted->GetTitle()=="Project Explorer")explorer=ImGui::FindWindowByName(hosted->ImGuiName().c_str());
        IM_CHECK(explorer!=nullptr);ctx->SetRef(explorer);
        const auto& project=*f->session->document->project;
        const auto row="##item:"+std::to_string(project.object(f->sheet).parent);
        ctx->ItemClick(Item(ctx,row.c_str()),ImGuiMouseButton_Right);ctx->Yield(2);
        IM_CHECK(!GImGui->OpenPopupStack.empty());ctx->SetRef(GImGui->OpenPopupStack.back().Window);
        GuiTests::ClickAndCheck(ctx,"Delete...",[&]{return Effects(*f)!=before;},false);
    });
    add("PL_28_Menu_help",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Help/PlotLab Help)",[&]{return Effects(*f)!=before;});
    });
    add("PL_28_Menu_about",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Help/About PlotLab)",[&]{return Effects(*f)!=before;});
        ctx->SetRef("About Semiconductor Studio");
        GuiTests::ClickAndCheck(ctx,"Close",[]{return UiWindow("About Semiconductor Studio")==nullptr;},false);
    });

    add("PL_07_SixteenFilesImportWithMetadata",false,[f](ImGuiTestContext* ctx) {
        pl::MetadataRule temperature;temperature.id="filename.T";temperature.field="temperature";temperature.units="K";temperature.token=1;temperature.prefix="T";temperature.suffix="K";temperature.numeric=true;
        f->session->document->importUi.recipe.variables={temperature};
        std::filesystem::create_directories("import-fixture");std::vector<Path> paths;
        for(int i=0;i<16;++i) {
            const auto path=std::filesystem::absolute("import-fixture/HZB_T"+std::to_string(300+i)+"K.csv");
            std::ofstream(path)<<"X,Y\n1,2\n2,4\n3,6\n";paths.push_back(Path::FromResolved(path));
        }
        GuiTests::SetFileDialogAnswers(std::move(paths));ctx->MenuClick("//##MainMenuBar/File/Import...");ctx->Yield(20);
        auto& doc=*f->session->document;ctx->Yield(30);doc.WaitImport();ctx->Yield(3);
        ctx->ItemClick(Item(ctx,"###import.tab.columns"));ctx->Yield(3);ctx->ItemClick(Item(ctx,"Use displayed column names / roles"));
        ctx->Yield(30);doc.WaitImport();ctx->Yield(3);
        const auto accept=Item(ctx,"Import selected files");IM_CHECK_NE(accept,0u);ctx->ItemClick(accept);ctx->Yield(2);doc.WaitImport();ctx->Yield(3);
        int sheets=0,withTemperature=0;
        for(const auto& [id,object]:doc.project->objects())if(const auto* sheet=std::get_if<pl::Worksheet>(&object->data)) {
            ++sheets;for(const auto& field:(sheet->importLinks.empty()?object->tags:sheet->importLinks.front().metadata))if(field.name=="temperature" && field.value)++withTemperature;
        }
        IM_CHECK_EQ(sheets,16);IM_CHECK_EQ(withTemperature,16);
    });
    add("IMP-01",false,[f](ImGuiTestContext* ctx) {
        const auto folder=std::filesystem::path(std::getenv("SST_JFM_GUI_HZB")?std::getenv("SST_JFM_GUI_HZB"):"D:/SJCM/01_SemiconductorStudio/tools/ui-test/testdata/jfm/HZB");
        std::vector<Path> paths;for(const auto& entry:std::filesystem::directory_iterator(folder))if(entry.path().extension()==".dat")paths.emplace_back(entry.path());
        GuiTests::SetFileDialogAnswers(std::move(paths));ctx->MenuClick("//##MainMenuBar/File/Import...");ctx->Yield(20);
        Choose(ctx,Item(ctx,"###Preset"),"HZB IV(T) [built-in; raw Unknown units]");ctx->Yield(30);
        auto& doc=*f->session->document;auto preview=doc.WaitImport();ctx->Yield(3);
        IM_CHECK_EQ(doc.project->objects().size(),1u);IM_CHECK_EQ(preview->items.size(),16u);
        for(const auto& item:preview->items){IM_CHECK(item.plan && item.plan->ready());IM_CHECK_EQ(item.plan->parsedPreview.metadata.size(),3u);}
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("IMP-02",false,[f](ImGuiTestContext* ctx) {
        const auto folder=std::filesystem::path(std::getenv("SST_JFM_GUI_HZB")?std::getenv("SST_JFM_GUI_HZB"):"D:/SJCM/01_SemiconductorStudio/tools/ui-test/testdata/jfm/HZB");
        f->session->document->importUi.recipe=pl::hzbImportRecipe();
        GuiTests::SetFileDialogAnswers({Path(folder/"ivd_HZB25_T181_L0.dat")});ctx->MenuClick("//##MainMenuBar/File/Import...");ctx->Yield(30);
        auto& doc=*f->session->document;doc.WaitImport();ctx->Yield(3);ctx->ItemClick(Item(ctx,"Validate All"));ctx->Yield(3);doc.WaitImport();ctx->Yield(3);
        ctx->ItemClick(Item(ctx,"Import selected files"));ctx->Yield(3);auto result=doc.WaitImport();ctx->Yield(3);
        IM_CHECK_EQ(result->items.size(),1u);IM_CHECK_NE(result->items[0].worksheet,0u);IM_CHECK_EQ(doc.undo->GetUndoDepth(),1u);
        IM_CHECK(doc.undo->Undo());IM_CHECK_EQ(doc.project->objects().size(),1u);IM_CHECK(doc.undo->Redo());
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("IMP-03",false,[f](ImGuiTestContext* ctx) {
        const auto folder=std::filesystem::path(std::getenv("SST_JFM_GUI_HZB")?std::getenv("SST_JFM_GUI_HZB"):"D:/SJCM/01_SemiconductorStudio/tools/ui-test/testdata/jfm/HZB");
        f->session->document->importUi.recipe=pl::hzbImportRecipe();
        FilesDroppedEvent drop({Path(folder)});WorkspaceLayer layer(f->session,false);layer.OnEvent(drop);ctx->Yield(30);
        auto preview=f->session->document->WaitImport();ctx->Yield(3);IM_CHECK_EQ(preview->items.size(),16u);IM_CHECK_EQ(f->session->document->project->objects().size(),1u);
        ctx->ItemClick(Item(ctx,"###import.tab.variables"));ctx->Yield(3);
        const auto rule=Item(ctx,"rule");IM_CHECK_NE(rule,0u);ctx->ItemClick(rule);ctx->Yield(3);
        const auto confirm=Item(ctx,"###Confirm matching candidates");IM_CHECK_NE(confirm,0u);ctx->ItemClick(confirm);ctx->Yield(30);
        auto updated=f->session->document->WaitImport();ctx->Yield(3);
        IM_CHECK_EQ(updated->items.front().plan->parsedPreview.metadata.front().status,pl::MetadataStatus::Confirmed);
        IM_CHECK_EQ(f->session->document->project->objects().size(),1u);
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("IMP-04",false,[f](ImGuiTestContext* ctx) {
        const auto folder=std::filesystem::path(std::getenv("SST_JFM_GUI_HZB")?std::getenv("SST_JFM_GUI_HZB"):"D:/SJCM/01_SemiconductorStudio/tools/ui-test/testdata/jfm/HZB");
        f->session->document->importUi.focused=15;
        GuiTests::SetFileDialogAnswers({Path(folder/"ivd_HZB25_T181_L0.dat")});ctx->MenuClick("//##MainMenuBar/File/Open...");ctx->Yield(30);
        IM_CHECK(f->session->importPanel!=nullptr);IM_CHECK_EQ(f->session->document->importUi.focused,0);IM_CHECK_EQ(f->session->document->project->objects().size(),1u);
    });
    add("IMP-05",false,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto recipe=pl::hzbImportRecipe();recipe.preambleLines=1;
        auto header=recipe.variables[1];header.source=pl::MetadataSource::HeaderKey;header.id="header.T";header.key="T";header.prefix="";header.token=0;recipe.variables.push_back(header);doc.importUi.recipe=recipe;
        const auto source=std::filesystem::absolute("import-conflict/ivd_HZB25_T181_L0.dat");std::filesystem::create_directories(source.parent_path());
        {std::ofstream out(source,std::ios::binary);out<<"\xef\xbb\xbfT=190\n1\t2\t3\n2\t3\t4\n";}
        GuiTests::SetFileDialogAnswers({Path(source)});ctx->MenuClick("//##MainMenuBar/File/Import...");ctx->Yield(30);
        auto conflict=doc.WaitImport();ctx->Yield(3);IM_CHECK(!conflict->items.front().plan->ready());
        IM_CHECK_EQ(conflict->items.front().plan->parsedPreview.metadata[1].candidates.size(),2u);
        IM_CHECK_GE(WorkspaceTestAccess::ImportErrors(*f->session->importPanel,ImportPanel::Variables),1);ctx->ItemClick(Item(ctx,"###import.tab.variables"));ctx->Yield(3);
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"IMP-05-conflict.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
        const auto candidate=Item(ctx,"Use candidate");IM_CHECK_NE(candidate,0u);ctx->ItemClick(candidate);ctx->Yield(30);
        auto resolved=doc.WaitImport();ctx->Yield(3);IM_CHECK(resolved->items.front().plan->ready());
        const auto& temperature=resolved->items.front().plan->table->metadata[1];IM_CHECK_EQ(temperature.status,pl::MetadataStatus::Confirmed);IM_CHECK_EQ(std::get<double>(*temperature.value),181.);
        IM_CHECK(!temperature.resolution.empty());IM_CHECK_EQ(doc.project->objects().size(),1u);IM_CHECK_EQ(doc.undo->GetUndoDepth(),0u);IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("IMP-43",false,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto source=std::filesystem::absolute("imp43.csv");
        {std::ofstream out(source);out<<"X,Y\n[V],[A]\n1,2\n3,4\n";}
        pl::ImportRecipe recipe;recipe.mapping={{"X","X","V",pl::Role::X},{"Y","Y","A",pl::Role::Y}};
        ImportRequest request;request.paths={source};request.recipe=recipe;request.validate=true;
        doc.ImportCommand(request);doc.CommitImport(doc.WaitImport());const auto sheet=doc.WaitImport()->items[0].worksheet;
        f->session->selected=sheet;f->session->RefreshWindows();ctx->Yield(5);const auto depth=doc.undo->GetUndoDepth();
        GuiTests::ExecuteShortcut(ctx,Application::Get(),"Ctrl+Alt+4","plotlab.ui.reimport");ctx->Yield(30);auto preview=doc.WaitImport();ctx->Yield(3);
        IM_CHECK(preview->items[0].diff && preview->items[0].diff->unchanged);
        auto* dialog=ImGui::FindWindowByName("Import Measurements");IM_CHECK(dialog!=nullptr);if(!dialog)return;
        ctx->SetRef(dialog->ID);ctx->WindowFocus(dialog->ID);ctx->KeyPress(ImGuiKey_F5);ctx->Yield(30);doc.WaitImport();ctx->Yield(3);
        ctx->KeyPress(ImGuiMod_Ctrl|ImGuiKey_Enter);ctx->Yield(3);doc.WaitImport();ctx->Yield(3);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth);
        ctx->KeyPress(ImGuiKey_Escape);ctx->Yield(3);IM_CHECK(!doc.importUi.open);IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("IMP-06",false,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto source=std::filesystem::absolute("plimp2-refresh.csv");
        {std::ofstream out(source);out<<"X,Y\n[V],[A]\n1,2\n3,4\n";}
        pl::ImportRecipe recipe;recipe.mapping={{"X","X","V",pl::Role::X},{"Y","Y","A",pl::Role::Y}};doc.importUi.recipe=recipe;
        ImportRequest request;request.paths={source};request.recipe=recipe;request.validate=true;doc.ImportCommand(request);doc.CommitImport(doc.WaitImport());auto imported=doc.WaitImport();const auto sheet=imported->items[0].worksheet;const auto columns=doc.project->children(sheet);const auto depth=doc.undo->GetUndoDepth();
        {std::ofstream out(source);out<<"X,Y\n[V],[A]\n1,20\n3,40\n";}
        f->session->importPanel=CreateRef<ImportPanel>(*f->session);f->session->importPanel->Open({source});ctx->Yield(30);doc.WaitImport();ctx->Yield(3);
        const auto label=doc.project->object(sheet).name+" / plimp2-refresh.csv (rows 1-2)";Choose(ctx,Item(ctx,"###Re-import source"),label.c_str());ctx->Yield(30);auto diff=doc.WaitImport();ctx->Yield(3);
        IM_CHECK(diff->items[0].diff.has_value());IM_CHECK_EQ(diff->items[0].diff->changedCells,2u);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth);
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"IMP-06-diff.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
        ctx->ItemClick(Item(ctx,"Apply"));ctx->Yield(3);auto result=doc.WaitImport();ctx->Yield(3);IM_CHECK(result->items[0].diagnostics.empty());IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);IM_CHECK(doc.project->children(sheet)==columns);
        ctx->ItemClick(Item(ctx,"Refresh Preview"));ctx->Yield(30);diff=doc.WaitImport();ctx->Yield(3);IM_CHECK(diff->items[0].diff->unchanged);
        ctx->ItemClick(Item(ctx,"Apply"));ctx->Yield(3);doc.WaitImport();ctx->Yield(3);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("IMP-07",false,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto source=std::filesystem::absolute("plimp2-schema.csv");
        {std::ofstream out(source);out<<"X,Y\n[V],[A]\n1,2\n3,4\n";}
        pl::ImportRecipe recipe;recipe.mapping={{"X","X","V",pl::Role::X},{"Y","Y","A",pl::Role::Y}};doc.importUi.recipe=recipe;ImportRequest request;request.recipe=recipe;request.paths={source};request.validate=true;doc.ImportCommand(request);doc.CommitImport(doc.WaitImport());auto sheet=doc.WaitImport()->items[0].worksheet;
        {std::ofstream out(source);out<<"X,Y,Z\n[V],[A],[A]\n1,2,7\n3,4,8\n";}
        f->session->importPanel=CreateRef<ImportPanel>(*f->session);f->session->importPanel->Open({source});ctx->Yield(30);doc.WaitImport();ctx->Yield(3);
        const auto label=doc.project->object(sheet).name+" / plimp2-schema.csv (rows 1-2)";Choose(ctx,Item(ctx,"###Re-import source"),label.c_str());ctx->Yield(30);auto diff=doc.WaitImport();ctx->Yield(3);IM_CHECK(diff->items[0].diff->schemaChanged);IM_CHECK(!diff->items[0].diff->canApply);
        ctx->ItemClick(Item(ctx,"Import as New"));ctx->Yield(3);auto result=doc.WaitImport();ctx->Yield(3);IM_CHECK_NE(result->items[0].worksheet,sheet);IM_CHECK_EQ(doc.project->children(sheet).size(),2u);IM_CHECK_EQ(doc.project->children(result->items[0].worksheet).size(),3u);
    });
    add("IMP-08",false,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto folder=std::filesystem::path(std::getenv("SST_JFM_GUI_HZB")?std::getenv("SST_JFM_GUI_HZB"):"D:/SJCM/01_SemiconductorStudio/tools/ui-test/testdata/jfm/HZB");doc.importUi.recipe=pl::hzbImportRecipe();
        f->session->importPanel=CreateRef<ImportPanel>(*f->session);f->session->importPanel->Open({folder});ctx->Yield(30);doc.WaitImport();ctx->Yield(3);
        ctx->ItemClick(Item(ctx,"###import.tab.target"));ctx->Yield(3);Choose(ctx,Item(ctx,"###Destination"),"One sheet - Append Columns");ctx->Yield(30);doc.WaitImport();ctx->Yield(3);ctx->ItemClick(Item(ctx,"Validate All"));ctx->Yield(3);auto preview=doc.WaitImport();ctx->Yield(3);IM_CHECK(preview->validated);IM_CHECK_EQ(preview->items.size(),16u);IM_CHECK_EQ(preview->items[0].diff->columnCount,48u);
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"IMP-08-preview.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
        ctx->ItemClick(Item(ctx,"Import selected files"));ctx->Yield(3);auto result=doc.WaitImport();ctx->Yield(3);auto sheet=result->items[0].worksheet;IM_CHECK_NE(sheet,0u);const auto columns=doc.project->children(sheet);IM_CHECK_EQ(columns.size(),48u);IM_CHECK_EQ(std::get<pl::Worksheet>(doc.project->object(sheet).data).importLinks.size(),16u);
        for(std::size_t n=0;n<16;++n)for(std::size_t c=0;c<3;++c)IM_CHECK(std::get<pl::Column>(doc.project->object(columns[n*3+c]).data).values()==preview->items[n].plan->table->columns[c].values());
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),1u);IM_CHECK(doc.undo->Undo());IM_CHECK_EQ(doc.project->objects().size(),1u);IM_CHECK(doc.undo->Redo());
        ctx->ItemClick(Item(ctx,"Cancel"));f->session->selected=sheet;f->session->RefreshWindows();ctx->Yield(4);IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("IMP-09",false,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto a=std::filesystem::absolute("plimp2-row-a.csv"),b=std::filesystem::absolute("plimp2-row-b.csv");
        {std::ofstream out(a);out<<"X,Y\n[V],[A]\n1,2\n3,4\n";}{std::ofstream out(b);out<<"X,Y\n[V],[A]\n1,7\n0,8\n";}
        pl::ImportRecipe recipe;recipe.mapping={{"X","X","V",pl::Role::X},{"Y","Y","A",pl::Role::Y}};doc.importUi.recipe=recipe;ImportRequest request;request.paths={a};request.recipe=recipe;request.validate=true;doc.ImportCommand(request);doc.CommitImport(doc.WaitImport());auto sheet=doc.WaitImport()->items[0].worksheet;
        f->session->importPanel=CreateRef<ImportPanel>(*f->session);f->session->importPanel->Open({b});ctx->Yield(30);doc.WaitImport();ctx->Yield(3);ctx->ItemClick(Item(ctx,"###import.tab.target"));ctx->Yield(3);Choose(ctx,Item(ctx,"###Destination"),"One sheet - Append Rows");ctx->Yield(30);doc.WaitImport();ctx->Yield(3);
        const auto target=doc.project->object(doc.project->object(sheet).parent).name+" / "+doc.project->object(sheet).name;Choose(ctx,Item(ctx,"###Target worksheet"),target.c_str());ctx->Yield(30);doc.WaitImport();ctx->Yield(3);ctx->ItemClick(Item(ctx,"Validate All"));ctx->Yield(3);auto preview=doc.WaitImport();ctx->Yield(3);IM_CHECK(preview->validated);IM_CHECK_EQ(preview->items[0].diff->firstRow,2u);
        ctx->ItemClick(Item(ctx,"Import selected files"));ctx->Yield(3);auto result=doc.WaitImport();ctx->Yield(3);IM_CHECK_EQ(result->items[0].worksheet,sheet);auto columns=doc.project->children(sheet);IM_CHECK((std::get<std::vector<double>>(std::get<pl::Column>(doc.project->object(columns[0]).data).values())==std::vector<double>{1,3,1,0}));IM_CHECK_EQ(doc.undo->GetUndoDepth(),2u);
    });
    add("IMP-10",false,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto a=std::filesystem::absolute("plimp2-old.csv"),b=std::filesystem::absolute("plimp2-located.csv");
        for(const auto& path:{a,b}){std::ofstream out(path);out<<"X,Y\n[V],[A]\n1,2\n3,4\n";}
        pl::ImportRecipe recipe;recipe.mapping={{"X","X","V",pl::Role::X},{"Y","Y","A",pl::Role::Y}};doc.importUi.recipe=recipe;ImportRequest request;request.paths={a};request.recipe=recipe;request.validate=true;doc.ImportCommand(request);doc.CommitImport(doc.WaitImport());auto sheet=doc.WaitImport()->items[0].worksheet;
        f->session->Show(sheet);ctx->MenuClick("//##MainMenuBar/File/Re-import...");ctx->Yield(30);doc.WaitImport();ctx->Yield(3);
        IM_CHECK_EQ(doc.importUi.tab,ImportPanel::Target);ctx->ItemClick(Item(ctx,"###import.tab.source"));ctx->Yield(3);
        std::filesystem::remove(a);GuiTests::SetFileDialogAnswers({Path(b)});ctx->ItemClick(Item(ctx,"Relink Source..."));ctx->Yield(30);auto preview=doc.WaitImport();ctx->Yield(3);IM_CHECK(preview->validated);IM_CHECK(preview->items[0].diff->unchanged);const auto& links=std::get<pl::Worksheet>(doc.project->object(sheet).data).importLinks;IM_CHECK(std::filesystem::u8path(links[0].path)==b);IM_CHECK_EQ(doc.undo->GetUndoDepth(),2u);IM_CHECK(doc.undo->Undo());IM_CHECK(std::filesystem::u8path(std::get<pl::Worksheet>(doc.project->object(sheet).data).importLinks[0].path)==a);
    });
    add("IMP-11",false,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto source=std::filesystem::absolute("plimp2-local.csv");{std::ofstream out(source);out<<"X,Y\n[V],[A]\n1,2\n3,4\n";}
        pl::ImportRecipe recipe;recipe.mapping={{"X","X","V",pl::Role::X},{"Y","Y","A",pl::Role::Y}};doc.importUi.recipe=recipe;ImportRequest request;request.paths={source};request.recipe=recipe;request.validate=true;doc.ImportCommand(request);doc.CommitImport(doc.WaitImport());auto sheet=doc.WaitImport()->items[0].worksheet;auto columns=doc.project->children(sheet);doc.Execute(doc.project->setCells(columns[1],0,std::vector<double>{9}));
        {std::ofstream out(source);out<<"X,Y\n[V],[A]\n1,20\n3,40\n";}
        f->session->importPanel=CreateRef<ImportPanel>(*f->session);f->session->importPanel->Open({source});ctx->Yield(30);doc.WaitImport();ctx->Yield(3);const auto label=doc.project->object(sheet).name+" / plimp2-local.csv (rows 1-2)";Choose(ctx,Item(ctx,"###Re-import source"),label.c_str());ctx->Yield(30);auto preview=doc.WaitImport();ctx->Yield(3);IM_CHECK(preview->items[0].diff->localEdits);const auto depth=doc.undo->GetUndoDepth();
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"IMP-11-local.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
        ctx->ItemClick(Item(ctx,"###Replace imported data after review"));ctx->ItemClick(Item(ctx,"Apply"));ctx->Yield(3);auto result=doc.WaitImport();ctx->Yield(3);IM_CHECK(result->items[0].diagnostics.empty());IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        {std::ofstream out(source);out<<"X,Y\n[V],[A]\n10,20\n30,40\n";}ctx->ItemClick(Item(ctx,"Refresh Preview"));ctx->Yield(30);preview=doc.WaitImport();ctx->Yield(3);IM_CHECK(preview->items[0].diff->gridChanged);ctx->ItemClick(Item(ctx,"###Accept grid invalidation"));ctx->ItemClick(Item(ctx,"Apply"));ctx->Yield(3);result=doc.WaitImport();ctx->Yield(3);IM_CHECK(result->items[0].diagnostics.empty());IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+2);
    });
    add("IMPTAB_01_Navigation",false,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto source=std::filesystem::absolute("imptab01.csv");
        {std::ofstream out(source);out<<"X,Y\n[V],[A]\n1,2\n3,4\n";}
        doc.importUi.recipe.mapping={{"X","X","V",pl::Role::X},{"Y","Y","A",pl::Role::Y}};
        f->session->importPanel=CreateRef<ImportPanel>(*f->session);f->session->importPanel->Open({source});ctx->Yield(30);const auto job=doc.WaitImport();ctx->Yield(3);
        auto& panel=*f->session->importPanel;const auto shown=WorkspaceTestAccess::ImportShown(panel);const auto generation=WorkspaceTestAccess::ImportGeneration(panel);
        IM_CHECK(shown!=nullptr);IM_CHECK_EQ(doc.importUi.tab,static_cast<int>(ImportPanel::Source));
        const char* tabs[]={"###import.tab.source","###import.tab.format","###import.tab.columns","###import.tab.variables","###import.tab.target"};
        for(int t:{2,4,1,3,0,4}){const auto id=Item(ctx,tabs[t]);IM_CHECK_NE(id,0u);ctx->ItemClick(id);ctx->Yield(10);IM_CHECK_EQ(doc.importUi.tab,t);IM_CHECK_EQ(WorkspaceTestAccess::ImportTab(panel),t);}
        // Switching tabs runs nothing: same job result, generation and shown preview.
        IM_CHECK(doc.PollImport()==job);IM_CHECK_EQ(WorkspaceTestAccess::ImportGeneration(panel),generation);IM_CHECK(WorkspaceTestAccess::ImportShown(panel)==shown);IM_CHECK(!WorkspaceTestAccess::ImportStale(panel));
        const auto sidecar=std::filesystem::absolute("imptab01.imports.json");SaveImportPresets(sidecar,{},&doc.importUi);ImportUiState restored;LoadImportPresets(sidecar,&restored);IM_CHECK_EQ(restored.tab,static_cast<int>(ImportPanel::Target));
        f->session->importPanel=CreateRef<ImportPanel>(*f->session);ctx->Yield(10);IM_CHECK_EQ(WorkspaceTestAccess::ImportTab(*f->session->importPanel),static_cast<int>(ImportPanel::Target));
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("IMPTAB_02_ErrorBadge",false,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto source=std::filesystem::absolute("imptab02.csv");
        {std::ofstream out(source);out<<"X,Y\n[V],[A]\n1,2\n3,4\n";}
        doc.importUi.recipe.mapping={{"X","X","V",pl::Role::X},{"Z","Z","A",pl::Role::Y}};
        f->session->importPanel=CreateRef<ImportPanel>(*f->session);f->session->importPanel->Open({source});ctx->Yield(30);const auto preview=doc.WaitImport();ctx->Yield(3);
        auto& panel=*f->session->importPanel;IM_CHECK(!preview->items[0].plan->ready());
        // A missing mapped column is raised during PreParse but belongs to Columns, not Format.
        IM_CHECK_EQ(WorkspaceTestAccess::ImportErrors(panel,ImportPanel::Columns),1);IM_CHECK_EQ(WorkspaceTestAccess::ImportErrors(panel,ImportPanel::Format),0);IM_CHECK_EQ(doc.importUi.tab,static_cast<int>(ImportPanel::Source));
        const auto diagnostic=Item(ctx,"###import.diag.0");IM_CHECK_NE(diagnostic,0u);ctx->ItemClick(diagnostic);ctx->Yield(5);
        IM_CHECK_EQ(doc.importUi.tab,static_cast<int>(ImportPanel::Columns));IM_CHECK_EQ(WorkspaceTestAccess::ImportTab(panel),static_cast<int>(ImportPanel::Columns));IM_CHECK(doc.PollImport()==preview);
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("IMPTAB_03_FolderSelection",false,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto folder=std::filesystem::absolute("imptab03");std::filesystem::remove_all(folder);std::filesystem::create_directories(folder);
        {std::ofstream out(folder/"a.csv");out<<"X,Y\n[V],[A]\n1,2\n3,4\n";}{std::ofstream out(folder/"b.csv");out<<"P,Q\n[s],[K]\n1,2\n3,4\n";}
        doc.importUi.recipe={};
        f->session->importPanel=CreateRef<ImportPanel>(*f->session);f->session->importPanel->Open({folder});ctx->Yield(30);const auto preview=doc.WaitImport();ctx->Yield(3);
        IM_CHECK_EQ(preview->items.size(),2u);
        std::size_t b=0;while(b<preview->items.size() && std::filesystem::u8path(preview->items[b].plan->path).filename()!="b.csv")++b;IM_CHECK_LT(b,2u);
        const auto file=Item(ctx,("###import.folder."+std::to_string(b)).c_str());IM_CHECK_NE(file,0u);ctx->ItemClick(file);ctx->Yield(3);IM_CHECK_EQ(doc.importUi.folderFile,static_cast<int>(b));
        ctx->ItemClick(Item(ctx,"###import.tab.columns"));ctx->Yield(5);
        // The mapping comes from the viewed file (b.csv), not from the first file of the batch.
        const auto use=Item(ctx,"Use displayed column names / roles");IM_CHECK_NE(use,0u);ctx->ItemClick(use);ctx->Yield(3);
        const auto& mapping=doc.importUi.recipe.mapping;IM_CHECK_EQ(mapping.size(),2u);IM_CHECK(!mapping.empty() && mapping[0].sourceName=="P");
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("IMPTAB_04_StageScript",false,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto source=std::filesystem::absolute("imptab04.csv");
        {std::ofstream out(source);out<<"X,Y\n[V],[A]\n1,2\n3,4\n";}
        pl::ImportRecipe recipe;recipe.mapping={{"X","X","V",pl::Role::X},{"Y","Y","A",pl::Role::Y}};doc.importUi.recipe=recipe;
        f->session->importPanel=CreateRef<ImportPanel>(*f->session);f->session->importPanel->Open({source});ctx->Yield(30);const auto preview=doc.WaitImport();ctx->Yield(3);
        auto& panel=*f->session->importPanel;const auto shown=WorkspaceTestAccess::ImportShown(panel);IM_CHECK(shown!=nullptr && preview->items[0].plan->ready());
        ctx->ItemClick(Item(ctx,"###import.tab.columns"));ctx->Yield(3);ctx->ItemClick(Item(ctx,"###import.script.header.column"));ctx->Yield(3);
        const auto generation=WorkspaceTestAccess::ImportGeneration(panel);
        const auto editor=Item(ctx,"###Python source");IM_CHECK_NE(editor,0u);ctx->ItemClick(editor,0,ImGuiTestOpFlags_NoCheckHoveredId);ctx->KeyCharsAppend("return column");   // shared CodeEditor: a child window, no hovered itemctx->Yield(30);
        // Typing a script marks the preview stale, keeps the last good preview and starts no job.
        IM_CHECK(doc.PollImport()==preview);IM_CHECK_NE(WorkspaceTestAccess::ImportGeneration(panel),generation);IM_CHECK(WorkspaceTestAccess::ImportStale(panel));IM_CHECK(WorkspaceTestAccess::ImportShown(panel)==shown);
        IM_CHECK(doc.importUi.recipe.hooks[static_cast<unsigned>(pl::ImportStage::Column)].source=="return column");
        // A late result of the superseded generation is rejected.
        ImportRequest old;old.paths={source};old.recipe=recipe;old.generation=generation;doc.ImportCommand(old);doc.WaitImport();ctx->Yield(5);
        IM_CHECK(WorkspaceTestAccess::ImportShown(panel)==shown);IM_CHECK(WorkspaceTestAccess::ImportStale(panel));
        // Run preview runs the edited recipe; the untrusted hook is reported on Columns.
        const auto run=Item(ctx,"###import.script.run.column");IM_CHECK_NE(run,0u);ctx->ItemClick(run);ctx->Yield(30);const auto result=doc.WaitImport();ctx->Yield(3);
        IM_CHECK(result!=preview);IM_CHECK(WorkspaceTestAccess::ImportShown(panel)==result.get());IM_CHECK(!WorkspaceTestAccess::ImportStale(panel));
        IM_CHECK(!result->items[0].plan->diagnostics.empty() && result->items[0].plan->diagnostics.front().code==pl::ImportError::Trust);IM_CHECK_GE(WorkspaceTestAccess::ImportErrors(panel,ImportPanel::Columns),1);
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("IMPTAB_05_PythonImporter",false,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto source=std::filesystem::absolute("imptab05.dat");
        {std::ofstream out(source,std::ios::binary);out<<"Area\t47.5\tmm^2\tName\tCell_9\t\r\nU\tC\r\nV\tF\r\n-2.0\t4.9e-8\r\n-1.95\t4.9e-8\r\n";}
        // Python importer: returns columns as NumPy arrays and header values as Variables; runs as an import job.
        const std::string good="def import_file(path, options):\n"
            " return dict(columns=[dict(name='U', units='V', role=1, numeric=True, values=[-2.0, -1.95]), dict(name='C', units='F', role=2, numeric=True, values=[4.9e-8, 4.9e-8])],"
            " source={'decimal': '.'}, metadata=[dict(name='Area', value=47.5, units='mm^2')])\n";
        pl::ImportRecipe recipe;recipe.options.extra["parser"]="python";recipe.options.extra["parser.source"]=good;
        doc.TrustImportRecipe(recipe);doc.importUi.recipe=recipe;
        f->session->importPanel=CreateRef<ImportPanel>(*f->session);f->session->importPanel->Open({source});ctx->Yield(30);
        const auto preview=doc.WaitImport();ctx->Yield(3);
        auto& panel=*f->session->importPanel;const auto shown=WorkspaceTestAccess::ImportShown(panel);
        IM_CHECK(shown!=nullptr && preview->items[0].plan->ready());
        IM_CHECK(preview->items[0].plan->table->names==(std::vector<std::string>{"U","C"}));
        IM_CHECK(!preview->items[0].plan->table->metadata.empty() && preview->items[0].plan->table->metadata.front().name=="Area");
        ctx->ItemClick(Item(ctx,"###import.tab.format"));ctx->Yield(3);
        IM_CHECK_NE(Item(ctx,"###import.parser.run"),0u);
        // A raising importer is reported on Format (its tab badge), never on Source.
        pl::ImportRecipe broken=recipe;broken.options.extra["parser.source"]="def import_file(path, options):\n raise RuntimeError('broken importer')\n";
        doc.TrustImportRecipe(broken);doc.importUi.recipe=broken;
        f->session->importPanel=CreateRef<ImportPanel>(*f->session);f->session->importPanel->Open({source});ctx->Yield(30);
        const auto failed=doc.WaitImport();ctx->Yield(3);
        auto& second=*f->session->importPanel;
        IM_CHECK(failed && !failed->items[0].plan->ready());
        IM_CHECK(failed->items[0].plan->diagnostics.front().code==pl::ImportError::Hook);
        IM_CHECK_GE(WorkspaceTestAccess::ImportErrors(second,ImportPanel::Format),1);
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("PL_04_FilterKeepsSourceValues",true,[f](ImGuiTestContext* ctx) {
        const auto before=Values(*f,0);ctx->MenuClick("//##MainMenuBar/Worksheet/Sort Worksheet...");
        // Use the rendered controls to switch Sort to Filter and choose the range.
        const auto action=Item(ctx,"###Operation");IM_CHECK_NE(action,0u);Choose(ctx,action,"Filter");
        ctx->ItemInputValue(Item(ctx,"###Minimum (column units)"),2.f);
        ctx->ItemInputValue(Item(ctx,"###Maximum (column units)"),3.f);
        ctx->ItemClick(Item(ctx,"Apply operation"));
        for(int frame=0;frame<600 && f->session->document->DataStatus().state==DataState::Running;++frame)ctx->Yield();
        IM_CHECK_EQ(f->session->document->DataStatus().state,DataState::Completed);
        IM_CHECK(Values(*f,0)==before);
        IM_CHECK(!f->session->document->project->rowVisible(f->sheet,0));
        IM_CHECK(f->session->document->project->rowVisible(f->sheet,1));
    });
    add("PL_13_CrashDumpAndPreviousLogSurvive",false,[](ImGuiTestContext* ctx) {
        const auto root=std::filesystem::absolute("pl13-diagnostics");
        std::filesystem::create_directories(root);
        std::ofstream(root/"application.log")<<"previous PlotLab session";
        RotateApplicationLog(Path::FromResolved(root));
        std::ifstream previous(root/"application.prev.log");
        const std::string text{std::istreambuf_iterator<char>(previous),{}};
        IM_CHECK_EQ(text,"previous PlotLab session");
        const auto* old=std::getenv("SST_DIAGNOSTICS_ROOT");
        struct RestoreRoot {std::string value;~RestoreRoot(){_putenv_s("SST_DIAGNOSTICS_ROOT",value.c_str());}} restore{old?old:""};
        _putenv_s("SST_DIAGNOSTICS_ROOT",Path::FromResolved(root).Utf8().c_str());
        Platform::ProcessRunOptions options;
        const auto* configured=std::getenv("PLOTLAB_EXE");
        const auto executable=Platform::CurrentExecutablePath();IM_CHECK(executable.HasValue());
        options.executable=configured?Path::FromResolved(std::filesystem::path(configured)):executable.Value();
        options.arguments={"--crash-probe"};options.timeout=std::chrono::seconds(25);
        const auto crash=Platform::RunProcess(options);
        IM_CHECK(crash.HasValue());IM_CHECK(!crash.Value().timedOut);IM_CHECK_NE(crash.Value().exitCode,0);
        std::filesystem::path dump;
        for(const auto& item:std::filesystem::recursive_directory_iterator(root))if(item.path().filename()=="crash.dmp")dump=item.path();
        IM_CHECK(!dump.empty());std::ifstream input(dump,std::ios::binary);char magic[4]{};input.read(magic,4);
        IM_CHECK(std::string_view(magic,4)=="MDMP");IM_CHECK(std::filesystem::exists(dump.parent_path()/"build.txt"));
        options.arguments={"--export-diagnostics",Path::FromResolved(root/"after-restart.txt").Utf8()};
        const auto restart=Platform::RunProcess(options);
        IM_CHECK(restart.HasValue());IM_CHECK_EQ(restart.Value().exitCode,0);
        std::ifstream report(root/"after-restart.txt");const std::string diagnostic{std::istreambuf_iterator<char>(report),{}};
        IM_CHECK(diagnostic.find("Interrupted previous sessions: 1")!=std::string::npos);
        IM_CHECK(std::filesystem::exists(dump));IM_CHECK(std::filesystem::exists(root/"application.prev.log"));
    });
    for(const auto& [name,mode]:{std::pair{"PL_13_DumpAndStack_main-loop-exception","main-loop-exception"},std::pair{"PL_13_DumpAndStack_main-loop-seh","main-loop-seh"}}) {
        add(name,false,[mode](ImGuiTestContext* ctx) {
            const auto root=std::filesystem::absolute(mode);std::filesystem::create_directories(root);
            const auto* old=std::getenv("SST_DIAGNOSTICS_ROOT");
            struct Restore {std::string value;~Restore(){_putenv_s("SST_DIAGNOSTICS_ROOT",value.c_str());}} restore{old?old:""};
            _putenv_s("SST_DIAGNOSTICS_ROOT",Path::FromResolved(root).Utf8().c_str());
            Platform::ProcessRunOptions options;
            const auto executable=Platform::CurrentExecutablePath();IM_CHECK(executable.HasValue());options.executable=executable.Value();
            options.arguments={"--self-check",mode,"--output",Path::FromResolved(root/"child").Utf8()};options.timeout=std::chrono::seconds(45);
            const auto child=Platform::RunProcess(options);
            IM_CHECK(child.HasValue());IM_CHECK(!child.Value().timedOut);IM_CHECK_NE(child.Value().exitCode,0);
            std::filesystem::path dump;
            for(const auto& item:std::filesystem::recursive_directory_iterator(root/"child"))if(item.path().filename()=="crash.dmp")dump=item.path();
            IM_CHECK(!dump.empty());IM_CHECK(std::filesystem::exists(dump.parent_path()/"application.log"));
            std::ifstream input(dump,std::ios::binary);char magic[4]{};input.read(magic,4);IM_CHECK(std::string_view(magic,4)=="MDMP");
            IM_CHECK(std::filesystem::file_size(dump)>1024);IM_CHECK(std::filesystem::exists(dump.parent_path()/"build.txt"));
            std::ifstream stack(dump.parent_path()/"crash.stack.txt");const std::string trace{std::istreambuf_iterator<char>(stack),{}};
            IM_CHECK(trace.find("exception=0x")!=std::string::npos);IM_CHECK(trace.find("stack[0]")!=std::string::npos);
            IM_CHECK(trace.find("Application::Run")!=std::string::npos);
            IM_CHECK(trace.find(std::string_view(mode)=="main-loop-exception"?"MainLoopExceptionProbe":"RunCrashProbe")!=std::string::npos);
        });
    }
    add("PL_14_SingleClickTypingReplacesCell",true,[f](ImGuiTestContext* ctx) {
        auto* table=WorksheetTable();IM_CHECK(table!=nullptr);ctx->MouseMoveToPos(Cell(*table,1,0));ctx->MouseClick();
        ctx->KeyChars("42");ctx->KeyPress(ImGuiKey_Enter);ctx->Yield(3);IM_CHECK_EQ(Values(*f).front(),42.);
    });
    add("PL_15_PerCellFormulaTracksInput",true,[f](ImGuiTestContext* ctx) {
        auto* table=WorksheetTable();IM_CHECK(table!=nullptr);ctx->MouseMoveToPos(Cell(*table,1,0));ctx->MouseClickMulti(0,2);
        const auto value=Item(ctx,"##value");IM_CHECK_NE(value,0u);ctx->ItemInputValue(value,"=A1*2");ctx->KeyPress(ImGuiKey_Enter);ctx->Yield(3);
        f->session->document->SetValues(f->columns[0],std::vector<double>{10,2,3,4});f->session->document->project->recompute().wait();ctx->Yield(3);
        IM_CHECK_EQ(Values(*f).front(),20.);
    });
    add("PL_11_FillHandleInfersLinearStepAndUndo",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;doc.SetValues(f->columns[1],std::vector<double>{2,5,0,0});ctx->Yield(3);
        auto* table=WorksheetTable();IM_CHECK(table!=nullptr);const auto a=Cell(*table,1,0),b=Cell(*table,1,1),d=Cell(*table,1,3);
        ctx->MouseMoveToPos(a);ctx->MouseClick();ctx->KeyDown(ImGuiMod_Shift);ctx->MouseMoveToPos(b);ctx->MouseClick();ctx->KeyUp(ImGuiMod_Shift);
        const auto before=doc.undo->GetUndoDepth();const auto width=table->Columns[2].WidthGiven;const float x=table->Columns[2].MaxX-13,h=table->RowPosY2-table->RowPosY1;
        ctx->MouseMoveToPos({x,b.y+h*.5f-3});ctx->MouseDown();ctx->MouseMoveToPos({x,d.y+h*.5f-3});ctx->MouseUp();ctx->Yield(3);
        IM_CHECK_EQ(Values(*f)[2],8.);IM_CHECK_EQ(Values(*f)[3],11.);IM_CHECK_EQ(doc.undo->GetUndoDepth(),before+1);
        IM_CHECK(std::abs(table->Columns[2].WidthGiven-width)<.1f);
    });
    add("PL_12_ColumnDragAddsSeriesOneUndo",true,[f](ImGuiTestContext* ctx) {
        auto* workbook=UiWindow("Workbook:");auto* graph=UiWindow("Graph:");
        IM_CHECK(workbook!=nullptr && graph!=nullptr);
        ctx->UndockWindow(workbook->Name);ctx->UndockWindow(graph->Name);
        ctx->WindowResize(workbook->ID,{570,600});ctx->WindowMove(workbook->ID,{5,75});
        ctx->WindowResize(graph->ID,{760,600});ctx->WindowMove(graph->ID,{590,75});
        ctx->Yield(3);
        auto& doc=*f->session->document;const auto layer=pl::activeLayer(*doc.project,f->graph);
        const auto count=doc.project->children(layer).size(),before=doc.undo->GetUndoDepth();
        auto* table=WorksheetTable();IM_CHECK(table!=nullptr);
        const ImVec2 header{(table->Columns[2].MinX+table->Columns[2].MaxX)*.5f,table->OuterRect.Min.y+ImGui::GetTextLineHeight()*.5f+3};
        auto& editor=f->session->plotEditors[layer];IM_CHECK(editor.surface.has_value());const auto target=editor.surface->dataMin;
        ctx->MouseMoveToPos(header);ctx->MouseDown();ctx->MouseMoveToPos({target.x+30,target.y+30});ctx->MouseUp();ctx->Yield(3);
        IM_CHECK_EQ(doc.project->children(layer).size(),count+1);IM_CHECK_EQ(doc.undo->GetUndoDepth(),before+1);
    });
    add("PL_17_ShiftColumnSelectionGroupedAction",true,[f](ImGuiTestContext* ctx) {
        auto* table=WorksheetTable();IM_CHECK(table!=nullptr);const float y=table->OuterRect.Min.y+ImGui::GetTextLineHeight()*.5f+3;
        ctx->MouseMoveToPos({(table->Columns[1].MinX+table->Columns[1].MaxX)*.5f,y});ctx->MouseClick();ctx->KeyDown(ImGuiMod_Shift);
        ctx->MouseMoveToPos({(table->Columns[2].MinX+table->Columns[2].MaxX)*.5f,y});ctx->MouseClick();ctx->KeyUp(ImGuiMod_Shift);
        auto& doc=*f->session->document;const auto before=doc.undo->GetUndoDepth();ctx->MenuClick("//##MainMenuBar/Column/Set As.../Z");ctx->Yield(3);
        for(auto column:f->columns)IM_CHECK_EQ(std::get<pl::Column>(doc.project->object(column).data).role,pl::Role::Z);
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),before+1);
    });
    add("PL_18_OriginFormulaSinEvaluates",true,[f](ImGuiTestContext* ctx) {
        ctx->MenuClick("//##MainMenuBar/Column/Set Column Values...");ctx->SetRef("Set Values");ctx->Yield(3);
        FormulaText(ctx,"sin(col(X))");ctx->ItemClick("OK");ctx->Yield(3);f->session->document->project->recompute().wait();ctx->Yield(2);
        IM_CHECK(std::abs(Values(*f).front()-std::sin(1.))<1e-10);
    });
    add("PL_48_FastFormulaTypingCancelAndAccept",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;
        ctx->MenuClick("//##MainMenuBar/Column/Set Column Values...");ctx->SetRef("Set Values");ctx->Yield(3);Choose(ctx,"###Language","Python");
        FormulaText(ctx,"np.arange(4)");
        const auto jobs=Application::Get().GetRuntimeServices().jobSystem.lock();
        const auto count=[&]{const auto all=jobs->GetAllJobs();return std::count_if(all.begin(),all.end(),[](const auto& job){return job.type=="plotlab.python";});};
        const auto beforeTyping=count();
        for(int i=0;i<50;++i)ctx->KeyChars(" ");
        IM_CHECK_LE(count()-beforeTyping,2);
        ctx->KeyPress(ImGuiKey_Backspace,5);ctx->KeyChars(" + 1");
        ctx->ItemClick("Cancel");ctx->Yield(3);
        IM_CHECK(Values(*f)==std::vector<double>({2,4,6,8}));
        // The frame pump publishes results before their UI owner polls them.
        PythonRequest request;request.action=PythonAction::Preview;request.column=f->columns[1];request.worksheet=f->sheet;request.source="np.arange(4)";
        const auto retained=doc.SubmitPython(request);
        for(int i=0;i<5000;++i){const auto status=jobs->GetJob(retained);if(status && status->status==JobStatus::Completed)break;std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        IM_CHECK(jobs->GetJob(retained).has_value());IM_CHECK_EQ(jobs->GetJob(retained)->status,JobStatus::Completed);doc.PollPythonJobs();
        for(int i=0;i<40;++i){auto next=request;next.action=PythonAction::Completion;next.source="np.";IM_CHECK(doc.WaitPython(doc.SubmitPython(std::move(next))).ok);}
        IM_CHECK(doc.PollPython(retained).ok);
        ctx->MenuClick("//##MainMenuBar/Column/Set Column Values...");ctx->SetRef("Set Values");ctx->Yield(3);Choose(ctx,"###Language","Python");
        FormulaText(ctx,"np.arange(4) + 10");ctx->ItemClick("OK");
        for(int i=0;i<600 && Values(*f).front()!=10;++i)ctx->Yield();
        IM_CHECK(Values(*f)==std::vector<double>({10,11,12,13}));
    });
    add("PL_10_PythonFormulaRenderedTokenColours",true,[](ImGuiTestContext* ctx) {
        ctx->MenuClick("//##MainMenuBar/Column/Set Column Values...");ctx->SetRef("Set Values");ctx->Yield(3);Choose(ctx,"###Language","Python");
        constexpr std::string_view source="np.where(True, 12, len('ab')) # note";
        FormulaText(ctx,source.data());ctx->Yield(3);
        auto* parent=UiWindow("Set Values");IM_CHECK(parent!=nullptr);
        const auto id=ImHashStr("##code",0,ImHashStr("Column formula",0,parent->ID));
        ImGuiWindow* child=nullptr;for(auto* w:GImGui->Windows)if(w->Active && w->ChildId==id)child=w;
        IM_CHECK(child!=nullptr);if(!child)return;
        // Shared CodeEditor child: every token class keeps the old PlotLab colour (keyword, number, string, comment, call).
        // Glyph quads of one token have 4+ vertices in its colour; the token sizes give the expected minimum.
        for(const auto& [token,colour]:std::vector<std::pair<std::string_view,ImU32>>{{"True",IM_COL32(125,170,235,255)},{"12",IM_COL32(180,205,150,255)},{"'ab'",IM_COL32(210,165,110,255)},{"# note",IM_COL32(106,160,110,255)},{"where",IM_COL32(220,205,125,255)}}) {
            int vertices=0;for(const auto& v:child->DrawList->VtxBuffer)if(v.col==colour && child->InnerClipRect.Contains(v.pos))++vertices;
            int glyphs=0;for(char c:token)glyphs+=c!=' ';
            IM_CHECK_GE(vertices,4*glyphs);
        }
        ctx->CaptureScreenshotWindow(parent->ID);
        ctx->ItemClick("Cancel");
    });
    add("PL_10_PythonFormulaLengthMismatch",true,[f](ImGuiTestContext* ctx) {
        ctx->MenuClick("//##MainMenuBar/Column/Set Column Values...");ctx->SetRef("Set Values");ctx->Yield(3);Choose(ctx,"###Language","Python");ctx->Yield(2);IM_CHECK_EQ(WorkspaceTestAccess::FormulaMode(*f->panel),1);
        FormulaText(ctx,"np.arange(6)");ctx->ItemClick("OK");
        for(int frame=0;frame<600 && (Values(*f).size()!=6 || Values(*f).back()!=5);++frame)ctx->Yield();
        IM_CHECK_EQ(Values(*f).size(),6u);
        for(int i=0;i<6;++i)IM_CHECK_EQ(Values(*f)[i],static_cast<double>(i));
    });
    add("PL_21_AnalysisParameterTableHasSevenColumns",true,[](ImGuiTestContext* ctx) {
        ctx->MenuClick(R"(//##MainMenuBar/Analysis/Fit model \/ scientific analysis...)");ctx->Yield(3);
        const auto operation=Item(ctx,"###Operation");IM_CHECK_NE(operation,0u);Choose(ctx,operation,"Exponential + baseline");ctx->Yield(3);
        bool seven=false;for(int i=0;i<GImGui->Tables.GetMapSize();++i) {
            const auto* table=GImGui->Tables.TryGetMapData(i);
            if(table && table->LastFrameActive>=GImGui->FrameCount-2 && table->ColumnsCount==7)seven=true;
        }
        IM_CHECK(seven);
    });
    add("PL_22_NarrowPlotToolbarOverflow",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);auto* graph=UiWindow("Graph:");IM_CHECK(graph!=nullptr);ctx->UndockWindow(graph->Name);ctx->WindowResize(graph->ID,{520,380});ctx->Yield(3);
        // Overflow must be an operable item, not clipped actions outside the content rectangle.
        const auto overflow=Item(ctx,">>##plot-overflow");IM_CHECK_NE(overflow,0u);ctx->ItemClick(overflow);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
    });
    add("PL_24_FitRangeUsesPhysicalBounds",true,[f](ImGuiTestContext* ctx) {
        ctx->MenuClick(R"(//##MainMenuBar/Analysis/Fit model \/ scientific analysis...)");ctx->Yield(3);
        ctx->ItemClick(Item(ctx,"###Limit X from"));ctx->ItemClick(Item(ctx,"###Limit X to"));ctx->Yield(2);
        const auto& settings=f->session->document->Workflow().panel.Recipe().settings;
        IM_CHECK(settings.xFrom.has_value());IM_CHECK(settings.xTo.has_value());
        IM_CHECK_EQ(*settings.xFrom,1.);IM_CHECK_EQ(*settings.xTo,4.);
    });
    add("PL_26_AnalysisDestinationSelectable",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto folder=doc.Create(doc.project->root(),0,"QA output");
        ctx->MenuClick(R"(//##MainMenuBar/Analysis/Fit model \/ scientific analysis...)");ctx->Yield(3);
        ctx->ItemClick(Item(ctx,"Numeric results destination"));ctx->Yield();
        Choose(ctx,Item(ctx,"###Destination folder"),"QA output");
        IM_CHECK_EQ(doc.Workflow().panel.Recipe().destinationFolder,folder);
        ctx->ItemClick(Item(ctx,"Recalculate"));
        for(int frame=0;frame<600 && doc.Workflow().analysis.Status().stage==AnalysisStage::Running;++frame)ctx->Yield();
        IM_CHECK_EQ(doc.Workflow().analysis.Status().stage,AnalysisStage::PreviewReady);
        ctx->ItemClick(Item(ctx,"Accept"));ctx->Yield(3);
        IM_CHECK_EQ(doc.Workflow().analysis.Status().stage,AnalysisStage::Accepted);
        IM_CHECK(!doc.project->children(folder).empty());
    });
    add("PL_27_BatchAndGlobalEntryPoints",true,[](ImGuiTestContext* ctx) {
        ctx->MenuClick(R"(//##MainMenuBar/Analysis/Fit model \/ scientific analysis...)");ctx->Yield(3);
        const auto batch=Item(ctx,"Batch...");IM_CHECK_NE(batch,0u);ctx->ItemClick(batch);ctx->Yield(2);
        IM_CHECK_NE(Item(ctx,"###Global fit (one objective)"),0u);IM_CHECK_NE(Item(ctx,"Run batch"),0u);
    });

    add("PL_28_GraphContext_Export_Graph___",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.surface.has_value());const auto surface=*editor.surface;
        ctx->MouseMoveToPos({(surface.dataMin.x+surface.dataMax.x)*.5f,(surface.dataMin.y+surface.dataMax.y)*.5f});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
        ctx->SetRef(GImGui->OpenPopupStack.back().Window);const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(Export Graph...)",[&]{return Effects(*f)!=before;},false);
    });
    add("PL_28_GraphContext_Copy_graph_to_clipboard",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.surface.has_value());const auto surface=*editor.surface;
        ctx->MouseMoveToPos({(surface.dataMin.x+surface.dataMax.x)*.5f,(surface.dataMin.y+surface.dataMax.y)*.5f});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
        ctx->SetRef(GImGui->OpenPopupStack.back().Window);const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(Copy graph to clipboard)",[&]{return Effects(*f)!=before;},false);
    });
    add("PL_28_GraphContext_Add_Plot_to_Layer___",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.surface.has_value());const auto surface=*editor.surface;
        ctx->MouseMoveToPos({(surface.dataMin.x+surface.dataMax.x)*.5f,(surface.dataMin.y+surface.dataMax.y)*.5f});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
        ctx->SetRef(GImGui->OpenPopupStack.back().Window);const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(Add Plot to Layer...)",[&]{return Effects(*f)!=before;},false);
    });
    add("PL_28_GraphContext_Layers___inset___",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.surface.has_value());const auto surface=*editor.surface;
        ctx->MouseMoveToPos({(surface.dataMin.x+surface.dataMax.x)*.5f,(surface.dataMin.y+surface.dataMax.y)*.5f});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
        ctx->SetRef(GImGui->OpenPopupStack.back().Window);const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(Layers \/ inset...)",[&]{return Effects(*f)!=before;},false);
    });
    add("PL_28_GraphContext_Series___errors___",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.surface.has_value());const auto surface=*editor.surface;
        ctx->MouseMoveToPos({(surface.dataMin.x+surface.dataMax.x)*.5f,(surface.dataMin.y+surface.dataMax.y)*.5f});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
        ctx->SetRef(GImGui->OpenPopupStack.back().Window);const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(Series \/ errors...)",[&]{return Effects(*f)!=before;},false);
    });
    add("PL_28_GraphContext_Layer_Contents___",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.surface.has_value());const auto surface=*editor.surface;
        ctx->MouseMoveToPos({(surface.dataMin.x+surface.dataMax.x)*.5f,(surface.dataMin.y+surface.dataMax.y)*.5f});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
        ctx->SetRef(GImGui->OpenPopupStack.back().Window);const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(Layer Contents...)",[&]{return Effects(*f)!=before;},false);
    });
    add("PL_28_GraphContext_Plot_Details",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.surface.has_value());const auto surface=*editor.surface;
        ctx->MouseMoveToPos({(surface.dataMin.x+surface.dataMax.x)*.5f,(surface.dataMin.y+surface.dataMax.y)*.5f});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
        ctx->SetRef(GImGui->OpenPopupStack.back().Window);const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(Plot Details)",[&]{return Effects(*f)!=before;},false);
    });
    add("PL_28_GraphContext_Legend_properties",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.surface.has_value());const auto surface=*editor.surface;
        ctx->MouseMoveToPos({(surface.dataMin.x+surface.dataMax.x)*.5f,(surface.dataMin.y+surface.dataMax.y)*.5f});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
        ctx->SetRef(GImGui->OpenPopupStack.back().Window);const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(Legend properties)",[&]{return Effects(*f)!=before;},false);
    });
    add("PL_28_GraphContext_Axes_Bottom",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.surface.has_value());const auto surface=*editor.surface;
        ctx->MouseMoveToPos({(surface.dataMin.x+surface.dataMax.x)*.5f,(surface.dataMin.y+surface.dataMax.y)*.5f});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
        ctx->SetRef(GImGui->OpenPopupStack.back().Window);const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(Axes/Bottom)",[&]{return Effects(*f)!=before;},true);
    });
    add("PL_28_GraphContext_Axes_Left",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.surface.has_value());const auto surface=*editor.surface;
        ctx->MouseMoveToPos({(surface.dataMin.x+surface.dataMax.x)*.5f,(surface.dataMin.y+surface.dataMax.y)*.5f});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
        ctx->SetRef(GImGui->OpenPopupStack.back().Window);const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(Axes/Left)",[&]{return Effects(*f)!=before;},true);
    });
    add("PL_28_GraphContext_Axes_Top",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.surface.has_value());const auto surface=*editor.surface;
        ctx->MouseMoveToPos({(surface.dataMin.x+surface.dataMax.x)*.5f,(surface.dataMin.y+surface.dataMax.y)*.5f});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
        ctx->SetRef(GImGui->OpenPopupStack.back().Window);const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(Axes/Top)",[&]{return Effects(*f)!=before;},true);
    });
    add("PL_28_GraphContext_Axes_Right",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.surface.has_value());const auto surface=*editor.surface;
        ctx->MouseMoveToPos({(surface.dataMin.x+surface.dataMax.x)*.5f,(surface.dataMin.y+surface.dataMax.y)*.5f});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
        ctx->SetRef(GImGui->OpenPopupStack.back().Window);const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(Axes/Right)",[&]{return Effects(*f)!=before;},true);
    });
    add("PL_28_LegendContext_Hide_legend",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.legendRect.has_value());const auto r=*editor.legendRect;
        ctx->MouseMoveToPos({r[0]+2,r[1]+2});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
        ctx->SetRef(GImGui->OpenPopupStack.back().Window);const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(Hide legend)",[&]{return Effects(*f)!=before;},false);
    });
    add("PL_28_LegendContext_Legend_properties",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.legendRect.has_value());const auto r=*editor.legendRect;
        ctx->MouseMoveToPos({r[0]+2,r[1]+2});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
        ctx->SetRef(GImGui->OpenPopupStack.back().Window);const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(Legend properties)",[&]{return Effects(*f)!=before;},false);
    });
    // plotdet1 item 2: click the legend -> mini toolbar; Reverse is one Legend edit with Undo; Esc deselects.
    add("PL_29_LegendMiniToolbarReverseUndo",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        auto& doc=*f->session->document;const auto layer=pl::activeLayer(*doc.project,f->graph);
        auto& editor=f->session->plotEditors[layer];IM_CHECK(editor.legendRect.has_value());
        const auto r=*editor.legendRect;ctx->MouseMoveToPos({r[0]+2,r[1]+2});ctx->MouseClick();ctx->Yield(3);
        IM_CHECK(editor.legendSelected);
        auto* toolbar=UiWindow("Legend toolbar###");IM_CHECK(toolbar!=nullptr);ctx->SetRef(toolbar);
        const auto legend=[&]{return std::get<pl::Layer>(doc.project->object(layer).data).spec.legend;};
        const auto before=legend();
        ctx->ItemClick("Reverse");ctx->Yield(3);
        IM_CHECK(legend().reverse!=before.reverse);IM_CHECK(legend().columns==before.columns);
        IM_CHECK(doc.undo->Undo());ctx->Yield(2);IM_CHECK(legend()==before);
        FocusGraph(ctx,*f);ctx->KeyPress(ImGuiKey_Escape);ctx->Yield(2);IM_CHECK(!editor.legendSelected);
    });
    // Owner 12-10 remark 23: the legend mini toolbar has its own close button.
    add("OWN1210_23_LegendToolbarClose",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        auto& doc=*f->session->document;const auto layer=pl::activeLayer(*doc.project,f->graph);
        auto& editor=f->session->plotEditors[layer];IM_CHECK(editor.legendRect.has_value());
        const auto r=*editor.legendRect;ctx->MouseMoveToPos({r[0]+2,r[1]+2});ctx->MouseClick();ctx->Yield(3);IM_CHECK(editor.legendSelected);
        auto* toolbar=UiWindow("Legend toolbar###");IM_CHECK(toolbar!=nullptr);ctx->SetRef(toolbar);
        const auto depth=doc.undo->GetUndoDepth();
        ctx->ItemClick("X##close-legend-toolbar");ctx->Yield(3);
        IM_CHECK(!editor.legendSelected);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth);
        IM_CHECK(UiWindow("Legend toolbar###")==nullptr || !UiWindow("Legend toolbar###")->Active);
    });
    // Owner 12-10 remarks 34/53 (Origin): no glyph; the selected column's right edge is the drag-to-graph zone with a move cursor,
    // inside the border so the header divider still resizes the column.
    // Owner 12-10 remark 45: the Project Explorer tree lists workbooks and graphs under their folder; click selects, double-click opens.
    add("OWN1210_45_ExplorerTreeListsWindows",true,[f](ImGuiTestContext* ctx) {
        auto& p=*f->session->document->project;auto* explorer=UiWindow("Project Explorer");IM_CHECK(explorer!=nullptr);ctx->SetRef(explorer);
        const auto label=std::string(FolderItemIcon(pl::FolderItemKind::Graph))+" "+p.object(f->graph).name;
        const auto item=ctx->ItemInfo(("**/tree-item:"+std::to_string(f->graph)+"/"+label).c_str(),ImGuiTestOpFlags_NoError);
        IM_CHECK(item.ID!=0);
        ctx->ItemClick(item.ID);ctx->Yield(2);IM_CHECK_EQ(WorkspaceTestAccess::State(*f->panel)->selected,f->graph);
        ctx->ItemDoubleClick(item.ID);ctx->Yield(4);IM_CHECK(f->session->graphs.contains(f->graph));
        ObjectCapture(ctx,"OWN1210-45-explorer-tree.png");
    });
    // Owner 12-10 remark 50: after the project is saved once, later window moves reach its .windows.json without another Save.
    add("OWN1210_50_ProjectWindowSessionAutosaves",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto path=GuiTests::EvidenceDirectory()/"own1210-50.plotlab";auto sidecar=path;sidecar+=".windows.json";
        doc.Save(path);auto windows=Application::Get().GetEditorLayer().GetWindows();IM_CHECK(windows->BoundProjectSession()==path);
        std::filesystem::remove(sidecar);FocusGraph(ctx,*f);ctx->Yield(2);
        GuiTests::RunOnMainThread(ctx,[]{(void)ImGui::SaveIniSettingsToMemory();});
        IM_CHECK(std::filesystem::exists(sidecar));
        doc.New();f->session->RefreshWindows();IM_CHECK(windows->BoundProjectSession().empty());
        doc.Open(path);f->session->RefreshWindows();ctx->Yield(4);IM_CHECK(windows->BoundProjectSession()==path);
    });
    // Owner 12-10 remark 52: Add rows works again and again on a sheet with a formula column (used to fail with "Detach computed column").
    add("OWN1210_52_AddRowsRepeatsWithFormulaColumn",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;doc.Execute(doc.project->setFormula(f->columns[1],"X*2"));doc.project->recompute().wait();
        const auto rows=std::get<pl::Worksheet>(doc.project->object(f->sheet).data).rows.size();FocusSheet(ctx,*f);
        for(std::size_t i=1;i<=2;++i) {
            ctx->MenuClick("//##MainMenuBar/Worksheet/Add New Rows");ctx->Yield(3);IM_CHECK(UiWindow("Add rows")!=nullptr);
            ctx->ItemClick(ImHashStr("OK",0,UiWindow("Add rows")->ID));ctx->Yield(3);doc.project->recompute().wait();
            IM_CHECK_EQ(std::get<pl::Worksheet>(doc.project->object(f->sheet).data).rows.size(),rows+i);
        }
    });
    add("OWN1211_63_LinkSetSortIsOneUndoStepAndKeepsOrder",true,[f](ImGuiTestContext* ctx) {
        // Same typed requests as the Column > Link sets menu: create a set, sort by a member, undo once.
        auto& doc=*f->session->document;auto& p=*doc.project;
        DockDocuments(ctx,*f);FocusSheet(ctx,*f);
        const auto a=f->columns[0],b=f->columns[1];
        WorkspaceTestAccess::Columns(*f->panel,f->sheet,{a,b});ctx->Yield(3);
        pl::LinkSetRequest create;create.action=pl::LinkSetAction::Create;create.worksheet=f->sheet;create.columns={a,b};
        doc.WorksheetCommand(std::move(create));ctx->Yield(3);
        IM_CHECK_EQ(std::get<pl::Worksheet>(p.object(f->sheet).data).linkSets.size(),1u);
        const auto depth=doc.undo->GetUndoDepth();
        pl::LinkSetRequest sort;sort.action=pl::LinkSetAction::Sort;sort.worksheet=f->sheet;sort.key=a;
        doc.WorksheetCommand(std::move(sort));ctx->Yield(3);
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        const auto& sorted=std::get<pl::Column>(p.object(a).data).values();
        IM_CHECK(std::get<std::vector<double>>(sorted).size()>0);
        IM_CHECK(std::is_sorted(std::get<std::vector<double>>(sorted).begin(),std::get<std::vector<double>>(sorted).end()));
        IM_CHECK(doc.undo->Undo());ctx->Yield(2);
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth);
    });
    add("PLMASK1_LinkSetMaskStaysInsideTheSet",true,[f](ImGuiTestContext* ctx) {
        // Owner 12-12: a sheet-level mask on a selection inside a link set must not hide the unlinked column beside it.
        auto& doc=*f->session->document;auto& p=*doc.project;
        DockDocuments(ctx,*f);FocusSheet(ctx,*f);
        const auto a=f->columns[0],b=f->columns[1];
        pl::LinkSetRequest create;create.action=pl::LinkSetAction::Create;create.worksheet=f->sheet;create.columns={a};
        doc.WorksheetCommand(std::move(create));ctx->Yield(3);
        pl::DataRequest mask;mask.action=pl::DataAction::Mask;mask.worksheet=f->sheet;mask.columns=std::vector<pl::Id>{a};mask.column=0;
        mask.rowFrom=0;mask.rowTo=2;mask.masked=true;mask.color=0xff3d8bf2u;
        doc.WorksheetCommand(std::move(mask));ctx->Yield(3);
        IM_CHECK_NE(p.maskColor(a,0),0u);
        IM_CHECK_EQ(p.maskColor(b,0),0u);
        ctx->Yield(2);ObjectCapture(ctx,"PLMASK1-link-set-mask.png");
        doc.undo->Undo();ctx->Yield(2);
        IM_CHECK_EQ(p.maskColor(a,0),0u);
    });
    add("OWN1210_53_ColumnEdgeDragsToGraph",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;
        DockDocuments(ctx,*f);ctx->MenuClick("//##MainMenuBar/Window/Tile vertically");ctx->Yield(5);FocusSheet(ctx,*f);
        WorkspaceTestAccess::Columns(*f->panel,f->sheet,{f->columns[1]});ctx->Yield(4);
        ImGuiID edge=0;float lowest=-FLT_MAX;  // the data-cell strip: header label rows carry the same strip higher up
        for(auto* window:GImGui->Windows)if(window->Active){ImGuiTestItemList items;ctx->GatherItems(&items,window->ID);for(const auto& item:items)if(std::string_view(item.DebugLabel)=="##plot-selection" && item.RectFull.Min.y>lowest){lowest=item.RectFull.Min.y;edge=item.ID;}}
        if(!edge)edge=Item(ctx,"##plot-selection");
        IM_CHECK_NE(edge,0u);const auto info=ctx->ItemInfo(edge);
        IM_CHECK_LT(info.RectFull.GetWidth(),12.f);                                    // a thin strip, not an icon in the cell
        ctx->MouseMoveToPos(info.RectFull.GetCenter());ctx->Yield(2);IM_CHECK_EQ(ImGui::GetMouseCursor(),ImGuiMouseCursor_ResizeAll);
        ctx->MouseMoveToPos({info.RectFull.Min.x-40,info.RectFull.GetCenter().y});ctx->Yield(2);IM_CHECK_NE(ImGui::GetMouseCursor(),ImGuiMouseCursor_ResizeAll);
        // Origin's mark sits on the label rows (Long Name..Sparklines) at the same edge; the column-name row stays the resize row.
        auto& sheetObject=std::get<pl::Worksheet>(p.object(f->sheet).data);
        if(std::find(sheetObject.hiddenHeaders.begin(),sheetObject.hiddenHeaders.end(),std::string("Long Name"))==sheetObject.hiddenHeaders.end()) {
            const auto header=ctx->ItemInfo(("**/Long Name/0/"+std::to_string(f->columns[1])+"/##plot-selection").c_str(),ImGuiTestOpFlags_NoError);
            IM_CHECK(header.ID!=0);IM_CHECK_LT(header.RectFull.Max.y,info.RectFull.Min.y);IM_CHECK_LT(std::abs(header.RectFull.Min.x-info.RectFull.Min.x),1.f);IM_CHECK_GE(header.RectFull.Max.x,info.RectFull.Max.x);  // OWN1211_62: the first label row also covers the corner square
            ctx->MouseMoveToPos(header.RectFull.GetCenter());ctx->Yield(2);IM_CHECK_EQ(ImGui::GetMouseCursor(),ImGuiMouseCursor_ResizeAll);
        }
        const auto layer=pl::activeLayer(p,f->graph);const auto before=p.children(layer).size();const auto& editor=f->session->plotEditors[layer];IM_CHECK(editor.surface.has_value());
        const auto target=ImVec2((editor.surface->dataMin.x+editor.surface->dataMax.x)*.5f,(editor.surface->dataMin.y+editor.surface->dataMax.y)*.5f);
        ctx->MouseMove(edge);ctx->MouseDown();ctx->MouseMoveToPos(target);ctx->Yield(3);IM_CHECK(ImGui::GetDragDropPayload()!=nullptr);ctx->MouseUp();ctx->Yield(5);
        IM_CHECK_EQ(p.children(layer).size(),before+1);
        ObjectCapture(ctx,"OWN1210-53-column-edge.png");
    });
    // Owner 12-11 remark 62: column selection looks like OriginPro 2024b (solid header, bold active label, 12 % body tint,
    // 2 px outline per contiguous block, corner square = drag handle, mini toolbar after a multi-column selection).
    add("OWN1211_66_DropOutsideFrameUsesActiveLayer",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        auto object=p.object(layer);std::get<pl::Layer>(object.data).frame={.2,.2,.6,.6};doc.Execute(p.change("Inset frame for drop test",{object}));
        auto windows=Application::Get().GetEditorLayer().GetWindows();if(windows->IsLocked())ctx->MenuClick("//##MainMenuBar/Window/Lock layout");
        DockDocuments(ctx,*f);ctx->MenuClick("//##MainMenuBar/Window/Tile vertically");ctx->Yield(5);FocusSheet(ctx,*f);p.selectColumns({f->columns[1]});ctx->Yield(3);
        const auto& editor=f->session->plotEditors[layer];IM_CHECK(editor.surface.has_value());
        const auto before=p.children(layer);const auto depth=doc.undo->GetUndoDepth();
        // Outside the layer frame, inside the graph view: the whole graph window accepts the drop.
        const auto outside=ImVec2(editor.surface->frameMin.x-16,editor.surface->frameMin.y-16);
        ctx->MouseMove(Item(ctx,"Drag selection"));ctx->MouseDown();ctx->MouseMoveToPos(outside);ctx->Yield(3);IM_CHECK(ImGui::GetDragDropPayload()!=nullptr);ctx->MouseUp();ctx->Yield(5);
        IM_CHECK_EQ(p.children(layer).size(),before.size()+1);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK(p.children(layer)==before);IM_CHECK(doc.undo->Redo());ctx->Yield(3);IM_CHECK_EQ(p.children(layer).size(),before.size()+1);
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("OWN1211_66_DropOnNonActiveLayerFrame",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto first=pl::activeLayer(p,f->graph);
        auto firstObject=p.object(first);std::get<pl::Layer>(firstObject.data).frame={.05,.1,.4,.8};doc.Execute(p.change("Split frames",{firstObject}));
        pl::Layer settings;settings.active=true;settings.frame={.55,.1,.4,.8};doc.Execute(pl::createLayer(p,f->graph,"Active layer",settings));
        const auto active=pl::activeLayer(p,f->graph);IM_CHECK(active!=first);
        auto windows=Application::Get().GetEditorLayer().GetWindows();if(windows->IsLocked())ctx->MenuClick("//##MainMenuBar/Window/Lock layout");
        DockDocuments(ctx,*f);ctx->MenuClick("//##MainMenuBar/Window/Tile vertically");ctx->Yield(5);FocusSheet(ctx,*f);p.selectColumns({f->columns[1]});ctx->Yield(3);
        const auto& editor=f->session->plotEditors[first];IM_CHECK(editor.surface.has_value());
        const auto target=ImVec2((editor.surface->dataMin.x+editor.surface->dataMax.x)*.5f,(editor.surface->dataMin.y+editor.surface->dataMax.y)*.5f);
        const auto initialActive=p.children(active);const auto initialFirst=p.children(first);const auto depth=doc.undo->GetUndoDepth();
        ctx->MouseMove(Item(ctx,"Drag selection"));ctx->MouseDown();ctx->MouseMoveToPos(target);ctx->Yield(3);IM_CHECK(ImGui::GetDragDropPayload()!=nullptr);ctx->MouseUp();ctx->Yield(5);
        IM_CHECK_EQ(p.children(first).size(),initialFirst.size()+1);IM_CHECK(p.children(active)==initialActive);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK(p.children(first)==initialFirst);IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("OWN1211_67_FitColumnWidthPersists",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto column=f->columns[1];
        pl::ColumnSettings settings;settings.column=column;settings.longName="Photocurrent density measured at the reference junction";
        settings.comments="short\nthis second comment line is the longest line of this column header";doc.WorksheetCommand(settings);
        FocusSheet(ctx,*f);ctx->Yield(3);
        const auto depth=doc.undo->GetUndoDepth();
        WorkspaceTestAccess::FitColumns(*f->panel,f->sheet,{column});ctx->Yield(3);
        const auto width=std::get<pl::Column>(p.object(column).data).widthPx;
        IM_CHECK_GT(width,0.0);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        IM_CHECK_GE(width,static_cast<double>(ImGui::CalcTextSize("this second comment line is the longest line of this column header").x)*1.15);
        IM_CHECK_GE(width,static_cast<double>(ImGui::CalcTextSize(settings.longName->c_str()).x)*1.15);
        const auto file=std::filesystem::temp_directory_path()/"own1211-67-width-gui.plotlab";
        p.save(file);const auto reopened=pl::Project::load(file);std::filesystem::remove(file);
        IM_CHECK_EQ(std::get<pl::Column>(reopened.object(column).data).widthPx,width);
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK_EQ(std::get<pl::Column>(p.object(column).data).widthPx,0.0);
        IM_CHECK(doc.undo->Redo());ctx->Yield(3);IM_CHECK_EQ(std::get<pl::Column>(p.object(column).data).widthPx,width);
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("OWN1211_62_ColumnSelectionLook",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;
        for(int i=0;i<2;++i){const auto extra=doc.AddColumn(f->sheet);doc.SetValues(extra,std::vector<double>{1,2,3,4});f->columns.push_back(extra);}
        FocusSheet(ctx,*f);ctx->Yield(4);
        auto* table=WorksheetTable();IM_CHECK(table!=nullptr);
        const auto& view=WorkspaceTestAccess::View(*f->panel,f->sheet);
        const float y=table->OuterRect.Min.y+ImGui::GetTextLineHeight()*.5f+3;
        const auto header=[&](int c,ImGuiKeyChord mod=0) {
            if(mod)ctx->KeyDown(mod);
            ctx->MouseMoveToPos({(table->Columns[c+1].MinX+table->Columns[c+1].MaxX)*.5f,y});ctx->MouseClick();
            if(mod)ctx->KeyUp(mod);
            ctx->MouseMoveToPos({table->Columns[0].MinX+4,table->InnerClipRect.Max.y-4});ctx->Yield(3);  // park the mouse on the row numbers
        };
        const auto same=[](float a,float b){return std::abs(a-b)<1.5f;};
        const auto toolbar=[&]{return UiWindow(("##column-toolbar-"+std::to_string(f->sheet)).c_str());};
        // Single selection: one outline over the column, corner square at its top right, no mini toolbar.
        header(1);
        IM_CHECK_EQ(view.columns.size(),1u);IM_CHECK_EQ(view.column,f->columns[1]);IM_CHECK_EQ(view.outlines.size(),1u);
        IM_CHECK(same(view.outlines[0].x,table->Columns[2].MinX));IM_CHECK(same(view.outlines[0].z,table->Columns[2].MaxX));
        IM_CHECK_GT(view.outlines[0].w,view.outlines[0].y);IM_CHECK_GT(view.outlines[0].y,table->OuterRect.Min.y);
        IM_CHECK(same((view.corner.x+view.corner.z)*.5f,view.outlines[0].z));IM_CHECK(same((view.corner.y+view.corner.w)*.5f,view.outlines[0].y));
        IM_CHECK(toolbar()==nullptr);
        auto& sheetObject=std::get<pl::Worksheet>(p.object(f->sheet).data);
        if(std::find(sheetObject.hiddenHeaders.begin(),sheetObject.hiddenHeaders.end(),std::string("Long Name"))==sheetObject.hiddenHeaders.end()) {
            const auto handle=ctx->ItemInfo(("**/Long Name/0/"+std::to_string(f->columns[1])+"/##plot-selection").c_str(),ImGuiTestOpFlags_NoError);
            IM_CHECK(handle.ID!=0);
            IM_CHECK(handle.RectFull.Contains(ImVec2{view.corner.x+1,(view.corner.y+view.corner.w)*.5f}));  // the corner square drags the selection
        }
        ObjectCapture(ctx,"OWN1211-62-column-selection.png");
        {ImGuiCaptureImageBuf captured;ctx->CaptureReset();
         ctx->CaptureArgs->InCaptureRect=ImRect(table->OuterRect.Min,ImMin(table->OuterRect.Max,ImVec2(table->OuterRect.Min.x+440,table->OuterRect.Min.y+305)));
         ctx->CaptureArgs->InOutputImageBuf=&captured;IM_CHECK(ctx->CaptureScreenshot());ctx->CaptureArgs->InOutputImageBuf=nullptr;
         IM_CHECK(captured.SaveFile("OWN1211-62-ours-B.png"));}
        // Ctrl adds a non-contiguous column: two outlines, the last clicked column is active (bold), the mini toolbar appears.
        header(3,ImGuiMod_Ctrl);
        IM_CHECK_EQ(view.columns.size(),2u);IM_CHECK_EQ(view.column,f->columns[3]);IM_CHECK_EQ(view.outlines.size(),2u);
        IM_CHECK(same(view.corner.z-view.corner.x,view.corner.w-view.corner.y));IM_CHECK(same((view.corner.x+view.corner.z)*.5f,table->Columns[4].MaxX));
        auto* bar=toolbar();IM_CHECK(bar!=nullptr);
        IM_CHECK((bar->Flags&ImGuiWindowFlags_NoMouseInputs)!=0);  // faded and click-through while the mouse is elsewhere
        // Shift range: one outline over A..C.
        header(0);header(2,ImGuiMod_Shift);
        IM_CHECK_EQ(view.columns.size(),3u);IM_CHECK_EQ(view.column,f->columns[2]);IM_CHECK_EQ(view.outlines.size(),1u);
        IM_CHECK(same(view.outlines[0].x,table->Columns[1].MinX));IM_CHECK(same(view.outlines[0].z,table->Columns[3].MaxX));
        {ImGuiCaptureImageBuf captured;ctx->CaptureReset();
         ctx->CaptureArgs->InCaptureRect=ImRect(table->OuterRect.Min,ImMin(table->OuterRect.Max,ImVec2(table->OuterRect.Min.x+440,table->OuterRect.Min.y+305)));
         ctx->CaptureArgs->InOutputImageBuf=&captured;IM_CHECK(ctx->CaptureScreenshot());ctx->CaptureArgs->InOutputImageBuf=nullptr;
         IM_CHECK(captured.SaveFile("OWN1211-62-ours-ABC.png"));}
        // Mini toolbar buttons run the column actions.
        const auto ref=std::string("//##column-toolbar-")+std::to_string(f->sheet)+"/";
        const auto click=[&](const char* label) {
            auto* window=toolbar();IM_CHECK_RETV(window!=nullptr,false);
            ctx->MouseMoveToPos(window->Rect().GetCenter());ctx->Yield(3);IM_CHECK_RETV((toolbar()->Flags&ImGuiWindowFlags_NoMouseInputs)==0,false);  // NoInputs also holds NoNav, which the bar always sets
            ctx->ItemClick((ref+label).c_str());ctx->Yield(3);return true;
        };
        ImGui::SetClipboardText("");
        IM_CHECK(click(ICON_FA_COPY "##copy"));IM_CHECK(std::string_view(ImGui::GetClipboardText()).find('3')!=std::string_view::npos);
        IM_CHECK(click(ICON_FA_MAGNIFYING_GLASS "##find"));IM_CHECK_EQ(std::get<4>(WorkspaceTestAccess::Effects(*f->panel)),f->sheet);
        WorkspaceTestAccess::ClearDialogs(*f->panel);ctx->Yield(3);
        const auto graphs=f->session->graphs.size();
        IM_CHECK(click(ICON_FA_CHART_LINE "##plot"));IM_CHECK_GT(f->session->graphs.size(),graphs);
        FocusSheet(ctx,*f);WorkspaceTestAccess::Columns(*f->panel,f->sheet,{f->columns[0],f->columns[1],f->columns[2]});ctx->Yield(4);table=WorksheetTable();IM_CHECK(table!=nullptr);
        IM_CHECK(click(ICON_FA_ARROWS_LEFT_RIGHT "##move"));ctx->ItemClick("//$FOCUSED/Move to Last");ctx->Yield(3);
        IM_CHECK_EQ(p.children(f->sheet).front(),f->columns[3]);
        WorkspaceTestAccess::Columns(*f->panel,f->sheet,{f->columns[0],f->columns[1]});ctx->Yield(4);
        IM_CHECK(click(ICON_FA_TRASH "##delete"));IM_CHECK_EQ(std::get<3>(WorkspaceTestAccess::Effects(*f->panel)),f->columns[0]);  // the delete confirmation is armed
        WorkspaceTestAccess::ClearDialogs(*f->panel);ctx->Yield(3);
        IM_CHECK(click(ICON_FA_EYE_SLASH "##hide"));
        IM_CHECK(std::get<pl::Column>(p.object(f->columns[0]).data).hidden);IM_CHECK(std::get<pl::Column>(p.object(f->columns[1]).data).hidden);
    });
    // Owner 12-10 remark 28: the legend toolbar "Horizontal" toggle sticks, also with a Quick Fit range on the graph (owner's state).
    add("OWN1210_28_LegendHorizontalSticks",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto layer=pl::activeLayer(*doc.project,f->graph);
        FocusGraph(ctx,*f);WorkspaceTestAccess::AddRange(*f->panel,layer);ctx->Yield(6);
        for(const char* title:{"Quick Fit","Gadgets"})if(auto* panel=UiWindow(title))ctx->WindowCollapse(panel->ID,true);ctx->Yield(3); // the floating panel covers the legend on a 1366x768 test screen
        auto& editor=f->session->plotEditors[layer];IM_CHECK(editor.legendRect.has_value());
        const auto r=*editor.legendRect;ctx->MouseMoveToPos({r[0]+2,r[1]+2});ctx->MouseClick();ctx->Yield(3);IM_CHECK(editor.legendSelected);
        auto* toolbar=UiWindow("Legend toolbar###");IM_CHECK(toolbar!=nullptr);ctx->SetRef(toolbar);
        const auto horizontal=[&]{return std::get<pl::Layer>(doc.project->object(layer).data).spec.legend.horizontal;};
        const bool before=horizontal();
        ctx->ItemClick("Horizontal");ctx->Yield(10);IM_CHECK(horizontal()!=before);
        ctx->ItemClick("Horizontal");ctx->Yield(10);IM_CHECK(horizontal()==before);
        for(const char* title:{"Quick Fit","Gadgets"})if(auto* panel=UiWindow(title))ctx->WindowCollapse(panel->ID,false);
    });
    // Owner 12-10 remarks 35/36: Plot Details checkboxes stay as clicked (Fill area under curve, Include in legend), with a Quick Fit range on the graph.
    add("OWN1210_35_DetailsTogglesStick",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph),curve=p.children(layer).front();
        FocusGraph(ctx,*f);WorkspaceTestAccess::AddRange(*f->panel,layer);ctx->Yield(6);
        ctx->MenuClick("//##MainMenuBar/Graph/Plot Details...");ctx->Yield(3);
        auto& editor=f->session->plotEditors[layer];editor.selected={std::to_string(curve)};editor.detailsNode=curve;editor.detailsLevel=2;editor.detailsSection=0;ctx->Yield(4);
        const bool legend=p.series(curve).style.legend;
        ctx->ItemClick(Item(ctx,"###Include in legend"));ctx->Yield(10);IM_CHECK(p.series(curve).style.legend!=legend);
        ctx->ItemClick(Item(ctx,"Line"));ctx->Yield(3);IM_CHECK(!p.series(curve).style.fillUnderCurve);
        ctx->ItemClick(Item(ctx,"###Fill area under curve"));ctx->Yield(10);IM_CHECK(p.series(curve).style.fillUnderCurve);
    });
    // Owner 12-10 remarks 35/36 with the owner's data shape: two grouped curves (one PlotColumns call), Quick Fit on, second curve edited.
    add("OWN1210_35_GroupedCurveTogglesStick",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        const auto a=doc.AddColumn(f->sheet),b=doc.AddColumn(f->sheet);doc.SetValues(a,std::vector<double>{1,2,3,4});doc.SetValues(b,std::vector<double>{4,3,2,1});
        doc.PlotColumns(f->sheet,{a,b},plot::SeriesKind::LineScatter,f->graph);ctx->Yield(4);const auto curve=p.children(layer).back();
        FocusGraph(ctx,*f);WorkspaceTestAccess::AddRange(*f->panel,layer);ctx->Yield(6);
        ctx->MenuClick("//##MainMenuBar/Graph/Plot Details...");ctx->Yield(3);
        auto& editor=f->session->plotEditors[layer];editor.selected={std::to_string(curve)};editor.detailsNode=curve;editor.detailsLevel=2;editor.detailsSection=0;ctx->Yield(4);
        ctx->ItemClick(Item(ctx,"Symbol"));ctx->Yield(3);
        ctx->ItemClick(Item(ctx,"###Symbols above line"));ctx->Yield(10);IM_CHECK(p.series(curve).style.symbolsAboveLine);
        ctx->ItemClick(Item(ctx,"###Automatic symbol"));ctx->Yield(10);IM_CHECK(p.series(curve).style.markerAuto);
        ctx->ItemClick(Item(ctx,"Fill"));ctx->Yield(3);ctx->ItemClick(Item(ctx,"###Fill area under curve"));ctx->Yield(10);
        IM_CHECK(p.series(curve).style.fillUnderCurve);IM_CHECK(Item(ctx,"###Baseline (Y units)")!=0u);
        ObjectCapture(ctx,"OWN1210-35-grouped-toggles.png");
    });
    // Owner 12-10 remark 13: the Plot Details preview is the graph window's own picture scaled down (same metrics and aspect), not the export page.
    add("OWN1210_13_DetailsPreviewLikeGraph",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);ctx->MenuClick("//##MainMenuBar/Graph/Plot Details...");ctx->Yield(4);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.details);IM_CHECK_GT(editor.graphSize.x,100.f);IM_CHECK_GT(editor.graphSize.y,100.f);
        const ImPlotPlot* preview=nullptr;
        for(const auto* window:GImGui->Windows)if(window->Active && std::string_view(window->Name).find("##details-properties")!=std::string_view::npos)
            preview=ImPlot::GetCurrentContext()->Plots.GetByKey(ImHashStr("##details-preview",0,window->ID));
        IM_CHECK(preview!=nullptr);IM_CHECK_GT(preview->Items.GetItemCount(),0);
        const float graphAspect=editor.graphSize.x/editor.graphSize.y,previewAspect=preview->FrameRect.GetWidth()/preview->FrameRect.GetHeight();
        IM_CHECK_LT(std::abs(previewAspect/graphAspect-1.f),.03f);
        const float s=preview->FrameRect.GetWidth()/editor.graphSize.x;IM_CHECK_GT(s,0.f);IM_CHECK_LE(s,1.01f); // same picture, scaled down
        ImGuiCaptureImageBuf captured;ctx->CaptureReset();ctx->CaptureArgs->InOutputImageBuf=&captured;
        IM_CHECK(ctx->CaptureScreenshot());ctx->CaptureArgs->InOutputImageBuf=nullptr;IM_CHECK(captured.SaveFile("OWN1210_13-details-preview.png"));
        ctx->SetRef(UiWindow("Plot Details"));ctx->ItemClick(Item(ctx,"OK"));ctx->Yield(3);
    });
    // Owner 12-10 remark 22: Origin-like Group tab (Edit mode + Increment table), lists never start black, preview shows the grouped result.
    add("OWN1210_22_GroupTabOriginTable",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto layer=pl::activeLayer(*doc.project,f->graph),a=doc.project->children(layer).front();
        const auto b=doc.AddSeries(f->graph,f->sheet,f->columns[0],f->columns[1]);
        plot::PlotEdit group;group.kind=plot::PlotEditKind::Group;group.text="G";group.series={std::to_string(a),std::to_string(b)};
        IM_CHECK(ExecutePlotEdit(*doc.commands,doc.project,layer,group));
        FocusGraph(ctx,*f);ctx->Yield(4);
        ctx->ItemDoubleClick(ObjectItem(layer,0,"##group","G"));ctx->Yield(5);
        auto& editor=f->session->plotEditors[layer];IM_CHECK(editor.details);IM_CHECK_EQ(editor.objectGroup,std::string("G"));
        ctx->SetRef(UiWindow("Plot Details"));ctx->ItemClick(Item(ctx,"Group"));ctx->Yield(3);
        IM_CHECK_NE(Item(ctx,"##increment-color"),0u);IM_CHECK_NE(Item(ctx,"##increment-symbol"),0u);IM_CHECK_NE(Item(ctx,"##increment-line"),0u);
        const auto rules=[&]{const auto& l=std::get<pl::Layer>(doc.project->object(layer).data);const auto r=l.groupRules.find("G");return r==l.groupRules.end()?pl::GroupRules{}:r->second;};
        Choose(ctx,Item(ctx,"##increment-symbol"),"By One");ctx->Yield(4);
        IM_CHECK(!rules().symbols.empty());IM_CHECK(doc.project->series(a).style.marker!=doc.project->series(b).style.marker);
        Choose(ctx,Item(ctx,"##increment-color"),"None");ctx->Yield(4);
        IM_CHECK_EQ(rules().colors.size(),1u);const auto c=rules().colors.front();IM_CHECK_GT(c[0]+c[1]+c[2],.05f);
        IM_CHECK(doc.project->series(a).style.color==doc.project->series(b).style.color);
        Choose(ctx,Item(ctx,"##increment-color"),"By One");ctx->Yield(4);
        IM_CHECK(rules().colors.empty());IM_CHECK(doc.project->series(a).style.color!=doc.project->series(b).style.color);
        const auto entries=editor.previewSeries();IM_CHECK_EQ(entries.size(),2u);IM_CHECK(entries[0].style.marker!=entries[1].style.marker);
        const ImPlotPlot* preview=nullptr;
        for(const auto* window:GImGui->Windows)if(window->Active && std::string_view(window->Name).find("##details-properties")!=std::string_view::npos)
            preview=ImPlot::GetCurrentContext()->Plots.GetByKey(ImHashStr("##details-preview",0,window->ID));
        IM_CHECK(preview!=nullptr);IM_CHECK_GE(preview->Items.GetItemCount(),2);
        ImGuiCaptureImageBuf captured;ctx->CaptureReset();ctx->CaptureArgs->InOutputImageBuf=&captured;
        IM_CHECK(ctx->CaptureScreenshot());ctx->CaptureArgs->InOutputImageBuf=nullptr;IM_CHECK(captured.SaveFile("OWN1210_22-group-tab.png"));
        ctx->ItemClick(Item(ctx,"OK"));ctx->Yield(3);
    });
    add("PL_28_LegendContext_Axes_Bottom",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.legendRect.has_value());const auto r=*editor.legendRect;
        ctx->MouseMoveToPos({r[0]+2,r[1]+2});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
        ctx->SetRef(GImGui->OpenPopupStack.back().Window);const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(Axes/Bottom)",[&]{return Effects(*f)!=before;},true);
    });
    add("PL_28_LegendContext_Axes_Left",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.legendRect.has_value());const auto r=*editor.legendRect;
        ctx->MouseMoveToPos({r[0]+2,r[1]+2});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
        ctx->SetRef(GImGui->OpenPopupStack.back().Window);const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(Axes/Left)",[&]{return Effects(*f)!=before;},true);
    });
    add("PL_28_LegendContext_Axes_Top",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.legendRect.has_value());const auto r=*editor.legendRect;
        ctx->MouseMoveToPos({r[0]+2,r[1]+2});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
        ctx->SetRef(GImGui->OpenPopupStack.back().Window);const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(Axes/Top)",[&]{return Effects(*f)!=before;},true);
    });
    add("PL_28_LegendContext_Axes_Right",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.legendRect.has_value());const auto r=*editor.legendRect;
        ctx->MouseMoveToPos({r[0]+2,r[1]+2});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
        ctx->SetRef(GImGui->OpenPopupStack.back().Window);const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(Axes/Right)",[&]{return Effects(*f)!=before;},true);
    });
    add("PL_28_SeriesContext_Hide",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.legendRect.has_value());const auto r=*editor.legendRect;
        ctx->MouseMoveToPos({(r[0]+r[2])*.5f,(r[1]+r[3])*.5f});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
        ctx->SetRef(GImGui->OpenPopupStack.back().Window);const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(Hide)",[&]{return Effects(*f)!=before;},false);
    });
    add("PL_28_SeriesContext_Copy_style",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.legendRect.has_value());const auto r=*editor.legendRect;
        ctx->MouseMoveToPos({(r[0]+r[2])*.5f,(r[1]+r[3])*.5f});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
        ctx->SetRef(GImGui->OpenPopupStack.back().Window);const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(Copy style)",[&]{return Effects(*f)!=before;},false);
    });
    add("PL_28_SeriesContext_Paste_style",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.legendRect.has_value());const auto r=*editor.legendRect;
        ctx->MouseMoveToPos({(r[0]+r[2])*.5f,(r[1]+r[3])*.5f});
        plot::PlotFormat format;format.series.emplace_back();format.series.front().lineWidthPt=4;plot::SetFormatClipboard(std::move(format));
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
        ctx->SetRef(GImGui->OpenPopupStack.back().Window);const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(Paste style)",[&]{return Effects(*f)!=before;},false);
    });
    add("PL_28_SeriesContext_Bring_to_front",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.legendRect.has_value());const auto r=*editor.legendRect;
        ctx->MouseMoveToPos({(r[0]+r[2])*.5f,(r[1]+r[3])*.5f});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
        ctx->SetRef(GImGui->OpenPopupStack.back().Window);const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(Bring to front)",[&]{return Effects(*f)!=before;},false);
    });
    add("PL_28_SeriesContext_Send_to_back",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.legendRect.has_value());const auto r=*editor.legendRect;
        ctx->MouseMoveToPos({(r[0]+r[2])*.5f,(r[1]+r[3])*.5f});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
        ctx->SetRef(GImGui->OpenPopupStack.back().Window);const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(Send to back)",[&]{return Effects(*f)!=before;},false);
    });
    add("PL_28_SeriesContext_Remove_from_plot",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.legendRect.has_value());const auto r=*editor.legendRect;
        ctx->MouseMoveToPos({(r[0]+r[2])*.5f,(r[1]+r[3])*.5f});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
        ctx->SetRef(GImGui->OpenPopupStack.back().Window);const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(Remove from plot)",[&]{return Effects(*f)!=before;},false);
    });
    add("PL_28_SeriesContext_Set_as_default_style_for_this_quantity",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.legendRect.has_value());const auto r=*editor.legendRect;
        ctx->MouseMoveToPos({(r[0]+r[2])*.5f,(r[1]+r[3])*.5f});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);IM_CHECK(!GImGui->OpenPopupStack.empty());
        ctx->SetRef(GImGui->OpenPopupStack.back().Window);const auto before=Effects(*f);
        GuiTests::ClickAndCheck(ctx,R"(Set as default style for this quantity)",[&]{return Effects(*f)!=before;},false);
    });

    add("PL_28_FileSave",true,[f](ImGuiTestContext* ctx) {
        const auto path=std::filesystem::absolute("save-menu.plotlab");GuiTests::SetFileDialogAnswers({Path::FromResolved(path)});
        GuiTests::ClickAndCheck(ctx,"//##MainMenuBar/File/Save",[&]{return std::filesystem::is_regular_file(path) && f->session->document->path==path;});
    });
    add("PL_28_FileSaveAs",true,[f](ImGuiTestContext* ctx) {
        const auto path=std::filesystem::absolute("save-as-menu.plotlab");GuiTests::SetFileDialogAnswers({Path::FromResolved(path)});
        GuiTests::ClickAndCheck(ctx,"//##MainMenuBar/File/Save As...",[&]{return std::filesystem::is_regular_file(path) && f->session->document->path==path;});
    });
    add("PL_28_FileOpen",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto path=std::filesystem::absolute("open-menu.plotlab");doc.Save(path);
        const auto before=doc.project;GuiTests::SetFileDialogAnswers({Path::FromResolved(path)});ctx->MenuClick("//##MainMenuBar/File/Open...");
        for(int frame=0;frame<600 && doc.project==before;++frame)ctx->Yield();
        IM_CHECK(doc.project!=before);IM_CHECK(doc.path==path);
    });
    add("PL_28_EditUndo",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto count=doc.project->children(f->sheet).size();doc.AddColumn(f->sheet);ctx->Yield(2);
        GuiTests::ClickAndCheck(ctx,"//##MainMenuBar/Edit/Undo",[&]{return doc.project->children(f->sheet).size()==count;});
    });
    add("PL_28_EditRedo",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto count=doc.project->children(f->sheet).size();doc.AddColumn(f->sheet);IM_CHECK(doc.undo->Undo());ctx->Yield(2);
        GuiTests::ClickAndCheck(ctx,"//##MainMenuBar/Edit/Redo",[&]{return doc.project->children(f->sheet).size()==count+1;});
    });
    add("PL_28_GraphRescale",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& view=f->session->views[layer];view.viewport=plot::Bounds{0,100,0,100};ctx->Yield(2);
        GuiTests::ClickAndCheck(ctx,"//##MainMenuBar/Graph/Rescale",[&]{return !view.viewport || view.viewport->maxX<100;});
    });

    add("PL_29",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto file=std::filesystem::absolute("autosave-native.plotlab");
        // The real recovery writer must work without ever acquiring/starting Python.
        const bool python=PythonInterpreter::IsRuntimeInitialized();const auto before=doc.project->revision();
        ctx->ItemClick(Item(ctx,".0+##decimals"));ctx->Yield(3);
        ProjectRecovery recovery(Path::FromResolved(std::filesystem::absolute("recovery-check")));
        recovery.Save(1,doc.project->revision(),{},".plotlab",doc.RecoverySnapshot());
        doc.RecoverySnapshot()(Path::FromResolved(file));
        doc.SaveScript("Saved draft","print('stored without execution')");doc.Save(std::filesystem::absolute("manual-native.plotlab"));
        IM_CHECK_EQ(PythonInterpreter::IsRuntimeInitialized(),python);IM_CHECK_GT(doc.project->revision(),before);
        auto restored=pl::Project::load(file);IM_CHECK_EQ(restored.children(f->sheet).size(),2u);
        ImportUiState ui;auto imports=file;imports+=".imports.json";IM_CHECK(LoadImportPresets(imports,&ui).empty());
        IM_CHECK_EQ(std::get<pl::Column>(restored.object(f->columns[1]).data).display.digits,1u);
    });
    add("PL_30",true,[f](ImGuiTestContext* ctx) {
        auto windows=Application::Get().GetEditorLayer().GetWindows();if(windows->IsLocked())ctx->MenuClick("//##MainMenuBar/Window/Lock layout");
        const auto second=f->session->document->AddGraph(f->session->document->project->root(),f->sheet,f->columns[0],f->columns[1]);f->session->RefreshWindows();ctx->Yield(5);DockDocuments(ctx,*f);
        auto* book=UiWindow("Workbook:");IM_CHECK(book!=nullptr);ImGui::SetWindowDock(book,0,ImGuiCond_Always);ctx->Yield(3);
        ctx->WindowMove(book->ID,{50,130});ctx->WindowResize(book->ID,{450,350});ctx->Yield(3);
        const auto floatingPos=book->Pos;const auto floatingSize=book->Size;
        ctx->MenuClick("//##MainMenuBar/Window/Tile horizontally");ctx->Yield(5);
        IM_CHECK(book->DockNode==nullptr);IM_CHECK(book->Pos.x==floatingPos.x && book->Pos.y==floatingPos.y);IM_CHECK(book->Size.x==floatingSize.x && book->Size.y==floatingSize.y);
        auto main=ImGui::DockBuilderGetNode(WorkspaceTestAccess::Dock(*f->panel));IM_CHECK(main!=nullptr && main->IsSplitNode());IM_CHECK_EQ(main->SplitAxis,ImGuiAxis_Y);
        ctx->MenuClick("//##MainMenuBar/Window/Tile vertically");ctx->Yield(5);main=ImGui::DockBuilderGetNode(WorkspaceTestAccess::Dock(*f->panel));IM_CHECK_EQ(main->SplitAxis,ImGuiAxis_X);
        IM_CHECK(f->session->graphs.contains(second));IM_CHECK(book->Pos.x==floatingPos.x && book->Size.x==floatingSize.x);
    });
    add("PL_31",true,[f](ImGuiTestContext* ctx) {
        auto* table=WorksheetTable();IM_CHECK(table!=nullptr);ctx->MouseMoveToPos(Cell(*table,1,1));ctx->MouseClick();ctx->Yield(3);
        const auto& p=*f->session->document->project;IM_CHECK_EQ(p.selection().rows.size(),1u);
        const auto& c=Application::Get().GetConfig().appearance.accentColor;const ImVec4 color{c[0],c[1],c[2],c[3]};IM_CHECK(color.x>color.y && color.y>color.z);
        const auto accent=ImGui::ColorConvertFloat4ToU32(color);bool found=false;for(auto* window:GImGui->Windows)if(window->Active)for(const auto& vertex:window->DrawList->VtxBuffer)if(vertex.col==accent)found=true;
        IM_CHECK(found);IM_CHECK_EQ(p.selection().rows.front(),std::get<pl::Worksheet>(p.object(f->sheet).data).rows[1]);
    });
    add("PL_32",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->MenuClick("//##MainMenuBar/Graph/Plot Details...");ctx->Yield(4);
        auto* window=UiWindow("Plot Details");IM_CHECK(window!=nullptr);const auto ok=ctx->ItemInfo(Item(ctx,"OK"));
        IM_CHECK_LT(window->WorkRect.Max.y-ok.RectFull.Max.y,ImGui::GetFrameHeightWithSpacing()*1.5f);
        ctx->ItemClick(Item(ctx,"OK"));ctx->Yield(3);IM_CHECK(!f->session->plotEditors[pl::activeLayer(*f->session->document->project,f->graph)].details);
        ctx->MenuClick("//##MainMenuBar/Graph/Plot Details...");ctx->Yield(2);
    });
    add("PL_33",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->MenuClick("//##MainMenuBar/Graph/Plot Details...");ctx->Yield(3);ctx->ItemClick(Item(ctx,"Line"));ctx->Yield(3);
        const auto width=Item(ctx,"###Width (pt)");IM_CHECK_NE(width,0u);ctx->ItemInputValue(width,2.5f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);const auto plot=f->session->document->project->children(layer).front();
        IM_CHECK_EQ(f->session->document->project->series(plot).style.lineWidthPt,2.5f);
        IM_CHECK_EQ(Item(ctx,"###Automatic symbol"),0u);IM_CHECK_NE(Item(ctx,"###Connect"),0u);
        const auto entries=f->session->plotEditors[layer].previewSeries();IM_CHECK(!entries.empty());IM_CHECK_EQ(entries.front().data.count,4u);
        const ImPlotPlot* preview=nullptr;
        for(const auto* window:GImGui->Windows)if(window->Active && std::string_view(window->Name).find("##details-properties")!=std::string_view::npos)
            preview=ImPlot::GetCurrentContext()->Plots.GetByKey(ImHashStr("##details-preview",0,window->ID));
        IM_CHECK(preview!=nullptr);IM_CHECK_GT(preview->Items.GetItemCount(),0);
        IM_CHECK_GT(preview->PlotRect.GetWidth(),100.f);IM_CHECK_GT(preview->PlotRect.GetHeight(),100.f);
        IM_CHECK(preview->Axes[0].Range.Contains(1) && preview->Axes[0].Range.Contains(4));
        IM_CHECK(preview->Axes[3].Range.Contains(2) && preview->Axes[3].Range.Contains(8));
    });
    add("PL_34",true,[f](ImGuiTestContext* ctx) {
        f->session->document->SetValues(f->columns[1],std::vector<double>{1,3,99,99});ctx->Yield(3);
        auto* table=WorksheetTable();IM_CHECK(table!=nullptr);const auto a=Cell(*table,1,0),b=Cell(*table,1,1),target=Cell(*table,1,3);
        ctx->MouseMoveToPos(a);ctx->MouseClick();ctx->KeyDown(ImGuiMod_Shift);ctx->MouseMoveToPos(b);ctx->MouseClick();ctx->KeyUp(ImGuiMod_Shift);ctx->Yield(3);
        table=WorksheetTable();const float h=table->RowPosY2-table->RowPosY1;const auto handle=ImVec2(table->Columns[2].MaxX-10,b.y+h*.5f-4);
        const auto before=Values(*f);ctx->MouseMoveToPos(handle);ctx->MouseDown();ctx->MouseMoveToPos(target);ctx->Yield(4);
        IM_CHECK(WorkspaceTestAccess::Filling(*f->panel));IM_CHECK(Values(*f)==before);
        // The visible target text is generated by the same typed function as commit.
        IM_CHECK_NE(Item(ctx,"7##cell"),0u);ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"PL_34-preview.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
        ctx->MouseUp();ctx->Yield(3);IM_CHECK(!WorkspaceTestAccess::Filling(*f->panel));IM_CHECK_EQ(Values(*f)[3],7.);
    });
    add("PL_35",true,[f](ImGuiTestContext* ctx) {
        ctx->MenuClick("//##MainMenuBar/Column/Add New Columns...");ctx->Yield(3);ctx->ItemClick(Item(ctx,"OK"));ctx->Yield(3);
        IM_CHECK_NE(Item(ctx,"A(X)"),0u);IM_CHECK_NE(Item(ctx,"B(Y)"),0u);IM_CHECK_NE(Item(ctx,"C(Y)"),0u);
        auto* table=WorksheetTable();IM_CHECK(table!=nullptr);auto* book=UiWindow("Workbook:");IM_CHECK(book!=nullptr);
        IM_CHECK_LT(table->OuterRect.Min.y-book->WorkRect.Min.y,ImGui::GetFrameHeightWithSpacing()*2.2f);
    });
    add("PL_36",true,[f](ImGuiTestContext* ctx) {
        ctx->MenuClick("//##MainMenuBar/Column/Set Column Values...");ctx->Yield(4);auto* dialog=UiWindow("Set Values");IM_CHECK(dialog!=nullptr);IM_CHECK(!(dialog->Flags&ImGuiWindowFlags_Modal));
        ctx->WindowMove(dialog->ID,{640,70});ctx->Yield(3);ctx->ItemClick(Item(ctx,"A(X)"));ctx->Yield(3);
        IM_CHECK_EQ(WorkspaceTestAccess::Metadata(*f->panel),f->columns[0]);
        ctx->ItemClick(Item(ctx,"B(Y)"));ctx->Yield(3);IM_CHECK_EQ(WorkspaceTestAccess::Metadata(*f->panel),f->columns[1]);IM_CHECK(UiWindow("Set Values")!=nullptr);
    });
    add("PL_37",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto extra=doc.AddColumn(f->sheet);doc.SetValues(extra,std::vector<double>{3,6,9,12});ctx->Yield(3);
        auto windows=Application::Get().GetEditorLayer().GetWindows();if(windows->IsLocked())ctx->MenuClick("//##MainMenuBar/Window/Lock layout");
        DockDocuments(ctx,*f);ctx->MenuClick("//##MainMenuBar/Window/Tile vertically");ctx->Yield(5);FocusSheet(ctx,*f);ctx->Yield(3);ctx->KeyDown(ImGuiMod_Shift);ctx->ItemClick(Item(ctx,"C(Y)"));ctx->KeyUp(ImGuiMod_Shift);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);const auto before=f->session->document->project->children(layer).size();
        const auto icon=Item(ctx,"##plot-selection");IM_CHECK_NE(icon,0u);const auto& editor=f->session->plotEditors[layer];IM_CHECK(editor.surface.has_value());
        const auto target=ImVec2((editor.surface->dataMin.x+editor.surface->dataMax.x)*.5f,(editor.surface->dataMin.y+editor.surface->dataMax.y)*.5f);
        ctx->MouseMove(icon);ctx->MouseDown();ctx->MouseMoveToPos(target);ctx->Yield(3);IM_CHECK(ImGui::GetDragDropPayload()!=nullptr);ctx->MouseUp();ctx->Yield(5);
        IM_CHECK_EQ(f->session->document->project->children(layer).size(),before+2);
        std::set<pl::Id> sources;for(auto id:doc.project->children(layer))sources.insert(std::get<pl::Plot>(doc.project->object(id).data).y);IM_CHECK(sources.contains(extra));IM_CHECK(sources.contains(f->columns[1]));
    });
    add("PL_38",true,[f](ImGuiTestContext* ctx) {
        const auto before=Values(*f);const auto format=std::get<pl::Column>(f->session->document->project->object(f->columns[1]).data).display;
        ctx->ItemClick(Item(ctx,".0+##decimals"));ctx->Yield(3);auto changed=std::get<pl::Column>(f->session->document->project->object(f->columns[1]).data).display;
        IM_CHECK_EQ(changed.digits,1u);IM_CHECK_EQ(changed.mode,pl::DisplayMode::Decimal);IM_CHECK(Values(*f)==before);
        ctx->ItemClick(Item(ctx,".0-##decimals"));ctx->Yield(3);IM_CHECK_EQ(std::get<pl::Column>(f->session->document->project->object(f->columns[1]).data).display.digits,0u);IM_CHECK(Values(*f)==before);
    });
    add("PL_39",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->MenuClick("//##MainMenuBar/Graph/Plot Details...");ctx->Yield(3);ctx->ItemClick(Item(ctx,"Fill"));ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph),plot=f->session->document->project->children(layer).front();
        const auto original=f->session->document->project->series(plot).kind;ctx->ItemClick(Item(ctx,"###Fill area under curve"));ctx->Yield(3);
        ctx->ItemInputValue(Item(ctx,"###Baseline (Y units)"),1.f);ctx->Yield(3);const auto style=f->session->document->project->series(plot).style;
        IM_CHECK(style.fillUnderCurve);IM_CHECK_EQ(style.baseline,1.);IM_CHECK_EQ(f->session->document->project->series(plot).kind,original);
        auto snapshot=f->session->document->SnapshotGraph(f->graph);IM_CHECK_GT(snapshot->series.size(),1u);IM_CHECK(snapshot->series.front().chart.has_value());
        auto& doc=*f->session->document;const auto other=doc.AddColumn(f->sheet);doc.SetValues(other,std::vector<double>{1.5,1.5,1.5,1.5});doc.PlotColumns(f->sheet,{other},plot::SeriesKind::Line,f->graph);ctx->Yield(4);
        const auto otherPlot=doc.project->children(layer).back();Choose(ctx,Item(ctx,"###Fill to"),("Curve: "+doc.project->object(otherPlot).name).c_str());ctx->Yield(4);
        IM_CHECK_EQ(doc.project->series(plot).style.fillToSeries,std::to_string(otherPlot));snapshot=doc.SnapshotGraph(f->graph);IM_CHECK_EQ(snapshot->series.front().chart->paths.front().points.front()[1],1.5);
    });
    add("PL_40",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto c=doc.AddColumn(f->sheet);doc.SetValues(c,std::vector<double>{3,6,9,12});doc.PlotColumns(f->sheet,{c},plot::SeriesKind::Line,f->graph);
        FocusGraph(ctx,*f);ctx->Yield(4);const auto layer=pl::activeLayer(*doc.project,f->graph);auto& editor=f->session->plotEditors[layer];IM_CHECK(editor.legendRect.has_value());
        const auto& view=f->session->views[layer];IM_CHECK(view.legendLayout.has_value());
        const auto& layout=*view.legendLayout;const float scale=view.renderedDpi/72.f;
        const auto r=*editor.legendRect;const auto padding=std::get<pl::Layer>(doc.project->object(layer).data).spec.legend.paddingPt*scale;
        ctx->MouseMoveToPos({r[0]+padding+layout.cellWidthPt*scale*.5f,r[1]+padding+layout.rowHeightPt*scale*1.5f});ctx->MouseClick();ctx->Yield(3);
        IM_CHECK(!editor.selected.empty());const auto selected=std::stoull(editor.selected.front());IM_CHECK_EQ(std::get<pl::Plot>(doc.project->object(selected).data).y,c);
        ctx->MenuClick(R"(//##MainMenuBar/Analysis/Fit model \/ scientific analysis...)");ctx->Yield(4);IM_CHECK_EQ(doc.Workflow().panel.Recipe().yColumn,c);
    });
    add("PL_41",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;for(int n=4;n<40;++n)doc.ResizeRows(f->sheet);
        std::vector<double> x(40),y(40);for(int n=0;n<40;++n)x[n]=.1*n;doc.SetValues(f->columns[0],x);
        const char* menus[]={R"(Fit model \/ scientific analysis...)",R"(Global fit (shared \/ local)...)","Extrapolate (explicit range)...","Multi-peak fit..."};
        for(int i=0;i<4;++i) {
            for(int n=0;n<40;++n)y[n]=i==1?2*std::exp(.5*x[n]):i==3?10*std::exp(-.5*std::pow((x[n]-2)/.4,2)):2+3*x[n];doc.SetValues(f->columns[1],y);
            FocusGraph(ctx,*f);ctx->MenuClick((std::string("//##MainMenuBar/Analysis/")+menus[i]).c_str());ctx->Yield(4);IM_CHECK(UiWindow("Scientific analysis")!=nullptr);
            auto& workflow=doc.Workflow();auto recipe=workflow.panel.Recipe();recipe.autoPreview=false;
            if(i==2){recipe.settings.outputFrom=0;recipe.settings.outputTo=5;recipe.settings.acknowledgeExtrapolation=true;}
            if(i==1)recipe.globalInputs={{"second",f->sheet,f->columns[0],f->columns[1],0,{}}};
            if(i==3)for(auto& parameter:recipe.settings.parameters) {
                if(parameter.name=="peak1_height")parameter.start=8;
                else if(parameter.name=="peak1_center")parameter.start=2;
                else if(parameter.name=="peak1_sigma")parameter.start=.5;
            }
            workflow.panel.SetRecipe(std::move(recipe));ctx->Yield(3);
            if(i==1) {ctx->ItemClick(Item(ctx,"Check source mapping"));ctx->Yield(3);ctx->ItemClick(Item(ctx,"Run global fit"));}
            else ctx->ItemClick(Item(ctx,"Recalculate"));
            for(int frame=0;frame<1000 && workflow.analysis.Poll().stage==AnalysisStage::Running;++frame)ctx->Yield();
            IM_CHECK(workflow.analysis.Status().stage==AnalysisStage::PreviewReady);IM_CHECK(workflow.analysis.Status().preview!=nullptr);if(i==1)IM_CHECK(workflow.analysis.Status().preview->items.back().result->globalFit);
            workflow.panel.open=false;ctx->Yield(2);
        }
        FocusSheet(ctx,*f);ctx->MenuClick(R"(//##MainMenuBar/Analysis/Fit model \/ scientific analysis...)");ctx->Yield(3);IM_CHECK_EQ(doc.Workflow().panel.Recipe().worksheet,f->sheet);
    });
    add("PL_42",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->ItemClick(Item(ctx,ICON_FA_LAYER_GROUP));ctx->Yield(3);IM_CHECK_NE(Item(ctx,"###Active layer"),0u);ctx->PopupCloseAll();ctx->Yield(2);ctx->MenuClick("//##MainMenuBar/Graph/Legend...");ctx->Yield(4);IM_CHECK(UiWindow("Text Object - Legend")!=nullptr);
        ctx->ItemInput(Item(ctx,"###Legend text"));ctx->KeyCharsReplace(R"(\l(1) %(1) x^{2})");ctx->Yield(4);
        ctx->ItemClick(Item(ctx,"###Bold"));ctx->Yield(3);ctx->ItemClick(Item(ctx,"###Italic"));ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        const auto current=[&]{return std::get<pl::Layer>(f->session->document->project->object(layer).data).spec.legend;};
        IM_CHECK(!current().bold); // pltext1: the dialog edits a draft; nothing reaches the graph before Apply
        const auto depth=f->session->document->undo->GetUndoDepth();
        ctx->ItemClick(Item(ctx,"Apply"));ctx->Yield(4);IM_CHECK_EQ(f->session->document->undo->GetUndoDepth(),depth+1);
        const auto legend=current();
        IM_CHECK(legend.bold && legend.italic);IM_CHECK(legend.text.find("%(1)")!=std::string::npos);
        auto snapshot=f->session->document->SnapshotGraph(f->graph);IM_CHECK_EQ(snapshot->legendEntries.size(),1u);IM_CHECK(snapshot->legendEntries.front().label.find("x^{2}")!=std::string::npos);
        const auto path=std::filesystem::absolute("legend.plotlab");f->session->document->Save(path);const auto restored=pl::Project::load(path);IM_CHECK(std::get<pl::Layer>(restored.object(layer).data).spec.legend==legend);
        ctx->ItemClick(Item(ctx,"Cancel"));ctx->Yield(3);IM_CHECK(UiWindow("Text Object - Legend")==nullptr);IM_CHECK(current()==legend);
    });
    add("PL_43",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(4);const auto layer=pl::activeLayer(*f->session->document->project,f->graph);auto& editor=f->session->plotEditors[layer];IM_CHECK(editor.surface.has_value());
        const auto& view=f->session->views[layer];IM_CHECK(!view.frame.has_value());
        const auto frame=view.renderedFrame;IM_CHECK(frame.has_value());IM_CHECK_GT((*frame)[2],.75f);IM_CHECK_GT((*frame)[3],.75f);
        IM_CHECK(!std::get<pl::Layer>(f->session->document->project->object(layer).data).spec.legend.outside);
        const auto toolbar=ctx->ItemInfo(Item(ctx,">>##plot-overflow")),lock=ctx->ItemInfo(Item(ctx,"##lock"));IM_CHECK_LT(std::abs(toolbar.RectFull.Min.y-lock.RectFull.Min.y),2.f);
        const auto legend=editor.legendRect;IM_CHECK(legend.has_value());IM_CHECK_GE((*legend)[0],editor.surface->dataMin.x);IM_CHECK_LE((*legend)[2],editor.surface->dataMax.x+1);
    });

    add("PL_44",true,[f](ImGuiTestContext* ctx) {
        const auto topItem=[&](const char* label) {
            for(int i=GImGui->Windows.Size-1;i>=0;--i)if(auto* window=GImGui->Windows[i];window->Active && !std::string_view(window->Name).starts_with("##TOAST")) {
                ImGuiTestItemList items;ctx->GatherItems(&items,window->ID);
                for(const auto& item:items)if(std::string_view(item.DebugLabel)==label || (item.ParentID && item.ID==ImHashStr(label,0,item.ParentID)))return item.ID;
            }
            return ImGuiID{};
        };
        auto& doc=*f->session->document;FocusGraph(ctx,*f);ctx->MenuClick("//##MainMenuBar/Graph/Plot Details...");ctx->Yield(3);
        ctx->ItemClick(topItem("Line"));ctx->Yield(2);ctx->ItemClick(topItem("###Colour"));ctx->Yield(2);
        ctx->ItemClick(topItem("By Points"));ctx->Yield(3);
        const auto layer=pl::activeLayer(*doc.project,f->graph),curve=doc.project->children(layer).front();
        const char* modes[]={"Indexing","Direct RGB","Color Mapping","Y Value Plus-Minus","Y Value Color Mapping","Increment from N"};
        const auto colorOptions=topItem("###Color Options");
        for(int mode=0;mode<6;++mode){ctx->ItemClick(colorOptions);ctx->Yield();ctx->ItemClick(topItem(modes[mode]));ctx->Yield(3);IM_CHECK_EQ(int(std::get<pl::Plot>(doc.project->object(curve).data).style.pointColors[0].mode),mode+1);if(mode>=3)IM_CHECK_EQ(std::get<pl::Plot>(doc.project->object(curve).data).style.pointColors[0].column,0u);}
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"PL_44-ByPoints.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
        IM_CHECK_EQ(std::get<pl::Plot>(doc.project->object(curve).data).style.pointColors[0].mode,plot::PointColorMode::Increment);
        ctx->ItemClick(topItem("##edit-colors"));ctx->Yield(4);IM_CHECK(UiWindow("Build Colors")!=nullptr);
        auto& builder=f->session->plotEditors[layer].colorBuilder;const auto initial=builder.colors.size();
        ctx->ItemClick(topItem("Add"));ctx->Yield(3);IM_CHECK_EQ(builder.colors.size(),initial+1);
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK_EQ(builder.colors.size(),initial);IM_CHECK(doc.undo->Redo());ctx->Yield(3);IM_CHECK_EQ(builder.colors.size(),initial+1);
        ctx->ItemClick(topItem("Top"));ctx->Yield(3);IM_CHECK_EQ(builder.selected.front(),0);
        ctx->ItemInputValue(topItem("###HTML"),"#FF0000");ctx->Yield(2);ctx->ItemClick(topItem("Replace"));ctx->Yield(3);IM_CHECK_EQ(builder.colors[0],(plot::Color{1,0,0,1}));
        ctx->ItemClick(topItem("Eyedropper"));ctx->Yield(2);IM_CHECK(builder.picking);ctx->MouseMoveToPos({1345,749});ctx->MouseClick();ctx->Yield(2);IM_CHECK(!builder.picking);IM_CHECK_EQ(builder.current[3],1.f);
        ctx->ItemInputValue(topItem("###Name"),"PL44 owner palette");ctx->Yield(2);ctx->ItemClick(topItem("Save"));ctx->Yield(3);
        IM_CHECK(plot::DefaultPlotDefaults().colorLists.count("PL44 owner palette")==1);
        const auto& style=std::get<pl::Plot>(doc.project->object(curve).data).style;
        IM_CHECK_EQ(style.pointColors[0].colors.size(),initial+1);
        auto restored=pl::Project::fromJson(doc.project->toJson());IM_CHECK(restored.series(curve).style==doc.project->series(curve).style);
        const auto snapshot=doc.SnapshotGraph(f->graph);IM_CHECK_EQ(snapshot->series.front().style.pointColors[0].mode,plot::PointColorMode::Increment);
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"PL_44-BuildColors.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
        ctx->ItemClick(topItem("Close"));ctx->Yield(3);ctx->ItemClick(topItem("Symbol"));ctx->Yield(2);ctx->ItemClick(topItem("###Symbol fill"));ctx->Yield(2);ctx->ItemClick(topItem("By Points"));ctx->Yield(2);Choose(ctx,topItem("###Color Options"),"Y Value Color Mapping");ctx->Yield(3);
        IM_CHECK_EQ(std::get<pl::Plot>(doc.project->object(curve).data).style.pointColors[1].mode,plot::PointColorMode::YMapping);ctx->KeyPress(ImGuiKey_Escape);ctx->Yield(2);
        ctx->ItemClick(topItem("Fill"));ctx->Yield(2);ctx->ItemClick(topItem("###Fill area under curve"));ctx->Yield(2);ctx->ItemClick(topItem("###Fill colour"));ctx->Yield(2);ctx->ItemClick(topItem("By Points"));ctx->Yield(3);
        IM_CHECK_EQ(std::get<pl::Plot>(doc.project->object(curve).data).style.pointColors[2].mode,plot::PointColorMode::Increment);ctx->KeyPress(ImGuiKey_Escape);ctx->Yield(2);
    });
    add("PL_45",true,[f](ImGuiTestContext* ctx) {
        const auto capture=[&](const char* name){ctx->Yield(2);ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,name,IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());};
        capture("PL_45-Workbook.png");FocusGraph(ctx,*f);capture("PL_45-Graph.png");ctx->MenuClick("//##MainMenuBar/Graph/Plot Details...");ctx->Yield(3);ctx->ItemClick(Item(ctx,"Line"));ctx->Yield(2);
        const auto width=ctx->ItemInfo(Item(ctx,"###Width (pt)")),connect=ctx->ItemInfo(Item(ctx,"###Connect"));
        IM_CHECK_LT(std::abs(width.RectFull.Min.x-connect.RectFull.Min.x),1.f);
        IM_CHECK_LE(width.RectFull.GetHeight(),ImGui::GetFrameHeight());
        auto* details=UiWindow("Plot Details");IM_CHECK(details!=nullptr);IM_CHECK(ImRect(ImVec2(0,0),ImGui::GetIO().DisplaySize).Contains(details->Rect()));
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"PL_45-PlotDetails.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
        ctx->ItemClick(Item(ctx,"OK"));ctx->Yield(2);FocusSheet(ctx,*f);ctx->MenuClick("//##MainMenuBar/Column/Set Column Values...");ctx->Yield(3);
        auto* values=UiWindow("Set Values");IM_CHECK(values!=nullptr);const auto mode=ctx->ItemInfo(Item(ctx,"###Recalculate"));IM_CHECK_LE(mode.RectFull.GetHeight(),ImGui::GetFrameHeight());capture("PL_45-SetValues.png");
        ctx->WindowFocus(values->ID);ctx->KeyPress(ImGuiKey_Escape);ctx->Yield(3);FocusSheet(ctx,*f);ctx->MenuClick("//##MainMenuBar/Column/Properties...");ctx->Yield(3);IM_CHECK(UiWindow("Column Properties")!=nullptr);capture("PL_45-ColumnProperties.png");
        ctx->ItemClick(Item(ctx,"OK"));ctx->Yield(3);FocusSheet(ctx,*f);ctx->MenuClick(R"(//##MainMenuBar/Analysis/Fit model \/ scientific analysis...)");ctx->Yield(3);IM_CHECK(UiWindow("Scientific analysis")!=nullptr);capture("PL_45-Fit.png");
    });
    add("PL_46",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto before=doc.project->children(f->sheet);const auto depth=doc.undo->GetUndoDepth();
        WorkspaceTestAccess::Select(*f->panel,f->sheet,f->columns[0]);ctx->MenuClick("//##MainMenuBar/Column/Add New Columns...");ctx->Yield(3);
        IM_CHECK(UiWindow("Add columns")!=nullptr);ctx->ItemInput(ImHashStr("###Count",0,UiWindow("Add columns")->ID),ImGuiTestOpFlags_MoveToEdgeL);ctx->KeyCharsReplace("3");
        ctx->KeyPress(ImGuiKey_Tab);ctx->Yield(2);ctx->ItemClick(ImHashStr("OK",0,UiWindow("Add columns")->ID));ctx->Yield(3);
        auto columns=doc.project->children(f->sheet);IM_CHECK_EQ(columns.size(),before.size()+3);IM_CHECK_EQ(columns[0],before[0]);IM_CHECK_EQ(columns[4],before[1]);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK(doc.project->children(f->sheet)==before);
        const auto rows=std::get<pl::Worksheet>(doc.project->object(f->sheet).data).rows;WorkspaceTestAccess::CellSelect(*f->panel,f->sheet,f->columns[1],rows[1]);
        ctx->MenuClick("//##MainMenuBar/Worksheet/Add New Rows");ctx->Yield(3);IM_CHECK(UiWindow("Add rows")!=nullptr);
        ctx->ItemInput(ImHashStr("###Count",0,UiWindow("Add rows")->ID),ImGuiTestOpFlags_MoveToEdgeL);ctx->KeyCharsReplace("2");
        ctx->KeyPress(ImGuiKey_Tab);ctx->Yield(2);ctx->ItemClick(ImHashStr("OK",0,UiWindow("Add rows")->ID));ctx->Yield(3);
        const auto& after=std::get<pl::Worksheet>(doc.project->object(f->sheet).data).rows;IM_CHECK_EQ(after.size(),rows.size()+2);IM_CHECK_EQ(after[4],rows[2]);IM_CHECK_EQ(Values(*f)[4],6.);
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK(std::get<pl::Worksheet>(doc.project->object(f->sheet).data).rows==rows);
        ctx->MenuClick("//##MainMenuBar/Column/Add New Columns...");ctx->Yield(3);
    });
    // cmdtrace1: owner remarks are replayed from actions-<app>-<date>.log; LAP-44 needs the active layer on every line.
    add("CMDTRACE-01_AxisCheckboxAndLayerSelectionLogged",true,[f](ImGuiTestContext* ctx) {
        const auto trace=Application::Get().GetRuntimeServices().actionTrace.lock();IM_CHECK(trace!=nullptr);if(!trace)return;
        trace->SetEnabled(true);trace->Write("test","CMDTRACE-01");
        const auto file=trace->CurrentFile().Native();const auto start=std::filesystem::file_size(file);
        auto& doc=*f->session->document;FocusGraph(ctx,*f);ctx->Yield(3);
        ctx->ItemClick(Item(ctx,"##add-layer"));ctx->Yield(4);IM_CHECK_EQ(doc.project->children(f->graph).size(),2u);
        const auto layer=pl::activeLayer(*doc.project,f->graph);auto& editor=f->session->plotEditors[layer];
        ctx->ItemClick(Item(ctx,ICON_FA_BORDER_ALL),ImGuiMouseButton_Right);ctx->Yield(3);IM_CHECK(editor.axisDialog.has_value());
        ctx->ItemClick(Item(ctx,"##show"));ctx->Yield(3);ctx->ItemClick(Item(ctx,"OK"));ctx->Yield(3);
        const auto key="###Graph: "+std::to_string(doc.project->id())+":"+std::to_string(f->graph);
        for(auto* window:GImGui->Windows)if(window->Active && std::string_view(window->Name).ends_with(key))ctx->SetRef(window->ID);
        const auto first=Item(ctx,"1");IM_CHECK_NE(first,0u);ctx->ItemClick(first);ctx->Yield(4);ctx->SetRef("");
        IM_CHECK_EQ(pl::activeLayer(*doc.project,f->graph),doc.project->children(f->graph).front());trace->Write("test","after layer 1");
        std::ifstream in(file,std::ios::binary);in.seekg(static_cast<std::streamoff>(start));
        const std::string text{std::istreambuf_iterator<char>(in),std::istreambuf_iterator<char>()};
        ctx->LogInfo("%s",text.c_str());
        const auto grid=text.find("\tedit\tMajor grid show\t");IM_CHECK_NE(grid,std::string::npos);
        if(grid!=std::string::npos)IM_CHECK_NE(text.find("layer=2/2",grid),std::string::npos);
        const auto select=text.find("\tselect-layer\t");IM_CHECK_NE(select,std::string::npos);
        IM_CHECK_NE(text.find("\tclick\t"),std::string::npos);IM_CHECK_NE(text.find("\tfocus\t"),std::string::npos);
        IM_CHECK_NE(text.find("\ttest\tafter layer 1\t"),std::string::npos);if(select!=std::string::npos)IM_CHECK_NE(text.find("layer=1/2",select),std::string::npos);
    });
    add("PL_47",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;FocusGraph(ctx,*f);ctx->Yield(3);const auto layer=pl::activeLayer(*doc.project,f->graph);auto& editor=f->session->plotEditors[layer];
        const auto button=Item(ctx,ICON_FA_BORDER_ALL);IM_CHECK_NE(button,0u);ctx->ItemClick(button,ImGuiMouseButton_Right);ctx->Yield(3);
        IM_CHECK(editor.axisDialog.has_value());IM_CHECK_EQ(editor.axisSection,4);IM_CHECK_NE(Item(ctx,"##opacity"),0u);
        ctx->ItemClick(Item(ctx,"##show"));ctx->Yield(3);
        IM_CHECK(!std::get<pl::Layer>(doc.project->object(layer).data).spec.x.grid);
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"PL_47-Grids.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
        ctx->ItemClick(Item(ctx,"OK"));ctx->Yield(3);IM_CHECK(!editor.axisDialog.has_value());
        const auto old=std::get<pl::Layer>(doc.project->object(layer).data).spec;const auto depth=doc.undo->GetUndoDepth();ctx->ItemClick(Item(ctx,ICON_FA_BORDER_ALL));ctx->Yield(3);
        const auto& spec=std::get<pl::Layer>(doc.project->object(layer).data).spec;IM_CHECK(!spec.x.grid && !spec.y.grid);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK(std::get<pl::Layer>(doc.project->object(layer).data).spec==old);
    });

    add("PL_14_GSFIX1_SeparateCharactersEscape",true,[f](ImGuiTestContext* ctx) {
        auto* table=WorksheetTable();IM_CHECK(table!=nullptr);ctx->MouseMoveToPos(Cell(*table,1,0));ctx->MouseClick();ctx->Yield(2);
        ctx->KeyChars("4");ctx->Yield(3);ctx->KeyChars("2");ctx->Yield(2);ctx->KeyPress(ImGuiKey_Enter);ctx->Yield(3);
        IM_CHECK_EQ(Values(*f).front(),42.);
        ctx->KeyPress(ImGuiKey_F2);ctx->Yield(3);ctx->ItemInput(Item(ctx,"##value"));ctx->KeyCharsReplace("88");
        ctx->KeyPress(ImGuiKey_Escape);ctx->Yield(3);IM_CHECK_EQ(Item(ctx,"##value"),0u);IM_CHECK_EQ(Values(*f)[1],4.);
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"GSFIX1-cell-after.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
    });
    add("PL_09_GSFIX1_StaleLayoutToolbar",false,[f](ImGuiTestContext* ctx) {
        const auto* main=ImGui::GetMainViewport();auto* toolbar=UiWindow("##plotlab-app-toolbar");IM_CHECK(toolbar!=nullptr);
        ImGui::DockBuilderSetNodePos(main->ID,{main->Pos.x,toolbar->Pos.y});
        ImGui::DockBuilderSetNodeSize(main->ID,main->Size);ctx->Yield(5);
        auto* explorer=UiWindow("Project Explorer");IM_CHECK(explorer!=nullptr);
        IM_CHECK_GE(explorer->Pos.y,toolbar->Pos.y+toolbar->Size.y-1);
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"GSFIX1-toolbar-after.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
    });
    add("PL_30_GSFIX1_ArrangementPreservesExplorer",true,[f](ImGuiTestContext* ctx) {
        const auto second=f->session->document->AddGraph(f->session->document->project->root(),f->sheet,f->columns[0],f->columns[1]);
        f->session->RefreshWindows();ctx->Yield(5);DockDocuments(ctx,*f);
        auto* explorer=UiWindow("Project Explorer");IM_CHECK(explorer!=nullptr);const auto explorerDock=explorer->DockId;const auto width=explorer->Size.x;
        for(const auto* action:{"Tile horizontally","Tile vertically","Arrange as Grid"}) {
            ctx->MenuClick((std::string("//##MainMenuBar/Window/")+action).c_str());ctx->Yield(5);
            IM_CHECK_EQ(explorer->DockId,explorerDock);IM_CHECK_LT(std::abs(explorer->Size.x-width),2.f);
            int documents=0;std::set<ImGuiID> docks;
            for(const auto* window:GImGui->Windows)if(window->Active && window->DockNode &&
                (std::string_view(window->Name).find("Graph:")!=std::string_view::npos || std::string_view(window->Name).find("Workbook:")!=std::string_view::npos)) {
                ++documents;IM_CHECK(docks.insert(window->DockNode->ID).second);IM_CHECK_GE(window->Pos.x,explorer->Pos.x+explorer->Size.x-1);IM_CHECK_GT(window->Size.x,100.f);IM_CHECK_GT(window->Size.y,80.f);
            }
            IM_CHECK_EQ(documents,3);
        }
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"GSFIX1-arrangement-after.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
        ctx->MenuClick("//##MainMenuBar/Window/Cascade");ctx->Yield(5);IM_CHECK_EQ(explorer->DockId,explorerDock);
        int cascaded=0;
        for(const auto* window:GImGui->Windows)if(window->Active && (!(window->Flags&ImGuiWindowFlags_ChildWindow) || window->DockNode) &&
            (std::string_view(window->Name).find("Graph:")!=std::string_view::npos || std::string_view(window->Name).find("Workbook:")!=std::string_view::npos)) {
            ++cascaded;IM_CHECK(window->DockNode==nullptr);
        }
        IM_CHECK_EQ(cascaded,3);IM_CHECK(f->session->graphs.contains(second));
    });
    add("PL_06_GSFIX1_AnnotationEditAndDrag",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto layer=pl::activeLayer(*doc.project,f->graph);
        auto object=doc.project->object(layer);std::get<pl::Layer>(object.data).spec.annotations={{.1,.8,"Fit parameters",true}};
        doc.Execute(doc.project->change("Fit annotation fixture",{std::move(object)}));FocusGraph(ctx,*f);ctx->Yield(6);
        auto& editor=f->session->plotEditors[layer];IM_CHECK_EQ(editor.annotationRects.size(),1u);
        const auto bounds=f->session->views.at(layer).viewport;const auto depth=doc.undo->GetUndoDepth();const auto hit=editor.annotationRects.front();
        ctx->MouseMoveToPos({hit[0]+5,hit[1]+5});ctx->Yield(2);ctx->MouseDown();ctx->MouseMoveToPos({hit[0]+65,hit[1]+45});ctx->MouseUp();ctx->Yield(4);
        const auto moved=std::get<pl::Layer>(doc.project->object(layer).data).spec.annotations.front();IM_CHECK_GT(moved.x,.1);IM_CHECK_LT(moved.y,.8);
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);IM_CHECK(f->session->views.at(layer).viewport==bounds);
        const auto current=editor.annotationRects.front();ctx->MouseMoveToPos({current[0]+5,current[1]+5});ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(3);
        ctx->ItemClick(Item(ctx,"Annotations"));ctx->Yield(4);ctx->ItemClick(Item(ctx,"Annotation 1"));ctx->Yield(4);
        ctx->ItemInput(Item(ctx,"###Text"));ctx->KeyCharsReplace("Owner-edited fit parameters");ctx->KeyPress(ImGuiKey_Tab);ctx->Yield(3);ctx->PopupCloseAll();ctx->Yield(3);
        IM_CHECK_EQ(std::get<pl::Layer>(doc.project->object(layer).data).spec.annotations.front().text,"Owner-edited fit parameters");
        IM_CHECK(doc.undo->Undo());ctx->Yield(2);IM_CHECK_EQ(std::get<pl::Layer>(doc.project->object(layer).data).spec.annotations.front().text,"Fit parameters");
        IM_CHECK(doc.undo->Redo());ctx->Yield(2);
        const auto file=std::filesystem::absolute("gsfix1-annotation.plotlab");doc.Save(file);const auto saved=pl::Project::load(file);std::filesystem::remove(file);
        IM_CHECK_EQ(std::get<pl::Layer>(saved.object(layer).data).spec.annotations.front().text,"Owner-edited fit parameters");
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"GSFIX1-annotation-after.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
    });

    add("PL_07_GSFIX1_LegendPopupFitsClient",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(4);const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        const auto& editor=f->session->plotEditors.at(layer);IM_CHECK(editor.legendRect.has_value());const auto r=*editor.legendRect;
        ctx->MouseMoveToPos({(r[0]+r[2])*.5f,(r[1]+r[3])*.5f});ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(4);
        IM_CHECK(!GImGui->OpenPopupStack.empty());const auto* popup=GImGui->OpenPopupStack.back().Window;IM_CHECK(popup!=nullptr);
        const auto* viewport=popup->Viewport;IM_CHECK(viewport!=nullptr);
        IM_CHECK_GE(popup->Pos.x,viewport->WorkPos.x);IM_CHECK_GE(popup->Pos.y,viewport->WorkPos.y);
        IM_CHECK_LE(popup->Pos.x+popup->Size.x,viewport->WorkPos.x+viewport->WorkSize.x);
        IM_CHECK_LE(popup->Pos.y+popup->Size.y,viewport->WorkPos.y+viewport->WorkSize.y);
        const auto input=Item(ctx,"###Legend name");IM_CHECK_NE(input,0u);
        IM_CHECK_LE(ctx->ItemInfo(input).RectFull.Max.x,popup->WorkRect.Max.x+1);
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"GSFIX1-legend-popup-after.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
    });


    add("RDR-01_PointRow",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph),curve=p.children(layer).front();
        const auto rows=std::get<pl::Worksheet>(p.object(f->sheet).data).rows;
        FocusGraph(ctx,*f);const auto depth=doc.undo->GetUndoDepth();
        ReaderClick(ctx,*f,layer,2,4,true);
        IM_CHECK_EQ(p.selection().plot,curve);IM_CHECK(p.selection().rows==std::vector<pl::Id>{rows[1]});
        IM_CHECK_EQ(doc.ReaderReadout(layer).first.row,rows[1]);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth);
        ctx->ItemClick(Item(ctx,"Resume"));ctx->Yield(3);ReaderClick(ctx,*f,layer,3,6);
        IM_CHECK_EQ(doc.ReaderReadout(layer).first.row,rows[2]);
        ctx->MouseMoveToPos(ReaderPixel(*f,layer,3,6));ctx->MouseDown();ctx->MouseMoveToPos(ReaderPixel(*f,layer,2,4));ctx->Yield(2);ctx->MouseUp();ctx->Yield(3);
        IM_CHECK_EQ(doc.ReaderReadout(layer).first.row,rows[1]);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth);
        doc.Rename(curve,"Renamed source");ctx->Yield(3);IM_CHECK_EQ(doc.ReaderReadout(layer).first.name,"Renamed source");
        f->session->RefreshWindows();FocusGraph(ctx,*f);IM_CHECK_EQ(doc.ReaderReadout(layer).first.row,rows[1]);
        const auto style=ImGui::GetStyle();ctx->MouseMoveToPos({20,20});ctx->Yield(2);ObjectCapture(ctx,"RDR-01-dark-point-row.png");
        ImGui::StyleColorsLight();ctx->Yield(3);ObjectCapture(ctx,"RDR-01-light-point-row.png");ImGui::GetStyle()=style;
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("RDR-02_DeltaUnits",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph),curve=p.children(layer).front();
        doc.SetValues(f->columns[0],std::vector<double>{1,2,3,4});doc.SetValues(f->columns[1],std::vector<double>{1,4,9,16});
        for(auto pair:{std::pair{f->columns[0],"s"},std::pair{f->columns[1],"V"}}){pl::ColumnSettings s;s.column=pair.first;s.units=pair.second;doc.WorksheetCommand(s);}
        auto object=p.object(layer);std::get<pl::Layer>(object.data).spec.x.scale=plot::AxisScale::Log10;doc.Execute(p.change("Log reader",{object}));
        FocusGraph(ctx,*f);ctx->ItemClick(Item(ctx,"Reader"));ctx->Yield(4);const auto depth=doc.undo->GetUndoDepth();
        ReaderClick(ctx,*f,layer,2,4);ctx->ItemClick(Item(ctx,"B##cursor"));ctx->Yield(3);ReaderClick(ctx,*f,layer,3,9);
        auto r=doc.ReaderReadout(layer);IM_CHECK(r.deltaX.has_value());IM_CHECK(r.deltaY.has_value());IM_CHECK_EQ(*r.deltaX,1.);IM_CHECK_EQ(*r.deltaY,5.);
        const auto text=UiText(ctx);IM_CHECK(text.find("1 s")!=std::string::npos);IM_CHECK(text.find("5 V")!=std::string::npos);
        ctx->MouseMoveToPos({20,20});ctx->Yield(2);ObjectCapture(ctx,"RDR-02-log-delta.png");
        object=p.object(layer);auto& spec=std::get<pl::Layer>(object.data).spec;spec.x.scale=plot::AxisScale::Reciprocal;spec.x.range=std::array<double,2>{1,4};spec.x.rescale=plot::RescaleMode::Fixed;doc.Execute(p.change("Reciprocal reader",{object}));ctx->Yield(5);
        r=doc.ReaderReadout(layer);IM_CHECK_EQ(*r.deltaX,1.);IM_CHECK_EQ(*r.deltaY,5.);ObjectCapture(ctx,"RDR-02-reciprocal-delta.png");
        const auto maskedRow=std::get<pl::Worksheet>(p.object(f->sheet).data).rows[2];doc.SetMasks(f->columns[1],{false,false,true,false});ctx->Yield(3);
        IM_CHECK_EQ(doc.ReaderReadout(layer).second.status,pl::ReaderStatus::Masked);IM_CHECK(!doc.ReaderReadout(layer).deltaY);
        IM_CHECK_EQ(doc.graphViews.at(layer).reader.Points()[1].row,maskedRow);IM_CHECK(doc.undo->Undo());ctx->Yield(3);
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);IM_CHECK_EQ(doc.ReaderReadout(layer).first.curve,curve);IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("RDR-03_LinkedXFocus",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph),curve=p.children(layer).front();
        pl::ColumnSettings units;units.column=f->columns[0];units.units="s";doc.WorksheetCommand(units);
        const auto other=doc.AddLayer(f->graph,"Linked panel");doc.AddSeries(f->graph,f->sheet,f->columns[0],f->columns[1]);doc.ArrangeLayers(f->graph,2,false,false);
        plot::PlotEdit frame;frame.kind=plot::PlotEditKind::Frame;frame.frame={.18f,.13f,.64f,.78f};doc.EditPlot(layer,frame);doc.EditPlot(other,frame);
        const auto secondCurve=p.children(other).front();FocusGraph(ctx,*f);doc.ReaderMode(layer,true,0,true);ctx->Yield(5);
        const auto cursorDepth=doc.undo->GetUndoDepth();
        ReaderClick(ctx,*f,layer,2,4);ctx->ItemClick(Item(ctx,"B##cursor"));ctx->Yield(3);ReaderClick(ctx,*f,other,3,6);
        auto r=doc.ReaderReadout(layer);IM_CHECK_EQ(r.first.curve,curve);IM_CHECK_EQ(r.second.curve,secondCurve);IM_CHECK_EQ(*r.deltaX,1.);
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),cursorDepth);
        IM_CHECK(ReaderLine(*f,other,2,IM_COL32(240,130,20,255)));IM_CHECK(ReaderLine(*f,layer,3,IM_COL32(0,175,220,255)));
        const auto depth=doc.undo->GetUndoDepth();
        for(auto key:{layer,other})f->session->views.at(key).curvesColumn=true;ctx->Yield(3); // OWN1210-46: the N sidebar (Curves tab with Filter) is hidden by default
        const auto filter=Item(ctx,"###Filter");IM_CHECK_NE(filter,0u);ctx->ItemInput(filter);ctx->KeyCharsReplace("Y");ctx->Yield(3);IM_CHECK(ImGui::GetIO().WantTextInput);
        ctx->KeyPress(ImGuiKey_Escape);ctx->Yield(3);IM_CHECK(doc.graphViews.at(layer).reader.enabled);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth);
        ctx->MouseMoveToPos(ReaderPixel(*f,layer,2.5,5));ctx->MouseClick();ctx->Yield(2);
        GuiTests::ExecuteShortcut(ctx,Application::Get(),"Esc","plotlab.ui.reader_end");ctx->Yield(3);IM_CHECK(!doc.graphViews.at(layer).reader.enabled);
        IM_CHECK_EQ(doc.ReaderReadout(layer).first.row,r.first.row);f->session->views.at(other).curvesColumn=false;f->session->views.at(layer).curvesColumn=false;ctx->MouseMoveToPos({20,20});ctx->Yield(4);ReaderCapture(ctx,*f,layer,other,"RDR-03-dark-linked-x.png");
        const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(4);ReaderCapture(ctx,*f,layer,other,"RDR-03-light-linked-x.png");ImGui::GetStyle()=style;IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("GAD-20_RangeObjectLiveResizeAndUndo",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);auto& doc=*f->session->document;auto& w=doc.Workflow();const auto layer=pl::activeLayer(*doc.project,f->graph);
        WorkspaceTestAccess::AddRange(*f->panel,layer);ctx->Yield(6);const auto id=w.rangeId;
        IM_CHECK_EQ(std::get<pl::Layer>(doc.project->object(layer).data).ranges.size(),1u);
        IM_CHECK_NE(Item(ctx,"###From X"),0u);IM_CHECK_NE(Item(ctx,"Save result"),0u);
        auto range=pl::graphRange(*doc.project,layer,id);const auto lower=range.lower;const auto depth=doc.undo->GetUndoDepth();
        range.lower+=.05;w.SetRange(layer,range,2020,false);range.lower+=.05;w.SetRange(layer,range,2020,true);
        w.RunRange(layer,id);for(int frame=0;frame<1000 && w.PollRange().stage==AnalysisStage::Running;++frame)ctx->Yield();
        IM_CHECK_EQ(w.RangeAnalysis().Status().stage,AnalysisStage::PreviewReady);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        IM_CHECK(doc.undo->Undo());IM_CHECK_EQ(pl::graphRange(*doc.project,layer,id).lower,lower);IM_CHECK(doc.undo->Redo());ctx->Yield(4);
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"GAD-20-range.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
    });
    // Owner test 2026-12-10 (runs/owntest1210/remarks.md): remark number = test name.
    add("OWN1210_14_ReaderSnapsToNearestPoint",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        const auto rows=std::get<pl::Worksheet>(p.object(f->sheet).data).rows;
        FocusGraph(ctx,*f);ctx->ItemClick(Item(ctx,"Reader"));ctx->Yield(4);IM_CHECK(doc.graphViews.at(layer).reader.enabled);
        const auto depth=doc.undo->GetUndoDepth();
        auto pixel=ReaderPixel(*f,layer,2,4);pixel.y+=25; // 25 px from the point: the old 10 px pick missed silently.
        ctx->MouseMoveToPos(pixel);ctx->Yield(2);ctx->MouseClick();ctx->Yield(4);
        IM_CHECK_EQ(doc.ReaderReadout(layer).first.row,rows[1]);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth);
        ctx->ItemClick(Item(ctx,"B##cursor"));ctx->Yield(3);pixel=ReaderPixel(*f,layer,3,6);pixel.x-=30;
        ctx->MouseMoveToPos(pixel);ctx->Yield(2);ctx->MouseClick();ctx->Yield(4);
        IM_CHECK_EQ(doc.ReaderReadout(layer).second.row,rows[2]);
        ObjectCapture(ctx,"OWN1210-14-reader-nearest.png");
    });
    add("OWN1210_30_ReaderOriginKeys",true,[f](ImGuiTestContext* ctx) {
        // Owner 12-10 #30 (survey: like Origin): hover snaps without pinning, click pins, Left/Right walk the points, Up/Down change curve.
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        const auto second=doc.AddSeries(f->graph,f->sheet,f->columns[0],f->columns[0]);ctx->Yield(3);
        const auto rows=std::get<pl::Worksheet>(p.object(f->sheet).data).rows;const auto first=p.children(layer).front();
        FocusGraph(ctx,*f);ctx->ItemClick(Item(ctx,"Reader"));ctx->Yield(4);IM_CHECK(doc.graphViews.at(layer).reader.enabled);
        auto pixel=ReaderPixel(*f,layer,2,4);pixel.y-=25;
        ctx->MouseMoveToPos(pixel);ctx->Yield(4);ObjectCapture(ctx,"OWN1210-30-reader-hover.png");
        const auto hoverOnly=doc.ReaderReadout(layer).first.row;             // hovering shows the crosshair, it does not pin
        ctx->MouseClick();ctx->Yield(4);const auto clicked=doc.ReaderReadout(layer).first;
        ctx->KeyPress(ImGuiKey_RightArrow);ctx->Yield(4);const auto right=doc.ReaderReadout(layer).first;
        ctx->KeyPress(ImGuiKey_LeftArrow);ctx->Yield(2);ctx->KeyPress(ImGuiKey_LeftArrow);ctx->Yield(4);const auto left=doc.ReaderReadout(layer).first;
        ctx->KeyPress(ImGuiKey_RightArrow);ctx->Yield(2);ctx->KeyPress(ImGuiKey_RightArrow);ctx->Yield(2);
        ctx->KeyPress(ImGuiKey_DownArrow);ctx->Yield(4);const auto down=doc.ReaderReadout(layer).first;
        ObjectCapture(ctx,"OWN1210-30-reader-keys.png");
        IM_CHECK_EQ(hoverOnly,0u);
        IM_CHECK_EQ(clicked.row,rows[1]);IM_CHECK_EQ(clicked.curve,first);
        IM_CHECK_EQ(right.row,rows[2]);IM_CHECK_EQ(left.row,rows[0]);
        IM_CHECK_EQ(down.curve,second);IM_CHECK_EQ(down.row,rows[2]);                     // same X on the next curve
    });
    add("OWN1210_31_RangeGrabUnderOverlayLayer",true,[f](ImGuiTestContext* ctx) {
        // Owner 12-10 #31/#37: a range on a layer covered by another layer (Add Layer) was drawn but not grabbable; X range panel closed.
        auto& doc=*f->session->document;auto& w=doc.Workflow();auto& p=*doc.project;const auto base=pl::activeLayer(p,f->graph);
        FocusGraph(ctx,*f);WorkspaceTestAccess::AddRange(*f->panel,base,false);ctx->Yield(6);
        auto range=pl::graphRange(p,base,w.rangeId);range.lower=1.5;range.upper=3.5;w.SetRange(base,range);
        const auto overlay=doc.AddLayer(f->graph,"Overlay");w.rangeLayer=0;w.rangeId=0;ctx->Yield(6);   // panel closed, overlay layer on top
        IM_CHECK(UiWindow("X range")==nullptr || !UiWindow("X range")->Active);
        auto edge=ReaderPixel(*f,base,3.5,5);edge.x+=6;
        ctx->MouseMoveToPos(edge);ctx->Yield(2);ObjectCapture(ctx,"OWN1210-31-range-hover.png");
        ctx->MouseDown();ctx->MouseMoveToPos({edge.x+12,edge.y});ctx->Yield(2);ctx->MouseMoveToPos({edge.x+60,edge.y});ctx->Yield(2);ctx->MouseUp();ctx->Yield(4);
        const auto moved=pl::graphRange(p,base,range.id);
        w.rangeLayer=0;w.rangeId=0;ctx->Yield(4);                                                         // dragging reopens the X range panel; keep it off the grip
        auto grip=ReaderPixel(*f,base,(moved.lower+moved.upper)*.5,5);                                   // band grip: the orange dot at the top
        const auto* chart=GImPlot->Plots.GetByKey(f->session->plotEditors.at(base).surface->inputId);grip.y=chart->PlotRect.Min.y+14;
        ctx->MouseMoveToPos(grip);ctx->Yield(2);ctx->MouseDown();ctx->MouseMoveToPos({grip.x-12,grip.y});ctx->Yield(2);ctx->MouseMoveToPos({grip.x-40,grip.y});ctx->Yield(2);ctx->MouseUp();ctx->Yield(4);
        const auto band=pl::graphRange(p,base,range.id);
        IM_CHECK_GT(moved.upper,3.6);IM_CHECK_EQ(moved.lower,1.5);
        IM_CHECK_LT(band.lower,moved.lower-.05);IM_CHECK_LT(std::abs((band.upper-band.lower)-(moved.upper-moved.lower)),1e-6);
        IM_CHECK(std::get<pl::Layer>(p.object(overlay).data).active);                                     // grabbing the lower layer's range keeps the active layer
    });
    add("OWN1210_38_QuickFitExactWhileDragging",true,[f](ImGuiTestContext* ctx) {
        // Owner 12-10 #38: the Quick Fit result is exact and updates while the range edge is still held.
        FocusGraph(ctx,*f);auto& doc=*f->session->document;auto& w=doc.Workflow();const auto layer=pl::activeLayer(*doc.project,f->graph);
        WorkspaceTestAccess::AddRange(*f->panel,layer,true);ctx->Yield(6);
        auto range=pl::graphRange(*doc.project,layer,w.rangeId);range.lower=1.5;range.upper=3.5;w.SetRange(layer,range);ctx->Yield(4);
        for(const char* title:{"X range","Quick Fit","Gadgets"})if(auto* panel=UiWindow(title))ctx->WindowCollapse(panel->ID,true);ctx->Yield(3); // the panel floats over the graph on a 1366x768 test screen
        auto edge=ReaderPixel(*f,layer,3.5,5);edge.x+=3;const auto target=ReaderPixel(*f,layer,4.2,5);
        ctx->MouseMoveToPos(edge);ctx->Yield(2);ctx->MouseDown();ctx->MouseMoveToPos({edge.x+12,edge.y});ctx->Yield(2);ctx->MouseMoveToPos({target.x,edge.y});
        const auto usedPoints=[&]{return w.RangePreview() && !w.RangePreview()->items.empty()?w.RangePreview()->items[0].result->usedPoints:std::size_t{0};};
        for(int frame=0;frame<600 && (frame<6 || w.RangeAnalysis().Status().stage==AnalysisStage::Running || usedPoints()!=3);++frame)ctx->Yield(); // mouse still held
        const auto status=w.RangeAnalysis().Status();const auto used=usedPoints();
        ObjectCapture(ctx,"OWN1210-38-live-fit.png");
        ctx->MouseUp();ctx->Yield(4);for(const char* title:{"X range","Quick Fit","Gadgets"})if(auto* panel=UiWindow(title))ctx->WindowCollapse(panel->ID,false);
        IM_CHECK(status.exact);IM_CHECK(status.stage==AnalysisStage::PreviewReady);IM_CHECK_EQ(used,3u);          // x = 2, 3, 4 inside [1.5, 4.2]
        IM_CHECK(status.message.find("release")==std::string::npos);
    });
    add("OWN1210_47_GraphViewAndShapeUndo",true,[f](ImGuiTestContext* ctx) {
        // Owner 12-10 #47: Ctrl+Z / Ctrl+Y for graph actions. A wheel-zoom burst is ONE undo step; Undo restores the view, Redo the zoom.
        // Shapes undo as one step too. Edit > Undo/Redo is the same command as Ctrl+Z/Ctrl+Y (Core keymap; the test engine cannot inject GLFW keys).
        auto& doc=*f->session->document;auto& p=*doc.project;FocusGraph(ctx,*f);const auto layer=pl::activeLayer(p,f->graph);ctx->Yield(3);
        const auto* chart=GImPlot->Plots.GetByKey(f->session->plotEditors.at(layer).surface->inputId);IM_CHECK(chart!=nullptr);
        IM_CHECK(f->session->views.at(layer).viewport.has_value());
        const auto width=[&]{const auto& v=*f->session->views.at(layer).viewport;return v.maxX-v.minX;};
        const auto before=width();const auto depth=doc.undo->GetUndoDepth();
        ctx->MouseMoveToPos(chart->PlotRect.GetCenter());ctx->Yield(2);ctx->MouseWheelY(1);ctx->Yield(2);ctx->MouseWheelY(1);ctx->Yield(2);
        ctx->SleepNoSkip(.8f,1.f/30);ctx->Yield(4);
        const auto zoomed=width();IM_CHECK_LT(zoomed,before*.99);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        ctx->MenuClick("//##MainMenuBar/Edit/Undo");ctx->Yield(5);IM_CHECK_LT(std::abs(width()-before),before*1e-6);
        ctx->MenuClick("//##MainMenuBar/Edit/Redo");ctx->Yield(5);IM_CHECK_LT(std::abs(width()-zoomed),zoomed*1e-6);
        const auto shapes=[&]{return std::get<pl::Layer>(p.object(layer).data).spec.annotations.size();};const auto count=shapes();
        plot::PlotEdit arrow;arrow.kind=plot::PlotEditKind::Annotation;arrow.annotationAppend=true;
        arrow.annotation.kind=plot::Annotation::Kind::Arrow;arrow.annotation.plotRelative=true;arrow.annotation.x=.2;arrow.annotation.y=.2;arrow.annotation.x2=.6;arrow.annotation.y2=.6;
        f->session->plotEditors.at(layer).pending.push_back(arrow);ctx->Yield(4);IM_CHECK_EQ(shapes(),count+1);
        ctx->MenuClick("//##MainMenuBar/Edit/Undo");ctx->Yield(4);IM_CHECK_EQ(shapes(),count);
        ctx->MenuClick("//##MainMenuBar/Edit/Redo");ctx->Yield(4);IM_CHECK_EQ(shapes(),count+1);
    });
    add("OWN1211_60_ToolbarInsertAxes",true,[f](ImGuiTestContext* ctx) {
        // Owner 12-11 #60: Origin New Layer (Axes) buttons on the 2D Graphs toolbar; each one adds one layer in one undo step.
        auto& doc=*f->session->document;auto& p=*doc.project;FocusGraph(ctx,*f);ctx->Yield(3);
        const auto base=pl::activeLayer(p,f->graph);const auto layers=p.children(f->graph).size();
        struct Case{const char* id;bool top,right,left,bottom,linkX,linkY,offset;};
        for(const Case c:{Case{"##add-layer-top-x",true,false,false,false,false,true,false},Case{"##add-layer-top-x-right-y",true,true,false,false,false,false,false},
                          Case{"##add-layer-offset-left-y",false,false,true,false,true,false,true},Case{"##add-layer-offset-right-y",false,true,false,false,true,false,true},
                          Case{"##add-layer-bottom-x-right-y",false,true,false,true,false,false,true}}) {
            FocusGraph(ctx,*f);ctx->Yield(2);const auto depth=doc.undo->GetUndoDepth();
            IM_CHECK_NE(Item(ctx,c.id),0u);ctx->ItemClick(Item(ctx,c.id));ctx->Yield(4);
            IM_CHECK_EQ(p.children(f->graph).size(),layers+1);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
            const auto added=pl::activeLayer(p,f->graph);IM_CHECK_NE(added,base);const auto& l=std::get<pl::Layer>(p.object(added).data);
            IM_CHECK_EQ(l.spec.top.has_value() && l.spec.top->visible,c.top);IM_CHECK_EQ(l.spec.right.has_value() && l.spec.right->visible,c.right);
            IM_CHECK_EQ(l.spec.y.visible,c.left);IM_CHECK_EQ(l.spec.x.visible,c.bottom);
            IM_CHECK_EQ(l.sharedX==base,c.linkX);IM_CHECK_EQ(l.sharedY==base,c.linkY);
            const float offset=c.left?l.spec.y.positionOffsetPt:c.bottom?l.spec.x.positionOffsetPt:c.right?l.spec.right->positionOffsetPt:0.f;IM_CHECK_EQ(offset>0,c.offset);
            IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK_EQ(p.children(f->graph).size(),layers);
        }
        const auto topBefore=std::get<pl::Layer>(p.object(base).data).spec.top;const auto depth=doc.undo->GetUndoDepth();
        ctx->ItemClick(Item(ctx,"##toggle-top-axis"));ctx->Yield(3);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        const auto topAfter=std::get<pl::Layer>(p.object(base).data).spec.top;IM_CHECK(topAfter.has_value());
        IM_CHECK_NE(topBefore.has_value() && topBefore->visible,topAfter->visible);
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK(std::get<pl::Layer>(p.object(base).data).spec.top==topBefore);
    });
    add("OWN1210_49_InsertGraphIntoGraph",true,[f](ImGuiTestContext* ctx) {
        // Owner 12-10 #49: Add Inset Graph (empty layer) and Merge Graph (copy of another graph as an inset) from the 2D Graphs toolbar.
        auto& doc=*f->session->document;auto& p=*doc.project;FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layers=p.children(f->graph).size();
        IM_CHECK_NE(Item(ctx,ICON_FA_WINDOW_RESTORE "##add-inset"),0u);ctx->ItemClick(Item(ctx,ICON_FA_WINDOW_RESTORE "##add-inset"));ctx->Yield(4);
        IM_CHECK_EQ(p.children(f->graph).size(),layers+1);const auto inset=pl::activeLayer(p,f->graph);
        IM_CHECK(p.children(inset).empty());IM_CHECK_LT(std::get<pl::Layer>(p.object(inset).data).frame[2],.5);
        const auto other=doc.PlotColumns(f->sheet,{f->columns[1]},plot::SeriesKind::Scatter);ctx->Yield(3);
        FocusGraph(ctx,*f);ctx->Yield(3);ctx->MenuClick("//##MainMenuBar/Graph/Merge Graph...");ctx->Yield(3); // same command as the toolbar button
        IM_CHECK_NE(Item(ctx,(p.object(other).name+"###merge"+std::to_string(other)).c_str()),0u);
        ctx->ItemClick(Item(ctx,(p.object(other).name+"###merge"+std::to_string(other)).c_str()));ctx->Yield(4);
        IM_CHECK_EQ(p.children(f->graph).size(),layers+2);IM_CHECK_EQ(p.children(p.children(f->graph).back()).size(),1u);
        IM_CHECK(p.objects().contains(other));
        ctx->MenuClick("//##MainMenuBar/Edit/Undo");ctx->Yield(4);IM_CHECK_EQ(p.children(f->graph).size(),layers+1);
    });
    add("OWN1210_40_FitGadgetOwnerSequence",true,[f](ImGuiTestContext* ctx) {
        // Owner 12-10 #40: right-click > Gadgets > Fit, choose curve, drag both edges and the band with the result changing during the
        // drag, Ctrl+Z undoes one whole gesture, two gadgets on one layer, Open in Analysis keeps the chosen curve, a saved report stays.
        auto& doc=*f->session->document;auto& w=doc.Workflow();auto& p=*doc.project;
        doc.AddSeries(f->graph,f->sheet,f->columns[1],f->columns[0]);ctx->Yield(3);                   // a second curve with its own name
        FocusGraph(ctx,*f);const auto layer=pl::activeLayer(p,f->graph);ctx->Yield(3);
        const auto curveOne=p.children(layer).front(),second=p.children(layer).back();IM_CHECK(pl::legendLabel(p,curveOne)!=pl::legendLabel(p,second));
        const auto fits=[&]{std::vector<pl::Id> out;for(const auto& r:std::get<pl::Layer>(p.object(layer).data).ranges)if(r.linearFit)out.push_back(r.id);return out;};
        const auto* chart=GImPlot->Plots.GetByKey(f->session->plotEditors.at(layer).surface->inputId);IM_CHECK(chart!=nullptr);
        ctx->MouseMoveToPos({chart->PlotRect.Max.x-30,chart->PlotRect.Max.y-30});ctx->Yield(2);ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(3);
        IM_CHECK_NE(Item(ctx,"Gadgets"),0u);ctx->ItemClick(Item(ctx,"Gadgets"));ctx->Yield(2);
        IM_CHECK_NE(Item(ctx,"Fit"),0u);ctx->ItemClick(Item(ctx,"Fit"));ctx->Yield(6);
        IM_CHECK_EQ(fits().size(),1u);const auto first=fits()[0];IM_CHECK_EQ(w.rangeId,first);IM_CHECK(UiWindow("Gadgets")!=nullptr);
        auto range=pl::graphRange(p,layer,first);IM_CHECK_EQ(range.curves.size(),1u);
        range.curves={curveOne};range.lower=1.5;range.upper=3.5;w.SetRange(layer,range);ctx->Yield(4);
        for(int frame=0;frame<600 && w.RangeAnalysis(first).Status().stage==AnalysisStage::Running;++frame)ctx->Yield();
        if(auto* panel=UiWindow("Gadgets"))ctx->WindowCollapse(panel->ID,true);ctx->Yield(3); // the window floats over the graph on a 1366x768 test screen
        const auto used=[&]{const auto preview=w.RangePreview(first);return preview && !preview->items.empty()?preview->items[0].result->usedPoints:std::size_t{0};};
        const auto depth=doc.undo->GetUndoDepth();
        auto edge=ReaderPixel(*f,layer,3.5,5);edge.x+=3;const auto target=ReaderPixel(*f,layer,4.2,5);
        ctx->MouseMoveToPos(edge);ctx->Yield(2);ctx->MouseDown();ctx->MouseMoveToPos({edge.x+12,edge.y});ctx->Yield(2);ctx->MouseMoveToPos({target.x,edge.y});
        for(int frame=0;frame<600 && (frame<6 || used()!=3);++frame)ctx->Yield();                       // mouse still held
        const auto usedDuringDrag=used();ctx->MouseUp();ctx->Yield(4);
        IM_CHECK_EQ(usedDuringDrag,3u);IM_CHECK_GT(pl::graphRange(p,layer,first).upper,4.);
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);                                                   // one undo step for the whole gesture
        auto low=ReaderPixel(*f,layer,1.5,5);low.x-=3;
        ctx->MouseMoveToPos(low);ctx->Yield(2);ctx->MouseDown();ctx->MouseMoveToPos({low.x-12,low.y});ctx->Yield(2);ctx->MouseMoveToPos({ReaderPixel(*f,layer,1.2,5).x,low.y});ctx->Yield(2);ctx->MouseUp();ctx->Yield(4);
        IM_CHECK_LT(pl::graphRange(p,layer,first).lower,1.4);
        const auto beforeBand=pl::graphRange(p,layer,first);
        auto grip=ReaderPixel(*f,layer,(beforeBand.lower+beforeBand.upper)*.5,5);grip.y=chart->PlotRect.Min.y+14;
        ctx->MouseMoveToPos(grip);ctx->Yield(2);ctx->MouseDown();ctx->MouseMoveToPos({grip.x-12,grip.y});ctx->Yield(2);ctx->MouseMoveToPos({grip.x-30,grip.y});ctx->Yield(2);ctx->MouseUp();ctx->Yield(4);
        const auto band=pl::graphRange(p,layer,first);
        IM_CHECK_LT(band.lower,beforeBand.lower-.02);IM_CHECK_LT(std::abs((band.upper-band.lower)-(beforeBand.upper-beforeBand.lower)),1e-6);
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);                                                       // Ctrl+Z: the band move as one step
        IM_CHECK_EQ(pl::graphRange(p,layer,first).lower,beforeBand.lower);IM_CHECK_EQ(pl::graphRange(p,layer,first).upper,beforeBand.upper);
        if(auto* panel=UiWindow("Gadgets"))ctx->WindowCollapse(panel->ID,false);ctx->Yield(3);
        auto both=pl::graphRange(p,layer,first);both.curves={curveOne,second};w.SetRange(layer,both);ctx->Yield(4);  // choose curves, then the one Analysis takes
        Choose(ctx,Item(ctx,"###Analysis curve"),("\""+pl::legendLabel(p,second)+"\"").c_str());ctx->Yield(3);
        ctx->ItemClick(Item(ctx,"+ Fit"));ctx->Yield(6);
        IM_CHECK_EQ(fits().size(),2u);const auto two=fits()[1];IM_CHECK_EQ(w.rangeId,two);
        for(int frame=0;frame<600 && w.RangeAnalysis(two).Status().stage==AnalysisStage::Running;++frame)ctx->Yield();
        IM_CHECK(w.RangePreview(first)!=nullptr);IM_CHECK(w.RangePreview(two)!=nullptr);                // both gadgets keep their own result
        ctx->ItemClick(Item(ctx,(pl::graphRange(p,layer,first).name+"###gadget-"+std::to_string(first)).c_str()));ctx->Yield(4);
        IM_CHECK_EQ(w.rangeId,first);
        ctx->ItemClick(Item(ctx,"Open in Analysis"));ctx->Yield(4);
        IM_CHECK_EQ(w.panel.Recipe().graphCurve,second);IM_CHECK_EQ(w.panel.Recipe().settings.xTo,pl::graphRange(p,layer,first).upper);
        IM_CHECK(!fits().empty() && fits()[0]==first);                                                   // the gadget stays
        w.panel.open=false;ctx->Yield(3);
        ctx->ItemClick(Item(ctx,"Save result"));for(int frame=0;frame<1000 && w.PollRange().stage==AnalysisStage::Running;++frame)ctx->Yield();
        IM_CHECK_EQ(w.RangeAnalysis(first).Status().stage,AnalysisStage::Accepted);
        const auto reports=w.RangeAnalysis(first).Status().outputWorksheets;IM_CHECK(!reports.empty());
        std::map<pl::Id,pl::Values> saved;for(auto id:reports)for(auto col:p.children(id))if(std::holds_alternative<pl::Column>(p.object(col).data))saved[col]=std::get<pl::Column>(p.object(col).data).values();
        auto again=pl::graphRange(p,layer,first);again.lower=1;again.upper=4;w.SetRange(layer,again);w.RunRange(layer,first);
        for(int frame=0;frame<600 && w.RangeAnalysis(first).Status().stage==AnalysisStage::Running;++frame)ctx->Yield();w.PollRange();ctx->Yield(3);
        const auto same=[](const pl::Values& a,const pl::Values& b){  // NaN-aware: a 2-point fit has a NaN standard error
            const auto* x=std::get_if<std::vector<double>>(&a);const auto* y=std::get_if<std::vector<double>>(&b);if(!x || !y)return a==b;
            return x->size()==y->size() && std::equal(x->begin(),x->end(),y->begin(),[](double u,double v){return u==v || (std::isnan(u) && std::isnan(v));});};
        for(const auto& [id,values]:saved)if(!same(std::get<pl::Column>(p.object(id).data).values(),values)){ctx->LogError("report column changed: %s / %s",p.object(p.object(id).parent).name.c_str(),p.object(id).name.c_str());IM_CHECK(false);}  // the saved report is not touched by later drags
        ObjectCapture(ctx,"OWN1210-40-fit-gadgets.png");
    });
    add("OWN1210_10_RemoveLayer",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto base=pl::activeLayer(p,f->graph);
        bool kept=false;try{doc.RemoveLayer(base);}catch(const std::invalid_argument&){kept=true;}IM_CHECK(kept); // the last layer stays
        const auto overlay=doc.AddLayer(f->graph,"Overlay");ctx->Yield(3);IM_CHECK_EQ(pl::activeLayer(p,f->graph),overlay);
        IM_CHECK_EQ(std::get<pl::Layer>(p.object(overlay).data).sharedX,base);
        FocusGraph(ctx,*f);IM_CHECK(doc.commands->Execute(CommandID{"plotlab.ui.layers"}));ctx->Yield(3);
        const auto button=Item(ctx,"Remove layer");IM_CHECK_NE(button,0u);ctx->ItemClick(button);ctx->Yield(3);
        IM_CHECK_EQ(p.children(f->graph).size(),1u);IM_CHECK(!p.objects().contains(overlay));IM_CHECK_EQ(pl::activeLayer(p,f->graph),base);
        IM_CHECK(doc.undo->Undo());ctx->Yield(2);IM_CHECK_EQ(p.children(f->graph).size(),2u);
        ctx->PopupCloseAll();doc.RemoveLayer(base);ctx->Yield(3);      // links to the removed layer are cut, the survivor is active
        IM_CHECK_EQ(p.children(f->graph).size(),1u);IM_CHECK_EQ(std::get<pl::Layer>(p.object(overlay).data).sharedX,0u);
        IM_CHECK(std::get<pl::Layer>(p.object(overlay).data).active);IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("OWN1210_12_RangeEdgeWideGrab",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);auto& doc=*f->session->document;auto& w=doc.Workflow();const auto layer=pl::activeLayer(*doc.project,f->graph);
        WorkspaceTestAccess::AddRange(*f->panel,layer,false);ctx->Yield(6);
        auto range=pl::graphRange(*doc.project,layer,w.rangeId);range.lower=1.5;range.upper=3.5;w.SetRange(layer,range);ctx->Yield(4);
        if(auto* panel=UiWindow("X range"))ctx->WindowCollapse(panel->ID,true);ctx->Yield(3); // the floating X range panel covers the graph on a 1366x768 test screen
        auto edge=ReaderPixel(*f,layer,3.5,5);edge.x+=9;              // 9 px off the edge: stock DragLineX grabbed only 4 px (upper edge: the X range panel may float over the left part)
        ctx->MouseMoveToPos(edge);ctx->Yield(2);ObjectCapture(ctx,"OWN1210-12-range-hover.png");
        ctx->MouseDown();ctx->MouseMoveToPos({edge.x+12,edge.y});ctx->Yield(2);ctx->MouseMoveToPos({edge.x+60,edge.y});ctx->Yield(2);ctx->MouseUp();ctx->Yield(4);
        if(auto* panel=UiWindow("X range"))ctx->WindowCollapse(panel->ID,false); // collapse state outlives the test: restore before any check
        IM_CHECK_GT(pl::graphRange(*doc.project,layer,w.rangeId).upper,3.6);IM_CHECK_EQ(pl::graphRange(*doc.project,layer,w.rangeId).lower,1.5);
        ObjectCapture(ctx,"OWN1210-12-range-grab.png");
    });
    add("OWN1210_11_SymbolsAboveLineInCurveMenu",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph),curve=p.children(layer).front();
        FocusGraph(ctx,*f);ctx->Yield(4);const auto& editor=f->session->plotEditors.at(layer);IM_CHECK(editor.legendRect.has_value());const auto r=*editor.legendRect;
        ctx->MouseMoveToPos({(r[0]+r[2])*.5f,(r[1]+r[3])*.5f});ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(4);
        IM_CHECK(!p.series(curve).style.symbolsAboveLine);
        const auto box=Item(ctx,"###Symbols above line");IM_CHECK_NE(box,0u);ctx->ItemClick(box);ctx->Yield(4);
        IM_CHECK(p.series(curve).style.symbolsAboveLine);
        ObjectCapture(ctx,"OWN1210-11-symbols-above-line.png");
    });
    add("OWN1210_04_StripsDoNotCoverAxes",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(6);
        const auto* tools=OverlayWindow("##tools-overlay");const auto* types=OverlayWindow("##plot-types-overlay");
        IM_CHECK(tools!=nullptr);IM_CHECK(types!=nullptr);
        const ImGuiWindow* page=nullptr;for(auto* window:GImGui->Windows)if(window->Active && (window->Flags&ImGuiWindowFlags_ChildWindow) && std::string_view(window->Name).find("##layer")!=std::string_view::npos && window->RootWindow==tools->RootWindow)page=window;
        IM_CHECK(page!=nullptr);
        IM_CHECK_LE(tools->Pos.x+tools->Size.x,page->Pos.x+1);         // the tool strip sits left of the page (tick labels inside the page)
        IM_CHECK_LE(page->Pos.y+page->Size.y,types->Pos.y+1);          // the plot-type strip sits below the page
        ObjectCapture(ctx,"OWN1210-04-strip-padding.png");
    });
    // Owner 12-10 #46: Blender-like N sidebar: N over the graph toggles it, it overlays the page (no reflow), four category tabs.
    add("OWN1210_46_NSidebarOverlayTabsAndKey",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        FocusGraph(ctx,*f);ctx->Yield(5);
        auto& view=f->session->views[layer];auto& editor=f->session->plotEditors[layer];
        view.curvesColumn=false;ctx->Yield(3);
        IM_CHECK(editor.dataRect.has_value() && editor.legendCanvas.has_value());
        const auto r=*editor.dataRect;const auto page=*editor.legendCanvas;
        ctx->MouseMoveToPos({r[0]+(r[2]-r[0])*.25f,(r[1]+r[3])*.5f});ctx->Yield(2);
        ctx->KeyPress(ImGuiKey_N);ctx->Yield(4);IM_CHECK(view.curvesColumn);
        IM_CHECK(editor.sidebarRect.has_value());
        IM_CHECK_LT(std::abs((*editor.legendCanvas)[2]-page[2]),1.f);                  // the page keeps its width under the overlay
        IM_CHECK_LT(std::abs((*editor.sidebarRect)[2]-page[2]),2.f);                   // the sidebar hugs the right edge of the graph area
        for(std::uint8_t tab=0;tab<4;++tab){view.sidebarTab=tab;ctx->Yield(3);IM_CHECK_EQ(view.sidebarTab,tab);IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);}
        view.sidebarTab=0;ctx->Yield(3);ObjectCapture(ctx,"OWN1210-46-sidebar.png");
        ctx->KeyPress(ImGuiKey_N);ctx->Yield(4);IM_CHECK(!view.curvesColumn);
    });
    // Owner 12-10 #29 / #6: drawn objects and texts can be selected, moved, resized and edited with the Pointer.
    add("OWN1210_29_ShapesAndTextEditable",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        FocusGraph(ctx,*f);ctx->Yield(4);auto& editor=f->session->plotEditors[layer];
        const auto notes=[&]()->const std::vector<plot::Annotation>&{return std::get<pl::Layer>(p.object(layer).data).spec.annotations;};
        const auto first=notes().size();
        // Rectangle in the empty upper-left part (the curve rises from bottom-left to top-right).
        const auto a=ReaderPixel(*f,layer,1.3,7.2),b=ReaderPixel(*f,layer,2.0,6.0);
        doc.SetTool(layer,plot::PlotTool::Rectangle);ctx->Yield(4);
        ctx->MouseMoveToPos(a);ctx->Yield(2);ctx->MouseDown(0);ctx->MouseMoveToPos(b);ctx->Yield(2);ctx->MouseUp(0);ctx->Yield(5);
        IM_CHECK_EQ(notes().size(),first+1);
        IM_CHECK(doc.graphViews.at(layer).reader.tool==plot::PlotTool::Pointer); // like Origin: back to Pointer after drawing
        IM_CHECK(editor.shapeSelected.has_value() && *editor.shapeSelected==first);
        ctx->KeyPress(ImGuiKey_Escape);ctx->Yield(3);editor.shapeSelected.reset();
        // A click inside the rectangle (not on its edge) selects it.
        ctx->MouseMoveToPos({(a.x+b.x)*.5f,(a.y+b.y)*.5f});ctx->Yield(2);ctx->MouseClick(0);ctx->Yield(4);
        IM_CHECK(editor.shapeSelected.has_value() && *editor.shapeSelected==first);
        ObjectCapture(ctx,"OWN1210-29-rect-selected.png");
        // The (x2,y) corner handle resizes: right edge and top edge follow, the opposite corner stays.
        const auto before=notes()[first];const auto depth=doc.undo->GetUndoDepth();
        const ImVec2 corner{b.x,a.y};
        ctx->MouseMoveToPos(corner);ctx->Yield(2);ctx->MouseDown(0);ctx->MouseMoveToPos({corner.x+40,corner.y-20});ctx->Yield(2);ctx->MouseUp(0);ctx->Yield(4);
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        IM_CHECK(notes()[first].x2>before.x2);IM_CHECK(notes()[first].y>before.y);
        IM_CHECK_EQ(notes()[first].x,before.x);IM_CHECK_EQ(notes()[first].y2,before.y2);
        // Text from the Text tool (data anchored): click selects it, drag moves it, the properties edit its text.
        doc.SetTool(layer,plot::PlotTool::Text);ctx->Yield(3);
        const auto t=ReaderPixel(*f,layer,3.2,3.0);ctx->MouseMoveToPos(t);ctx->Yield(2);ctx->MouseClick(0);ctx->Yield(3);
        IM_CHECK(editor.inlineEdit.has_value());ctx->KeyCharsReplace("Note");ctx->KeyPress(ImGuiKey_Enter);ctx->Yield(5);
        IM_CHECK_EQ(notes().size(),first+2);const auto text=first+1;
        doc.EndReader();ctx->Yield(4);editor.shapeSelected.reset();
        const plot::InlineTextTarget* target=nullptr;for(const auto& candidate:editor.inlineTargets)if(candidate.annotation && candidate.index==text)target=&candidate;
        IM_CHECK(target!=nullptr);if(!target)return; // data-anchored text needs an inline target on page layers (was missing: not selectable / editable)
        const ImVec2 inside{(target->rect[0]+target->rect[2])*.5f,(target->rect[1]+target->rect[3])*.5f};
        ctx->MouseMoveToPos(inside);ctx->Yield(2);ctx->MouseClick(0);ctx->Yield(4);
        IM_CHECK(editor.shapeSelected.has_value() && *editor.shapeSelected==text);
        const auto placed=notes()[text];
        ctx->Sleep(.6f);ctx->MouseMoveToPos(inside);ctx->Yield(2);ctx->MouseDown(0);ctx->MouseMoveToPos({inside.x+40,inside.y+30});ctx->Yield(2);ctx->MouseUp(0);ctx->Yield(4);
        IM_CHECK(notes()[text].x>placed.x);IM_CHECK(notes()[text].y<placed.y);IM_CHECK_EQ(notes()[text].text,std::string("Note"));
        editor.shapePropertiesRequest=true;ctx->Yield(4);
        const auto field=Item(ctx,"###Text");IM_CHECK_NE(field,0u);ctx->ItemInputValue(field,"Peak A");ctx->Yield(4);
        IM_CHECK_EQ(notes()[text].text,std::string("Peak A"));
        ObjectCapture(ctx,"OWN1210-29-text-properties.png");
        ctx->KeyPress(ImGuiKey_Escape);ctx->Yield(3);ctx->PopupCloseAll();ctx->Yield(3);
        // Double click edits the data-anchored text in place.
        std::optional<ImVec2> again;for(const auto& candidate:editor.inlineTargets)if(candidate.annotation && candidate.index==text)again=ImVec2{(candidate.rect[0]+candidate.rect[2])*.5f,(candidate.rect[1]+candidate.rect[3])*.5f};
        IM_CHECK(again.has_value());if(!again)return;
        ctx->Sleep(.6f);ctx->MouseMoveToPos(*again);ctx->Yield(2);ctx->MouseDoubleClick(0);ctx->Yield(4);
        IM_CHECK(editor.inlineEdit.has_value());ctx->KeyPress(ImGuiKey_Escape);ctx->Yield(3);
    });
    // Owner 12-10 #42 (LaTeX): `$...$` in graph text is typeset; the hit box follows the formula, not the source string.
    add("OWN1210_42L_MathTextInGraph",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        FocusGraph(ctx,*f);ctx->Yield(4);auto& editor=f->session->plotEditors[layer];
        const auto notes=[&]()->const std::vector<plot::Annotation>&{return std::get<pl::Layer>(p.object(layer).data).spec.annotations;};
        const auto first=notes().size();const std::string source="$\\frac{dJ}{dV}$ at $\\int_a^b$";
        doc.SetTool(layer,plot::PlotTool::Text);ctx->Yield(3);
        ctx->MouseMoveToPos(ReaderPixel(*f,layer,1.4,7.0));ctx->Yield(2);ctx->MouseClick(0);ctx->Yield(3);
        IM_CHECK(editor.inlineEdit.has_value());ctx->KeyCharsReplace(source.c_str());ctx->KeyPress(ImGuiKey_Enter);ctx->Yield(5);
        IM_CHECK_EQ(notes().size(),first+1);IM_CHECK_EQ(notes()[first].text,source);
        doc.EndReader();ctx->Yield(4);
        const plot::InlineTextTarget* target=nullptr;for(const auto& candidate:editor.inlineTargets)if(candidate.annotation && candidate.index==first)target=&candidate;
        IM_CHECK(target!=nullptr);if(!target)return;
        const float shown=target->rect[2]-target->rect[0],raw=ImGui::GetFont()->CalcTextSizeA(target->fontPx,FLT_MAX,0,source.c_str()).x;
        IM_CHECK_LT(shown,raw*.8f); // typeset formula, much narrower than the LaTeX source
        ObjectCapture(ctx,"OWN1210-42L-math-text.png");
    });
    // Owner 12-11 #59 (pltext1): one Origin Text Object dialog for legend, axis titles and text. Tabs; formatting buttons wrap
    // the selection or insert at the caret; Apply = one undo step, Cancel keeps the last Apply; Apply to Layer copies style
    // only; save / reopen keeps it; the 1:1 preview is the graph's own picture (same metrics, size and renderer).
    add("OWN1211_59_TextObjectTabs",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        FocusGraph(ctx,*f);ctx->Yield(4);auto& editor=f->session->plotEditors[layer];
        const auto spec=[&]()->const plot::PlotSpec&{return std::get<pl::Layer>(p.object(layer).data).spec;};
        const auto index=spec().annotations.size();
        plot::PlotEdit add;add.kind=plot::PlotEditKind::Annotation;add.annotationAppend=true;add.annotation={.5,.92,"Title"};add.annotation.plotRelative=true;
        doc.EditPlot(layer,add);ctx->Yield(4);IM_CHECK_EQ(spec().annotations.size(),index+1);
        using Target=plot::PlotEditorState::TextObjectTarget;using Kind=plot::PlotEditorState::TextObjectKind;
        editor.textObject=Target{Kind::Annotation,plot::AxisSide::Bottom,index};ctx->Yield(4);
        auto* window=UiWindow("Text Object - Text");IM_CHECK(window!=nullptr);if(!window)return;ctx->SetRef(window);
        for(const char* tab:{"Text","Frame","Position","Programming"})IM_CHECK_NE(Item(ctx,tab),0u);
        IM_CHECK_EQ(Item(ctx,"Symbol"),0u); // legend only
        const auto& draft=[&]()->const std::string&{return editor.textDraft->annotation.text;};
        ctx->ItemInput(Item(ctx,"###Note text"));ctx->KeyCharsReplace("J sc");ctx->Yield(2);
        ctx->KeyPress(ImGuiMod_Shift|ImGuiKey_LeftArrow,2);ctx->Yield(2); // select "sc"
        ctx->ItemClick(Item(ctx,"x\xE2\x82\x82##fmt-sub"));ctx->Yield(4);IM_CHECK_EQ(draft(),std::string("J \\-(sc)")); // selection wrapped
        ctx->ItemClick(Item(ctx,"\xCE\xB1\xCE\xB2##fmt-greek"));ctx->Yield(4);IM_CHECK_EQ(draft(),std::string("J \\-(sc)\\g(a)")); // caret after the last insert
        ctx->ItemInput(Item(ctx,"###Note text"));ctx->KeyPress(ImGuiKey_Home);ctx->Yield(2);
        ctx->ItemClick(Item(ctx,"x\xC2\xB2##fmt-sup"));ctx->Yield(4);IM_CHECK_EQ(draft(),std::string("\\+(2)J \\-(sc)\\g(a)")); // inserted at the caret
        IM_CHECK_EQ(spec().annotations[index].text,std::string("Title")); // nothing live before Apply
        ctx->ItemClick(Item(ctx,"Frame"));ctx->Yield(3);ctx->ItemClick(Item(ctx,"###Border"));ctx->Yield(2);
        auto depth=doc.undo->GetUndoDepth();
        ctx->ItemClick(Item(ctx,"Apply"));ctx->Yield(4);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        IM_CHECK(spec().annotations[index].box.border);IM_CHECK_EQ(spec().annotations[index].text,draft());
        ctx->ItemClick(Item(ctx,"Text"));ctx->Yield(3);ctx->ItemClick(Item(ctx,"###Italic"));ctx->Yield(2);IM_CHECK(editor.textDraft->annotation.italic);
        ctx->ItemClick(Item(ctx,"Cancel"));ctx->Yield(4);
        IM_CHECK(!editor.textObject.has_value());IM_CHECK(!spec().annotations[index].italic);IM_CHECK(spec().annotations[index].box.border);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        // Axis title, Apply to Layer: style only (bold), never text or positions of the other objects.
        const auto legendText=spec().legend.text;const auto x=spec().annotations[index].x,y=spec().annotations[index].y;const auto noteText=spec().annotations[index].text;
        editor.textObject=Target{Kind::AxisTitle,plot::AxisSide::Bottom,0};ctx->Yield(4);
        window=UiWindow("Text Object - Axis Title");IM_CHECK(window!=nullptr);if(!window)return;ctx->SetRef(window);
        ctx->ItemClick(Item(ctx,"###Bold"));ctx->Yield(2);Choose(ctx,Item(ctx,"###Apply to"),"Layer (all text objects)");ctx->Yield(3);
        depth=doc.undo->GetUndoDepth();ctx->ItemClick(Item(ctx,"Apply"));ctx->Yield(4);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        IM_CHECK(spec().x.title.bold);IM_CHECK(spec().legend.bold);IM_CHECK(spec().annotations[index].bold);
        IM_CHECK_EQ(spec().legend.text,legendText);IM_CHECK_EQ(spec().annotations[index].text,noteText);IM_CHECK_EQ(spec().annotations[index].x,x);IM_CHECK_EQ(spec().annotations[index].y,y);
        // Preview at 1:1: the graph's own metrics and pixel size through the same RenderPlot path.
        ctx->ItemClick(Item(ctx,"Actual size (1:1)"));ctx->Yield(4);
        IM_CHECK_EQ(editor.textPreviewMetrics.pixelsPerPoint,editor.graphMetrics.pixelsPerPoint);
        IM_CHECK_EQ(editor.textPreviewSize.x,std::floor(editor.graphSize.x));IM_CHECK_EQ(editor.textPreviewSize.y,std::floor(editor.graphSize.y));
        ObjectCapture(ctx,"OWN1211-59-text-object.png");
        Choose(ctx,Item(ctx,"###Apply to"),"This object");ctx->ItemClick(Item(ctx,"Actual size (1:1)"));ctx->Yield(2);
        ctx->ItemClick(Item(ctx,"OK"));ctx->Yield(4);IM_CHECK(!editor.textObject.has_value());
        const auto path=std::filesystem::absolute("text-object.plotlab");doc.Save(path);const auto restored=pl::Project::load(path);
        const auto& reopened=std::get<pl::Layer>(restored.object(layer).data).spec;
        IM_CHECK(reopened.annotations.at(index)==spec().annotations[index]);IM_CHECK(reopened.x.title==spec().x.title);IM_CHECK(reopened.legend==spec().legend);
    });
    // Owner 12-10 #33 (survey: all four Origin selection behaviours).
    add("OWN1210_33a_CurveClickSelectsPointAndDetails",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        FocusGraph(ctx,*f);ctx->Yield(4);auto& editor=f->session->plotEditors[layer];
        const auto key=plot::SeriesKey(pl::legendLabel(p,p.children(layer).front())+"###"+std::to_string(p.children(layer).front()));
        ctx->MouseMoveToPos(ReaderPixel(*f,layer,2.5,5));ctx->Yield(2);ctx->MouseClick(0);ctx->Yield(4); // on the line between two points
        IM_CHECK_EQ(editor.graphSelection,key);IM_CHECK(!editor.selectedPoint.has_value());
        ObjectCapture(ctx,"OWN1210-33a-curve-selected.png");
        ctx->Sleep(.6f);ctx->MouseMoveToPos(ReaderPixel(*f,layer,3,6));ctx->Yield(2);ctx->MouseClick(0);ctx->Yield(4); // second click: one point
        IM_CHECK(editor.selectedPoint.has_value());IM_CHECK_EQ(editor.selectedPoint->point,2u);
        ObjectCapture(ctx,"OWN1210-33a-point-selected.png");
        ctx->Sleep(.6f);ctx->MouseMoveToPos(ReaderPixel(*f,layer,1.3,7.5));ctx->Yield(2);ctx->MouseClick(0);ctx->Yield(4); // nothing there: clears
        IM_CHECK(editor.graphSelection.empty());
        ctx->Sleep(.6f);ctx->MouseMoveToPos(ReaderPixel(*f,layer,2.5,5));ctx->Yield(2);ctx->MouseDoubleClick(0);ctx->Yield(4);
        IM_CHECK(editor.details);IM_CHECK_EQ(editor.graphSelection,key);
        editor.details=false;ctx->Yield(3);
    });
    add("OWN1210_33b_ClickEmptySelectsLayerWithHandles",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        FocusGraph(ctx,*f);ctx->Yield(4);auto& editor=f->session->plotEditors[layer];
        ctx->MouseMoveToPos(ReaderPixel(*f,layer,1.3,7.5));ctx->Yield(2);ctx->MouseClick(0);ctx->Yield(4);
        IM_CHECK(editor.frameGesture.selected);IM_CHECK(!editor.layoutLocked);
        ObjectCapture(ctx,"OWN1210-33b-layer-selected.png");
    });
    add("OWN1210_33c_AxisAndLegendSelectAndOpenDialogs",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        FocusGraph(ctx,*f);ctx->Yield(4);auto& editor=f->session->plotEditors[layer];IM_CHECK(editor.dataRect.has_value());
        const auto r=*editor.dataRect;const ImVec2 axis{(r[0]+r[2])*.5f,r[3]+6};
        ctx->MouseMoveToPos(axis);ctx->Yield(2);ctx->MouseClick(0);ctx->Yield(4);
        IM_CHECK(editor.selectedAxis.has_value() && *editor.selectedAxis==plot::AxisSide::Bottom);
        ObjectCapture(ctx,"OWN1210-33c-axis-selected.png");
        ctx->Sleep(.6f);ctx->MouseDoubleClick(0);ctx->Yield(4);
        IM_CHECK(editor.axisDialog.has_value() && *editor.axisDialog==plot::AxisSide::Bottom);
        editor.axisDialog.reset();ctx->Yield(3);ctx->PopupCloseAll();ctx->Yield(2);
        IM_CHECK(editor.legendRect.has_value());const auto l=*editor.legendRect;
        ctx->Sleep(.6f);ctx->MouseMoveToPos({(l[0]+l[2])*.5f,(l[1]+l[3])*.5f});ctx->Yield(2);ctx->MouseClick(0);ctx->Yield(4);
        IM_CHECK(editor.legendSelected);
        ctx->Sleep(.6f);ctx->MouseDoubleClick(0);ctx->Yield(4);IM_CHECK(editor.legendDialog);
        editor.legendDialog=false;ctx->Yield(3);
    });
    add("OWN1210_33d_DataSelectorSelectsPoints",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        FocusGraph(ctx,*f);ctx->Yield(4);auto& editor=f->session->plotEditors[layer];
        IM_CHECK(doc.commands->Execute(CommandID{"plotlab.ui.tool_select"}));ctx->Yield(3);
        IM_CHECK(doc.graphViews.at(layer).reader.tool==plot::PlotTool::DataSelector);
        const auto depth=doc.undo->GetUndoDepth();
        ctx->MouseMoveToPos(ReaderPixel(*f,layer,1.6,3.0));ctx->Yield(2);ctx->MouseDown(0);ctx->MouseMoveToPos(ReaderPixel(*f,layer,3.4,7.0));ctx->Yield(2);ctx->MouseUp(0);ctx->Yield(5);
        IM_CHECK_EQ(editor.dataSelection.size(),1u);
        if(editor.dataSelection.size()==1)IM_CHECK(editor.dataSelection.front().second==(std::vector<std::size_t>{1,2}));
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth); // selection is view state, not an edit
        ObjectCapture(ctx,"OWN1210-33d-data-selector.png");
        FocusGraph(ctx,*f);ctx->KeyPress(ImGuiKey_Escape);ctx->Yield(4);IM_CHECK(editor.dataSelection.empty());
        doc.EndReader();ctx->Yield(3);
    });
    // Owner 12-10 round 6 (#41-#51), fork G.
    add("OWN1210_41_ShapePropertiesWideEnough",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        FocusGraph(ctx,*f);ctx->Yield(4);auto& editor=f->session->plotEditors[layer];
        const auto a=ReaderPixel(*f,layer,1.3,7.2),b=ReaderPixel(*f,layer,2.0,6.0);
        doc.SetTool(layer,plot::PlotTool::Arrow);ctx->Yield(4);
        ctx->MouseMoveToPos(a);ctx->Yield(2);ctx->MouseDown(0);ctx->MouseMoveToPos(b);ctx->Yield(2);ctx->MouseUp(0);ctx->Yield(5);
        IM_CHECK(editor.shapeSelected.has_value());editor.shapePropertiesRequest=true;ctx->Yield(5);
        IM_CHECK(!GImGui->OpenPopupStack.empty());if(GImGui->OpenPopupStack.empty())return;
        const auto* popup=GImGui->OpenPopupStack.back().Window;IM_CHECK(popup!=nullptr);if(!popup)return;
        IM_CHECK_GE(popup->Size.x,ImGui::CalcTextSize("Automatic colour").x+ImGui::GetFontSize()*9);
        ObjectCapture(ctx,"OWN1210-41-arrow-properties.png");ctx->PopupCloseAll();ctx->Yield(3);
    });
    add("OWN1210_51_AddRowsPopupWideEnough",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto rows=std::get<pl::Worksheet>(doc.project->object(f->sheet).data).rows;
        WorkspaceTestAccess::CellSelect(*f->panel,f->sheet,f->columns[1],rows[1]);
        ctx->MenuClick("//##MainMenuBar/Worksheet/Add New Rows");ctx->Yield(5);auto* window=UiWindow("Add rows");IM_CHECK(window!=nullptr);if(!window)return;
        IM_CHECK_GE(window->Size.x,ImGui::CalcTextSize("Count").x+ImGui::GetFontSize()*9);
        ObjectCapture(ctx,"OWN1210-51-add-rows.png");ctx->ItemClick(ImHashStr("Cancel",0,window->ID));ctx->Yield(3);
    });
    add("OWN1210_43_ObjectManagerDeleteMenuAndKey",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(4);auto& doc=*f->session->document;const auto layer=pl::activeLayer(*doc.project,f->graph);
        const auto before=doc.project->children(layer);IM_CHECK_GE(before.size(),1u);const auto curve=before.front();const auto depth=doc.undo->GetUndoDepth();
        ctx->ItemClick(ObjectItem(layer,curve,"##curve"),ImGuiMouseButton_Right);ctx->Yield(3);ctx->ItemClick(Item(ctx,"Delete"));ctx->Yield(5);
        IM_CHECK_EQ(doc.project->children(layer).size(),before.size()-1);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        IM_CHECK(doc.undo->Undo());ctx->Yield(4);IM_CHECK(doc.project->children(layer)==before);
        ctx->ItemClick(ObjectItem(layer,curve,"##curve"));ctx->Yield(3);ctx->KeyPress(ImGuiKey_Delete);ctx->Yield(5);
        IM_CHECK_EQ(doc.project->children(layer).size(),before.size()-1);
        IM_CHECK(doc.undo->Undo());ctx->Yield(4);IM_CHECK(doc.project->children(layer)==before);
        // The X range node: right-click Delete.
        auto& w=doc.Workflow();WorkspaceTestAccess::AddRange(*f->panel,layer);ctx->Yield(5);
        const auto ranges=std::get<pl::Layer>(doc.project->object(layer).data).ranges.size();IM_CHECK_GE(ranges,1u);
        const auto range=pl::graphRange(*doc.project,layer,w.rangeId);
        ctx->ItemClick(Item(ctx,range.name.c_str()),ImGuiMouseButton_Right);ctx->Yield(3);ctx->ItemClick(Item(ctx,"Delete"));ctx->Yield(5);
        IM_CHECK_EQ(std::get<pl::Layer>(doc.project->object(layer).data).ranges.size(),ranges-1);
        IM_CHECK(doc.undo->Undo());ctx->Yield(4);
    });
    add("OWN1210_44_GraphObjectsCopyPasteDuplicate",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        FocusGraph(ctx,*f);ctx->Yield(4);auto& editor=f->session->plotEditors[layer];
        const auto notes=[&]()->const std::vector<plot::Annotation>&{return std::get<pl::Layer>(p.object(layer).data).spec.annotations;};
        const auto first=notes().size();const auto a=ReaderPixel(*f,layer,1.3,7.2),b=ReaderPixel(*f,layer,2.0,6.0);
        doc.SetTool(layer,plot::PlotTool::Rectangle);ctx->Yield(4);
        ctx->MouseMoveToPos(a);ctx->Yield(2);ctx->MouseDown(0);ctx->MouseMoveToPos(b);ctx->Yield(2);ctx->MouseUp(0);ctx->Yield(5);
        IM_CHECK_EQ(notes().size(),first+1);IM_CHECK(editor.shapeSelected.has_value());
        FocusGraph(ctx,*f);ctx->Yield(2);editor.shapeSelected=first;
        // Copy/Paste/Duplicate are app keymap commands (Core key events), not ImGui polling: run them as the keymap would.
        GuiTests::ExecuteShortcut(ctx,Application::Get(),"Ctrl+C","plotlab.ui.copy");ctx->Yield(3);GuiTests::ExecuteShortcut(ctx,Application::Get(),"Ctrl+V","plotlab.ui.paste");ctx->Yield(5);
        IM_CHECK_EQ(notes().size(),first+2);if(notes().size()<first+2)return;
        IM_CHECK(notes()[first+1].kind==plot::Annotation::Kind::Rectangle);IM_CHECK_GT(notes()[first+1].x,notes()[first].x); // offset down-right
        IM_CHECK(editor.shapeSelected.has_value() && *editor.shapeSelected==first+1);
        GuiTests::ExecuteShortcut(ctx,Application::Get(),"Ctrl+D","plotlab.ui.add_columns");ctx->Yield(5);IM_CHECK_EQ(notes().size(),first+3);
        ObjectCapture(ctx,"OWN1210-44-copies.png");
        for(int i=0;i<3;++i){IM_CHECK(doc.undo->Undo());ctx->Yield(2);}
        IM_CHECK_EQ(notes().size(),first);
    });
    add("OWN1210_48_DoubleClickCurveOpensItsStyle",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);const auto curve=p.children(layer).front();
        FocusGraph(ctx,*f);ctx->Yield(4);auto& editor=f->session->plotEditors[layer];editor.details=false;editor.selected.clear();editor.graphSelection.clear();
        ctx->Sleep(.6f);ctx->MouseMoveToPos(ReaderPixel(*f,layer,2.5,5));ctx->Yield(2);ctx->MouseDoubleClick(0);ctx->Yield(6);
        IM_CHECK(editor.details);IM_CHECK_EQ(editor.detailsLevel,2);IM_CHECK_EQ(editor.detailsNode,curve);
        IM_CHECK(editor.detailsCheckpoint!=nullptr); // the Plot Details window opened on that curve
        ObjectCapture(ctx,"OWN1210-48-curve-style.png");ctx->ItemClick(Item(ctx,"OK"));ctx->Yield(3);
    });
    add("OWN1210_42F_CtrlShiftAngleStepsFont",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        FocusGraph(ctx,*f);ctx->Yield(4);auto& editor=f->session->plotEditors[layer];
        const auto& spec=[&]()->const plot::PlotSpec&{return std::get<pl::Layer>(p.object(layer).data).spec;};
        ctx->MouseMoveToPos(ReaderPixel(*f,layer,1.5,5));ctx->MouseClick();ctx->Yield(3); // the graph takes keyboard focus on a click, as the owner selects an axis
        const float before=spec().x.labels.fontSizePt,title=spec().x.title.fontSizePt;editor.selectedAxis=plot::AxisSide::Bottom;editor.selectedAxisTitle=false;
        ctx->KeyPress(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_Period);ctx->Yield(4);
        IM_CHECK_GT(spec().x.labels.fontSizePt,before);IM_CHECK_EQ(spec().x.title.fontSizePt,title); // LAP-37: tick labels only
        ctx->KeyPress(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_Comma);ctx->Yield(4);
        IM_CHECK(doc.undo->Undo());IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK_EQ(spec().x.labels.fontSizePt,before);editor.selectedAxis.reset();
    });
    add("OWN1210_54_GraphSelectionFollowsCurveSelection",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);const auto curve=p.children(layer).front();
        FocusGraph(ctx,*f);ctx->Yield(4);auto& editor=f->session->plotEditors[layer];
        ctx->Sleep(.6f);ctx->MouseMoveToPos(ReaderPixel(*f,layer,2.5,5));ctx->Yield(2);ctx->MouseClick(0);ctx->Yield(4);
        IM_CHECK_EQ(editor.graphSelection,std::to_string(curve));
        // Change Plot To Line keeps the selection (as in Origin) ...
        plot::PlotEdit kind;kind.kind=plot::PlotEditKind::Kind;kind.seriesKind=plot::SeriesKind::Line;kind.sourceLayer=layer;kind.series={std::to_string(curve)};editor.pending.push_back(kind);ctx->Yield(4);
        ObjectCapture(ctx,"OWN1210-54-line-selected.png");
        // ... but another active plot (Object Manager / legend selection) drops the markers.
        ctx->ItemClick(ObjectItem(0,0,"##graph-node"));ctx->Yield(4);
        editor.selected.clear();ctx->Yield(4);IM_CHECK(editor.graphSelection.empty());IM_CHECK(!editor.selectedPoint.has_value());
        ObjectCapture(ctx,"OWN1210-54-cleared.png");IM_CHECK(doc.undo->Undo());ctx->Yield(3);
    });
    add("OWN1210_55_ShapeLineStyle",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        FocusGraph(ctx,*f);ctx->Yield(4);auto& editor=f->session->plotEditors[layer];
        const auto notes=[&]()->const std::vector<plot::Annotation>&{return std::get<pl::Layer>(p.object(layer).data).spec.annotations;};
        const auto a=ReaderPixel(*f,layer,1.3,7.2),b=ReaderPixel(*f,layer,2.0,6.0);
        doc.SetTool(layer,plot::PlotTool::Line);ctx->Yield(4);
        ctx->MouseMoveToPos(a);ctx->Yield(2);ctx->MouseDown(0);ctx->MouseMoveToPos(b);ctx->Yield(2);ctx->MouseUp(0);ctx->Yield(5);
        IM_CHECK(editor.shapeSelected.has_value());if(!editor.shapeSelected)return;const auto index=*editor.shapeSelected;const auto depth=doc.undo->GetUndoDepth();
        editor.shapePropertiesRequest=true;ctx->Yield(5);
        Choose(ctx,Item(ctx,"###Line style"),"Dashed");ctx->Yield(4);
        IM_CHECK(notes()[index].lineStyle==plot::LineStyle::Dashed);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        ObjectCapture(ctx,"OWN1210-55-dashed-line.png");ctx->PopupCloseAll();ctx->Yield(3);
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK(notes()[index].lineStyle==plot::LineStyle::Solid);
    });
    add("GAD-21_AxisFitCapturesSpace",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& w=doc.Workflow();doc.SetValues(f->columns[1],std::vector<double>{100,1000,10000,100000});
        const auto layer=pl::activeLayer(*doc.project,f->graph);auto object=doc.project->object(layer);std::get<pl::Layer>(object.data).spec.y.scale=plot::AxisScale::Log10;doc.Execute(doc.project->change("Log fixture",{object}));
        FocusGraph(ctx,*f);WorkspaceTestAccess::AddRange(*f->panel,layer);ctx->Yield(5);auto range=pl::graphRange(*doc.project,layer,w.rangeId);range.lower=1;range.upper=4;w.SetRange(layer,range);ctx->Yield(3);
        Choose(ctx,Item(ctx,"###Fit space"),"Axis scale (capture axes)");
        for(int frame=0;frame<1000 && w.PollRange().stage==AnalysisStage::Running;++frame)ctx->Yield();
        IM_CHECK(w.RangePreview()!=nullptr);IM_CHECK_LT(std::abs(w.RangePreview()->items[0].result->parameters[1]-1),1e-10);
        object=doc.project->object(layer);std::get<pl::Layer>(object.data).spec.y.scale=plot::AxisScale::Linear;doc.Execute(doc.project->change("Display only",{object}));
        IM_CHECK(pl::graphRange(*doc.project,layer,w.rangeId).linearFit->logY);ctx->Yield(4);
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"GAD-21-axis-space.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
    });
    add("GAD-22_SaveReportAndOpenAnalysis",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);auto& doc=*f->session->document;auto& w=doc.Workflow();const auto layer=pl::activeLayer(*doc.project,f->graph);
        WorkspaceTestAccess::AddRange(*f->panel,layer);ctx->Yield(5);auto range=pl::graphRange(*doc.project,layer,w.rangeId);range.lower=1;range.upper=4;w.SetRange(layer,range);ctx->Yield(3);
        ctx->ItemClick(Item(ctx,"Save result"));for(int frame=0;frame<1000 && w.PollRange().stage==AnalysisStage::Running;++frame)ctx->Yield();
        IM_CHECK_EQ(w.RangeAnalysis().Status().stage,AnalysisStage::Accepted);IM_CHECK(!w.RangeAnalysis().Status().outputWorksheets.empty());
        ctx->ItemClick(Item(ctx,"Open in Analysis"));ctx->Yield(5);IM_CHECK(w.panel.open);IM_CHECK(w.panel.Recipe().settings.xFrom==range.lower);IM_CHECK_EQ(w.panel.Recipe().graphCurve,range.curves.front());
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"GAD-22-analysis.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
    });
    add("GAD-23_MasksGapsAndHysteresisBranch",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& w=doc.Workflow();doc.SetValues(f->columns[0],std::vector<double>{0,1,1,0});doc.SetValues(f->columns[1],std::vector<double>{1,3,13,11});
        FocusGraph(ctx,*f);const auto layer=pl::activeLayer(*doc.project,f->graph);WorkspaceTestAccess::AddRange(*f->panel,layer);ctx->Yield(4);
        auto range=pl::graphRange(*doc.project,layer,w.rangeId);range.lower=0;range.upper=1;w.SetRange(layer,range);w.RunRange(layer,range.id);
        for(int frame=0;frame<1000 && w.PollRange().stage==AnalysisStage::Running;++frame)ctx->Yield();IM_CHECK_EQ(w.RangeAnalysis().Status().stage,AnalysisStage::Failed);
        range.rowFrom=2;w.SetRange(layer,range);w.RunRange(layer,range.id);for(int frame=0;frame<1000 && w.PollRange().stage==AnalysisStage::Running;++frame)ctx->Yield();
        IM_CHECK_EQ(w.RangeAnalysis().Status().stage,AnalysisStage::PreviewReady);IM_CHECK_LT(std::abs(w.RangePreview()->items[0].result->parameters[1]-2),1e-10);ctx->Yield(4);
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"GAD-23-branch.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
    });
    add("GAD-30_QuickFitFunctionsAndFixedParameters",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& w=doc.Workflow();doc.SetValues(f->columns[1],std::vector<double>{1,4,9,16});
        for(int i=0;i<2;++i){auto object=doc.project->object(f->columns[i]);std::get<pl::Column>(object.data).units=i?"V":"s";doc.Execute(doc.project->change("Caption units",{object}));}
        FocusGraph(ctx,*f);const auto layer=pl::activeLayer(*doc.project,f->graph);WorkspaceTestAccess::AddRange(*f->panel,layer);ctx->Yield(5);
        Choose(ctx,Item(ctx,"###Function"),"Polynomial (2-5)");ctx->Yield(4);auto range=pl::graphRange(*doc.project,layer,w.rangeId);range.lower=1;range.upper=4;w.SetRange(layer,range);w.RunRange(layer,range.id);
        for(int frame=0;frame<1000 && w.PollRange().stage==AnalysisStage::Running;++frame)ctx->Yield();
        IM_CHECK(w.RangePreview()!=nullptr);IM_CHECK_LT(std::abs(w.RangePreview()->items[0].result->parameters[2]-1),1e-10);
        ctx->ItemOpen(Item(ctx,"Parameters / fixed"));ctx->Yield(3);IM_CHECK_NE(Item(ctx,"##fixed"),0u);ctx->ItemClick(Item(ctx,"##fixed"));ctx->Yield(3);IM_CHECK(pl::graphRange(*doc.project,layer,w.rangeId).linearFit->parameters[0].fixed);
        CheckAnalysisWindow(ctx,"###plotlab-gadgets",{"###First row","###Last row (0 = all)","###Curves","###Function","###Order","###Fit space"});
        IM_CHECK(UiText(ctx).find("Y [V] vs X [s]; R\xC2\xB2 1")!=std::string::npos);
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"GAD-30-polynomial-fixed.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
        Choose(ctx,Item(ctx,"###Function"),"Exponential + baseline");ctx->Yield(3);IM_CHECK_EQ(pl::graphRange(*doc.project,layer,w.rangeId).linearFit->operation,pl::ScientificOperation::ExponentialFit);
        IM_CHECK_NE(Item(ctx,"###Initial guess from range"),0u);
        Choose(ctx,Item(ctx,"###Function"),"Sigmoid (Boltzmann)");ctx->Yield(3);IM_CHECK_EQ(pl::graphRange(*doc.project,layer,w.rangeId).linearFit->operation,pl::ScientificOperation::BoltzmannFit);
        Choose(ctx,Item(ctx,"###Function"),"User formula (NLFit)");ctx->Yield(3);IM_CHECK_NE(Item(ctx,"Load user formula..."),0u);
    });
    add("GAD-31_AllCurvesOneWorksheet",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& w=doc.Workflow();doc.AddSeries(f->graph,f->sheet,f->columns[0],f->columns[1]);
        FocusGraph(ctx,*f);const auto layer=pl::activeLayer(*doc.project,f->graph);WorkspaceTestAccess::AddRange(*f->panel,layer);ctx->Yield(5);
        ctx->ItemClick(Item(ctx,"All curves"));ctx->Yield(3);auto range=pl::graphRange(*doc.project,layer,w.rangeId);range.lower=1;range.upper=4;w.SetRange(layer,range);ctx->Yield(3);
        IM_CHECK_EQ(pl::graphRange(*doc.project,layer,range.id).curves.size(),2u);
        ctx->ItemClick(Item(ctx,"Save result"));for(int frame=0;frame<1000 && w.PollRange().stage==AnalysisStage::Running;++frame)ctx->Yield();
        IM_CHECK_EQ(w.RangeAnalysis().Status().stage,AnalysisStage::Accepted);IM_CHECK_EQ(w.RangeAnalysis().Status().outputWorksheets.size(),1u);
        const auto report=w.RangeAnalysis().Status().outputWorksheets[0];IM_CHECK_EQ(std::get<pl::Worksheet>(doc.project->object(report).data).rows.size(),2u);
        CheckAnalysisWindow(ctx,"###plotlab-gadgets",{"###First row","###Curves","###Function","###Fit space"});
        IM_CHECK(UiText(ctx).find("Y vs X; R\xC2\xB2 1")!=std::string::npos);
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"GAD-31-all-curves.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
    });
    add("GAD-32_FindPhysicalXYAndUndefined",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& w=doc.Workflow();FocusGraph(ctx,*f);const auto layer=pl::activeLayer(*doc.project,f->graph);WorkspaceTestAccess::AddRange(*f->panel,layer);ctx->Yield(5);
        ctx->ItemClick(Item(ctx,"###Find X"));ctx->ItemClick(Item(ctx,"###Find Y"));ctx->Yield(3);
        auto range=pl::graphRange(*doc.project,layer,w.rangeId);range.lower=1;range.upper=4;range.linearFit->findXAtY=6.;range.linearFit->findYAtX=2.;w.SetRange(layer,range);w.RunRange(layer,range.id);
        for(int frame=0;frame<1000 && w.PollRange().stage==AnalysisStage::Running;++frame)ctx->Yield();
        IM_CHECK(w.RangePreview()!=nullptr);const auto& r=*w.RangePreview()->items[0].result;IM_CHECK(r.foundX.value.has_value());IM_CHECK(r.foundY.value.has_value());IM_CHECK_LT(std::abs(*r.foundX.value-3),1e-10);IM_CHECK_LT(std::abs(*r.foundY.value-4),1e-10);
        range.linearFit->findXAtY=100;w.SetRange(layer,range);w.RunRange(layer,range.id);for(int frame=0;frame<1000 && w.PollRange().stage==AnalysisStage::Running;++frame)ctx->Yield();
        IM_CHECK(!w.RangePreview()->items[0].result->foundX.value);IM_CHECK(w.RangePreview()->items[0].result->foundX.message.find("no crossing")!=std::string::npos);ctx->Yield(3);
        CheckAnalysisWindow(ctx,"###plotlab-gadgets",{"###First row","###Curves","###Function","###Fit space"});
        IM_CHECK(UiText(ctx).find("Y vs X; R\xC2\xB2 1")!=std::string::npos);
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"GAD-32-find-xy.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
    });
    add("GAD-33_SmoothingOperationAndDestination",true,[f](ImGuiTestContext* ctx) {
        auto& w=f->session->document->Workflow();pl::AnalysisRecipe recipe;recipe.id="GAD-33";recipe.worksheet=f->sheet;recipe.xColumn=f->columns[0];recipe.yColumn=f->columns[1];recipe.settings.operation=pl::ScientificOperation::Mean3;
        w.panel.SetRecipe(recipe);w.panel.open=true;ctx->Yield(4);Choose(ctx,Item(ctx,"###Method"),"Local polynomial (QR)");ctx->Yield(4);
        IM_CHECK_EQ(w.panel.Recipe().settings.operation,pl::ScientificOperation::Mean3);IM_CHECK_EQ(w.panel.Recipe().settings.method,pl::AnalysisMethod::LocalPolynomial);
        IM_CHECK_NE(Item(ctx,"###Operation"),0u);ctx->ItemOpen(Item(ctx,"Numeric results destination"));ctx->Yield(3);
        CheckAnalysisWindow(ctx,"Scientific analysis",{"###Worksheet","###Physical X","###Signal Y","###Operation","###Method","###Window [points]","###Polynomial degree"});
        const auto text=UiText(ctx);
        IM_CHECK(text.find("R2:  vs )")==std::string::npos);
        IM_CHECK(text.find("Accept destination: new column beside the source")!=std::string::npos);
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"GAD-33-smoothing-labels.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
    });
    add("GAD-35_CurveToolsCrossingsAreaTangent",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& w=doc.Workflow();
        doc.SetValues(f->columns[0],std::vector<double>{1,2,3,4});doc.SetValues(f->columns[1],std::vector<double>{1,4,9,16});
        const auto flat=doc.AddColumn(f->sheet);doc.SetValues(flat,std::vector<double>{2.5,2.5,2.5,2.5});doc.AddSeries(f->graph,f->sheet,f->columns[0],flat);
        FocusGraph(ctx,*f);const auto layer=pl::activeLayer(*doc.project,f->graph);WorkspaceTestAccess::AddRange(*f->panel,layer);ctx->Yield(5);
        ctx->ItemClick(Item(ctx,"All curves"));ctx->Yield(3);auto range=pl::graphRange(*doc.project,layer,w.rangeId);range.lower=1;range.upper=4;w.SetRange(layer,range);ctx->Yield(3);
        ctx->ItemOpen(Item(ctx,"Curve tools"));ctx->Yield(3);
        const auto text=UiText(ctx);
        IM_CHECK(text.find("Intersections: 1")!=std::string::npos);
        IM_CHECK(text.find("x = 1.5, y = 2.5")!=std::string::npos);
        IM_CHECK(text.find(": signed 14, absolute 14.75")!=std::string::npos);
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"GAD-35-curve-tools.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
    });
    // Owner 12-10 #17/#21: curve tools name the curves and let the owner choose A, B and the tangent curve; numbers unchanged.
    add("OWN1210_17_CurveToolsNamedCurvesAndPicker",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& w=doc.Workflow();
        doc.SetValues(f->columns[0],std::vector<double>{1,2,3,4});doc.SetValues(f->columns[1],std::vector<double>{1,4,9,16});
        const auto flat=doc.AddColumn(f->sheet);doc.SetValues(flat,std::vector<double>{2.5,2.5,2.5,2.5});doc.AddSeries(f->graph,f->sheet,f->columns[0],flat);
        FocusGraph(ctx,*f);const auto layer=pl::activeLayer(*doc.project,f->graph);WorkspaceTestAccess::AddRange(*f->panel,layer);ctx->Yield(5);
        ctx->ItemClick(Item(ctx,"All curves"));ctx->Yield(3);auto range=pl::graphRange(*doc.project,layer,w.rangeId);range.lower=1;range.upper=4;w.SetRange(layer,range);ctx->Yield(3);
        ctx->ItemOpen(Item(ctx,"Curve tools"));ctx->Yield(3);
        const auto curves=pl::graphRange(*doc.project,layer,range.id).curves;IM_CHECK_EQ(curves.size(),2u);
        const auto quoted=[&](pl::Id id){return "\""+pl::legendLabel(*doc.project,id)+"\"";};
        auto text=UiText(ctx);
        IM_CHECK(text.find("Area "+quoted(curves[0])+" - "+quoted(curves[1])+": signed 14, absolute 14.75")!=std::string::npos);
        IM_CHECK(text.find("Tangent to "+quoted(curves[0]))!=std::string::npos);
        IM_CHECK_NE(Item(ctx,"###Curve A"),0u);IM_CHECK_NE(Item(ctx,"###Curve B"),0u);IM_CHECK_NE(Item(ctx,"###Tangent curve"),0u);
        Choose(ctx,Item(ctx,"###Curve A"),quoted(curves[1]).c_str());ctx->Yield(3);
        text=UiText(ctx);
        IM_CHECK(text.find("Area "+quoted(curves[1])+" - "+quoted(curves[0])+": signed -14, absolute 14.75")!=std::string::npos);
        Choose(ctx,Item(ctx,"###Tangent curve"),quoted(curves[1]).c_str());ctx->Yield(3);
        IM_CHECK(UiText(ctx).find("Tangent to "+quoted(curves[1]))!=std::string::npos);
        IM_CHECK(UiText(ctx).find("[]")==std::string::npos);
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"OWN1210-17-curve-tools.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
    });
    add("GAD-34_NoFitYetAndFailedCaption",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& w=doc.Workflow();
        pl::AnalysisRecipe recipe;recipe.id="GAD-34";recipe.worksheet=f->sheet;recipe.xColumn=f->columns[0];recipe.yColumn=f->columns[1];recipe.autoPreview=false;
        w.panel.SetRecipe(recipe);w.panel.open=true;ctx->Yield(4);
        CheckAnalysisWindow(ctx,"Scientific analysis",{"###Worksheet","###Physical X","###Signal Y","###Operation"});
        IM_CHECK(UiText(ctx).find("No fit yet")!=std::string::npos);
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"GAD-34-no-fit-yet.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
        doc.SetValues(f->columns[0],std::vector<double>{1,1,1,1});ctx->ItemClick(Item(ctx,"Recalculate"));
        for(int frame=0;frame<1000 && w.analysis.Poll().stage==AnalysisStage::Running;++frame)ctx->Yield();ctx->Yield(3);
        IM_CHECK_EQ(w.analysis.Status().stage,AnalysisStage::Failed);
        IM_CHECK(UiText(ctx).find("Fit failed:")!=std::string::npos);
        w.panel.open=false;FocusGraph(ctx,*f);const auto layer=pl::activeLayer(*doc.project,f->graph);
        pl::GraphRange range;range.id=doc.project->reserveId();range.name="Quick Fit";range.lower=1;range.upper=4;range.linearFit=pl::RangeLinearFit{};
        w.SetRange(layer,range);ctx->Yield(4);
        IM_CHECK(UiText(ctx).find("No fit yet")!=std::string::npos);
        CheckAnalysisWindow(ctx,"###plotlab-gadgets",{"###First row","###Curves","###Function","###Fit space"});
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"GAD-34-quick-fit-empty.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
        range.curves=doc.project->children(layer);w.SetRange(layer,range);w.RunRange(layer,range.id);
        for(int frame=0;frame<1000 && w.PollRange().stage==AnalysisStage::Running;++frame)ctx->Yield();ctx->Yield(3);
        IM_CHECK_EQ(w.RangeAnalysis().Status().stage,AnalysisStage::Failed);
        IM_CHECK(UiText(ctx).find("Fit failed:")!=std::string::npos);
    });
    add("GAD-01_SmoothingMethodsKeepRows",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& workflow=doc.Workflow();
        pl::AnalysisRecipe recipe;recipe.id="GAD-01";recipe.worksheet=f->sheet;recipe.xColumn=f->columns[0];recipe.yColumn=f->columns[1];recipe.settings.operation=pl::ScientificOperation::Mean3;
        workflow.panel.SetRecipe(recipe);workflow.panel.open=true;ctx->Yield(4);
        Choose(ctx,Item(ctx,"###Method"),"Moving median");ctx->Yield(3);
        IM_CHECK_EQ(workflow.panel.Recipe().settings.method,pl::AnalysisMethod::MovingMedian);
        Choose(ctx,Item(ctx,"###Method"),"Local polynomial (QR)");ctx->Yield(3);
        ctx->ItemClick(Item(ctx,"Recalculate"));for(int frame=0;frame<1000 && workflow.analysis.Poll().stage==AnalysisStage::Running;++frame)ctx->Yield();
        IM_CHECK_EQ(workflow.analysis.Status().stage,AnalysisStage::PreviewReady);
        const auto count=doc.project->children(f->sheet).size();ctx->ItemClick(Item(ctx,"Accept"));ctx->Yield(3);
        IM_CHECK_EQ(doc.project->children(f->sheet).size(),count+1);
        IM_CHECK_EQ(workflow.analysis.Status().outputWorksheets.front(),f->sheet);
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"GAD-01-smoothing.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
    });
    add("GAD-02_DerivativeMethodSelector",true,[f](ImGuiTestContext* ctx) {
        auto& workflow=f->session->document->Workflow();pl::AnalysisRecipe recipe;recipe.id="GAD-02";recipe.worksheet=f->sheet;recipe.xColumn=f->columns[0];recipe.yColumn=f->columns[1];recipe.settings.operation=pl::ScientificOperation::Differentiate;
        workflow.panel.SetRecipe(recipe);workflow.panel.open=true;ctx->Yield(4);
        Choose(ctx,Item(ctx,"###Method"),"Local polynomial (QR)");ctx->Yield(3);
        IM_CHECK_EQ(workflow.panel.Recipe().settings.method,pl::AnalysisMethod::LocalPolynomial);
        IM_CHECK_NE(Item(ctx,"###Derivative order"),0u);
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"GAD-02-derivative.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
    });
    add("GAD-03_IntegralBaselineAndArea",true,[f](ImGuiTestContext* ctx) {
        auto& workflow=f->session->document->Workflow();pl::AnalysisRecipe recipe;recipe.id="GAD-03";recipe.worksheet=f->sheet;recipe.xColumn=f->columns[0];recipe.yColumn=f->columns[1];recipe.settings.operation=pl::ScientificOperation::Integrate;
        workflow.panel.SetRecipe(recipe);workflow.panel.open=true;ctx->Yield(4);
        Choose(ctx,Item(ctx,"###Baseline"),"Line between range ends");ctx->ItemClick(Item(ctx,"###Absolute area"));ctx->Yield(3);
        IM_CHECK_EQ(workflow.panel.Recipe().settings.integralBaseline,pl::IntegralBaseline::Endpoints);IM_CHECK(workflow.panel.Recipe().settings.absoluteArea);
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"GAD-03-integral.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
    });
    add("OWN04_ExplorerAndFolderContentsAreDockedPanels",true,[f](ImGuiTestContext* ctx) {
        auto* explorer=UiWindow("Project Explorer");auto* contents=UiWindow("Folder Contents");
        IM_CHECK(explorer!=nullptr);IM_CHECK(contents!=nullptr);IM_CHECK(explorer!=contents);
        IM_CHECK(explorer->DockNode!=nullptr);IM_CHECK(contents->DockNode!=nullptr);IM_CHECK(explorer->DockNode!=contents->DockNode);
        IM_CHECK_GT(contents->Pos.y,explorer->Pos.y);
        const auto root=f->session->document->project->root();
        const auto label=std::string(ICON_FA_FOLDER " ")+f->session->document->project->object(root).name+"##"+std::to_string(root);
        ctx->SetRef(explorer);IM_CHECK_NE(Item(ctx,label.c_str()),0u);
        ctx->SetRef("");
        ctx->MenuClick("//##MainMenuBar/View/Folder Contents");ctx->Yield(4);IM_CHECK(UiWindow("Folder Contents")==nullptr);
        bool hostedHidden=false;
        for(const auto& hosted:Application::Get().GetEditorLayer().GetWindows()->Windows())if(hosted->GetTitle()=="Folder Contents")hostedHidden=!hosted->GetState().visible;
        IM_CHECK(hostedHidden);
        ctx->MenuClick("//##MainMenuBar/View/Folder Contents");ctx->Yield(4);IM_CHECK(UiWindow("Folder Contents")!=nullptr);
        ctx->MenuClick("//##MainMenuBar/View/Project Explorer");ctx->Yield(4);IM_CHECK(UiWindow("Project Explorer")==nullptr);
        ctx->MenuClick("//##MainMenuBar/View/Project Explorer");ctx->Yield(4);IM_CHECK(UiWindow("Project Explorer")!=nullptr);
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("OWN14_ToolsToolbarButtonsMatchMenuCommands",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        FocusGraph(ctx,*f);ctx->Yield(4);
        auto* tools=OverlayWindow("##tools-overlay");IM_CHECK(tools!=nullptr);
        const auto button=[&](const char* action,const char* icon){return ImHashStr(icon,0,ImHashStr(action,0,tools->ID));};
        ctx->SetRef(tools);
        ctx->ItemClick(button("reader",ICON_FA_CROSSHAIRS));ctx->Yield(4);IM_CHECK(doc.graphViews.at(layer).reader.enabled);
        ctx->ItemClick(button("reader_end",ICON_FA_ARROW_POINTER));ctx->Yield(4);IM_CHECK(!doc.graphViews.at(layer).reader.enabled);
        ctx->SetRef("");
        ctx->MenuClick("//##MainMenuBar/Graph/Data Reader");ctx->Yield(4);IM_CHECK(doc.graphViews.at(layer).reader.enabled);
        ctx->SetRef(tools);ctx->ItemClick(button("reader_end",ICON_FA_ARROW_POINTER));ctx->Yield(4);IM_CHECK(!doc.graphViews.at(layer).reader.enabled);
        ctx->ItemClick(button("add_range",ICON_FA_ARROWS_LEFT_RIGHT));ctx->Yield(4);
        IM_CHECK(!std::get<pl::Layer>(p.object(layer).data).ranges.empty());
        const auto before=f->session->plotEditors[layer].pending.size();
        ctx->ItemClick(button("rescale",ICON_FA_EXPAND));ctx->Yield(4);IM_CHECK_NE(Item(ctx,ICON_FA_EXPAND),0u);(void)before;
        ctx->SetRef("");IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("OWN14_NewToolButtonsActivateToolsAndEscReturnsToPointer",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        FocusGraph(ctx,*f);ctx->Yield(4);
        auto* tools=OverlayWindow("##tools-overlay");IM_CHECK(tools!=nullptr);
        const auto button=[&](const char* action,const char* icon){return ImHashStr(icon,0,ImHashStr(action,0,tools->ID));};
        struct Case {const char* action;const char* icon;plot::PlotTool tool;};
        const Case cases[]={{"tool_screen",ICON_FA_LOCATION_CROSSHAIRS,plot::PlotTool::ScreenReader},{"tool_zoom",ICON_FA_MAGNIFYING_GLASS_PLUS,plot::PlotTool::Zoom},
            {"tool_pan",ICON_FA_HAND,plot::PlotTool::Pan},{"tool_text",ICON_FA_FONT,plot::PlotTool::Text},{"tool_line",ICON_FA_SLASH,plot::PlotTool::Line},
            {"tool_arrow",ICON_FA_ARROW_RIGHT_LONG,plot::PlotTool::Arrow},{"tool_rect",ICON_FA_VECTOR_SQUARE,plot::PlotTool::Rectangle}};
        for(const auto& c:cases) {
            ctx->SetRef(tools);ctx->ItemClick(button(c.action,c.icon));ctx->Yield(4);
            IM_CHECK(doc.graphViews.at(layer).reader.tool==c.tool);IM_CHECK(!doc.graphViews.at(layer).reader.enabled);
            ctx->ItemClick(button("reader_end",ICON_FA_ARROW_POINTER));ctx->Yield(4);IM_CHECK(doc.graphViews.at(layer).reader.tool==plot::PlotTool::Pointer);
        }
        ctx->ItemClick(button("tool_rect",ICON_FA_VECTOR_SQUARE));ctx->Yield(3);
        ctx->ItemClick(button("reader",ICON_FA_CROSSHAIRS));ctx->Yield(3);IM_CHECK(doc.graphViews.at(layer).reader.tool==plot::PlotTool::Pointer);IM_CHECK(doc.graphViews.at(layer).reader.enabled);
        ctx->ItemClick(button("reader_end",ICON_FA_ARROW_POINTER));ctx->Yield(3);
        ctx->SetRef("");ctx->MenuClick("//##MainMenuBar/Graph/Line Tool");ctx->Yield(4);IM_CHECK(doc.graphViews.at(layer).reader.tool==plot::PlotTool::Line);
        ctx->SetRef(tools);ctx->ItemClick(button("reader_end",ICON_FA_ARROW_POINTER));ctx->Yield(3);
        ctx->SetRef("");IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("OWN14_TextAndRectangleToolsCreateObjectsAndUndo",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        FocusGraph(ctx,*f);ctx->Yield(4);
        auto& editor=f->session->plotEditors[layer];
        const auto notes=[&]()->const std::vector<plot::Annotation>&{return std::get<pl::Layer>(p.object(layer).data).spec.annotations;};
        const auto depth=doc.undo->GetUndoDepth();const auto before=notes().size();
        doc.SetTool(layer,plot::PlotTool::Text);ctx->Yield(4);IM_CHECK(editor.dataRect.has_value());
        const auto& r=*editor.dataRect;const ImVec2 centre{(r[0]+r[2])*.5f,(r[1]+r[3])*.5f};
        ctx->MouseMoveToPos(centre);ctx->Yield(2);ctx->MouseClick(0);ctx->Yield(3);
        IM_CHECK(editor.inlineEdit.has_value());ctx->KeyCharsReplace("Peak");ctx->KeyPress(ImGuiKey_Enter);ctx->Yield(5);
        IM_CHECK_EQ(notes().size(),before+1);IM_CHECK_EQ(notes().back().text,std::string("Peak"));IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        // Esc with empty text leaves nothing behind.
        ctx->MouseMoveToPos({centre.x+30,centre.y+30});ctx->Yield(2);ctx->MouseClick(0);ctx->Yield(3);
        IM_CHECK(editor.inlineEdit.has_value());ctx->KeyPress(ImGuiKey_Escape);ctx->Yield(4);
        IM_CHECK(!editor.inlineEdit.has_value());IM_CHECK_EQ(notes().size(),before+1);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        doc.SetTool(layer,plot::PlotTool::Rectangle);ctx->Yield(3);
        ctx->MouseMoveToPos({centre.x-40,centre.y-40});ctx->Yield(2);ctx->MouseDown(0);ctx->MouseMoveToPos({centre.x+40,centre.y+40});ctx->Yield(2);ctx->MouseUp(0);ctx->Yield(4);
        IM_CHECK_EQ(notes().size(),before+2);IM_CHECK(notes().back().kind==plot::Annotation::Kind::Rectangle);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+2);
        doc.EndReader();ctx->Yield(2);
        GuiTests::ExecuteShortcut(ctx,Application::Get(),"Ctrl+Z","edit.undo");ctx->Yield(2);IM_CHECK_EQ(notes().size(),before+1);
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1); // The text edit stays one undo entry (unit test OWN14TextLineArrowRectangle... undoes each).
    });
    add("OWN14_ZoomToolDragSetsGraphRangesAsOneUndo",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        FocusGraph(ctx,*f);ctx->Yield(4);auto& editor=f->session->plotEditors[layer];
        doc.SetTool(layer,plot::PlotTool::Zoom);ctx->Yield(4);IM_CHECK(editor.dataRect.has_value());
        const auto& r=*editor.dataRect;const auto depth=doc.undo->GetUndoDepth();
        ctx->MouseMoveToPos({r[0]+(r[2]-r[0])*.25f,r[1]+(r[3]-r[1])*.25f});ctx->Yield(2);ctx->MouseDown(0);
        ctx->MouseMoveToPos({r[0]+(r[2]-r[0])*.5f,r[1]+(r[3]-r[1])*.5f});ctx->Yield(2);ctx->MouseUp(0);ctx->Yield(5);
        const auto& spec=std::get<pl::Layer>(p.object(layer).data).spec;
        IM_CHECK(spec.x.range.has_value());IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        doc.EndReader();ctx->Yield(2);
    });
    add("OWN15_InlineAxisTitleEditCommitsAndUndoes",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        auto object=p.object(layer);auto& spec=std::get<pl::Layer>(object.data).spec;spec.x.label="Voltage";spec.x.title.text.clear();
        doc.Execute(p.change("Title fixture",{std::move(object)}));FocusGraph(ctx,*f);ctx->Yield(6);
        auto& editor=f->session->plotEditors[layer];
        const plot::InlineTextTarget* target=nullptr;
        for(const auto& candidate:editor.inlineTargets)if(!candidate.annotation && candidate.side==plot::AxisSide::Bottom)target=&candidate;
        IM_CHECK(target!=nullptr);
        const ImVec2 centre{target->anchor[0],target->anchor[1]};const auto depth=doc.undo->GetUndoDepth();
        ctx->MouseMoveToPos(centre);ctx->Yield(2);ctx->MouseDoubleClick(0);ctx->Yield(3);
        IM_CHECK(editor.inlineEdit.has_value());
        ctx->KeyCharsReplace("Bias");ctx->KeyPress(ImGuiKey_Enter);ctx->Yield(5);
        IM_CHECK(!editor.inlineEdit.has_value());
        IM_CHECK_EQ(std::get<pl::Layer>(p.object(layer).data).spec.x.title.text,std::string("Bias"));IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        GuiTests::ExecuteShortcut(ctx,Application::Get(),"Ctrl+Z","edit.undo");ctx->Yield(2);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth);
        IM_CHECK(std::get<pl::Layer>(p.object(layer).data).spec.x.title.text.empty());
        // Esc cancels without an edit.
        for(const auto& candidate:editor.inlineTargets)if(!candidate.annotation && candidate.side==plot::AxisSide::Bottom)target=&candidate;
        ctx->MouseMoveToPos({target->anchor[0],target->anchor[1]});ctx->Yield(2);ctx->MouseDoubleClick(0);ctx->Yield(3);
        IM_CHECK(editor.inlineEdit.has_value());ctx->KeyCharsReplace("Nope");ctx->KeyPress(ImGuiKey_Escape);ctx->Yield(4);
        IM_CHECK(!editor.inlineEdit.has_value());IM_CHECK(std::get<pl::Layer>(p.object(layer).data).spec.x.title.text.empty());
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth);
    });
    add("OWN15_InlineAnnotationEditCommitsAndUndoes",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto layer=pl::activeLayer(*doc.project,f->graph);
        auto object=doc.project->object(layer);std::get<pl::Layer>(object.data).spec.annotations={{.1,.8,"Fit parameters",true}};
        doc.Execute(doc.project->change("Annotation fixture",{std::move(object)}));FocusGraph(ctx,*f);ctx->Yield(6);
        auto& editor=f->session->plotEditors[layer];const plot::InlineTextTarget* target=nullptr;
        for(const auto& candidate:editor.inlineTargets)if(candidate.annotation)target=&candidate;
        IM_CHECK(target!=nullptr);const auto depth=doc.undo->GetUndoDepth();
        ctx->MouseMoveToPos({target->rect[0]+4,target->rect[1]+4});ctx->Yield(2);ctx->MouseDoubleClick(0);ctx->Yield(3);
        IM_CHECK(editor.inlineEdit.has_value());ctx->KeyCharsReplace("Edited in place");ctx->KeyPress(ImGuiKey_Enter);ctx->Yield(5);
        IM_CHECK_EQ(std::get<pl::Layer>(doc.project->object(layer).data).spec.annotations.front().text,std::string("Edited in place"));IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        GuiTests::ExecuteShortcut(ctx,Application::Get(),"Ctrl+Z","edit.undo");ctx->Yield(2);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth);
        IM_CHECK_EQ(std::get<pl::Layer>(doc.project->object(layer).data).spec.annotations.front().text,std::string("Fit parameters"));
    });
    add("OWN-22_FormulaEditorPythonSyntaxColours",true,[f](ImGuiTestContext* ctx) {
        ctx->MenuClick("//##MainMenuBar/Column/Set Column Values...");ctx->SetRef("Set Values");ctx->Yield(3);Choose(ctx,"###Language","Python");
        FormulaText(ctx,"np.cos(1.5) if x else \"a\" # note");ctx->Yield(2);
        const auto has=[](ImU32 color) {
            for(auto* window:GImGui->Windows)
                if(window->Active && std::string_view(window->Name).find("Set Values")!=std::string_view::npos)
                    for(const auto& v:window->DrawList->VtxBuffer)if(v.col==color)return true;
            return false;
        };
        IM_CHECK(has(IM_COL32(125,170,235,255)));IM_CHECK(has(IM_COL32(180,205,150,255)));IM_CHECK(has(IM_COL32(210,165,110,255)));
        IM_CHECK(has(IM_COL32(106,160,110,255)));IM_CHECK(has(IM_COL32(220,205,125,255)));
        ctx->ItemClick("Cancel");ctx->Yield(2);
    });
    // kbvs2 (owner 12-15, Origin): Ctrl+D adds one column at once, Ctrl+Alt+D opens Add New Columns; Add New Rows is menu-only.
    add("OWN-23_CtrlDAddsColumnsAndCtrlAltDAddsRows",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;const auto before=doc.project->children(f->sheet);const auto depth=doc.undo->GetUndoDepth();
        FocusSheet(ctx,*f);ctx->Yield(2);
        GuiTests::ExecuteShortcut(ctx,Application::Get(),"Ctrl+D","plotlab.ui.add_columns");ctx->Yield(3);
        IM_CHECK(UiWindow("Add columns")==nullptr);IM_CHECK_EQ(doc.project->children(f->sheet).size(),before.size()+1);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        FocusSheet(ctx,*f);ctx->Yield(2);
        GuiTests::ExecuteShortcut(ctx,Application::Get(),"Ctrl+Alt+D","plotlab.ui.add_columns_dialog");ctx->Yield(3);
        IM_CHECK(UiWindow("Add columns")!=nullptr);IM_CHECK(UiWindow("Add rows")==nullptr);
        ctx->Yield(5);ctx->ItemInput(ImHashStr("###Count",0,UiWindow("Add columns")->ID),ImGuiTestOpFlags_MoveToEdgeL);ctx->KeyCharsReplace("3");
        ctx->KeyPress(ImGuiKey_Tab);ctx->Yield(2);ctx->ItemClick(ImHashStr("OK",0,UiWindow("Add columns")->ID));ctx->Yield(3);
        IM_CHECK_EQ(doc.project->children(f->sheet).size(),before.size()+4);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+2);
        const auto meta=doc.commands->GetMeta(CommandID{"plotlab.ui.add_rows"});IM_CHECK(meta && meta->description.empty());
        const auto resolver=Application::Get().GetRuntimeServices().keymapResolver.lock();
        IM_CHECK(resolver && resolver->GetConflicts().empty());
        FocusSheet(ctx,*f);ctx->Yield(2);ObjectCapture(ctx,"kbvs2-ctrl-d-one-column.png");
        IM_CHECK(doc.undo->Undo());IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK(doc.project->children(f->sheet)==before);
    });
    // kbvs2 item 2-3: window level Ctrl+C / Ctrl+V / Ctrl+D on a graph with nothing finer selected, and Origin's Ctrl+\, Ctrl+D.
    add("KBVS2-01_WindowCopyPasteDuplicate",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto depth=doc.undo->GetUndoDepth();
        const auto graphs=[&]{std::size_t n=0;for(const auto& [id,o]:p.objects())n+=std::holds_alternative<pl::Graph>(o->data);return n;};
        const auto before=graphs();
        FocusGraph(ctx,*f);ctx->Yield(3);f->session->plotEditors[pl::activeLayer(p,f->graph)].shapeSelected.reset();
        GuiTests::ExecuteShortcut(ctx,Application::Get(),"Ctrl+C","plotlab.ui.copy");ctx->Yield(3);
        IM_CHECK(WorkspaceTestAccess::WindowClipboard(*f->panel)==std::vector<pl::Id>{f->graph});
        FocusGraph(ctx,*f);ctx->Yield(2);
        GuiTests::ExecuteShortcut(ctx,Application::Get(),"Ctrl+V","plotlab.ui.paste");ctx->Yield(5);IM_CHECK_EQ(graphs(),before+1);
        f->session->selected=f->graph;ctx->Yield(2);
        GuiTests::ExecuteShortcut(ctx,Application::Get(),"Ctrl+D","plotlab.ui.add_columns");ctx->Yield(5);IM_CHECK_EQ(graphs(),before+2);
        f->session->selected=f->graph;ctx->Yield(2);
        // The PlotLab command sits on the Project layer above Core's window.duplicate (same Origin chord, no conflict).
        GuiTests::ExecuteShortcut(ctx,Application::Get(),"Ctrl+Backslash, Ctrl+D","plotlab.ui.duplicate_window");ctx->Yield(5);IM_CHECK_EQ(graphs(),before+3);
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+3);
        const auto resolver=Application::Get().GetRuntimeServices().keymapResolver.lock();IM_CHECK(resolver && resolver->GetConflicts().empty());
        // A copied graph alone keeps plotting the same columns (Origin Duplicate).
        for(const auto& [id,o]:p.objects())if(id!=f->graph && std::holds_alternative<pl::Graph>(o->data))
            for(auto layer:p.children(id))for(auto curve:p.children(layer))IM_CHECK_EQ(std::get<pl::Plot>(p.object(curve).data).worksheet,f->sheet);
        ObjectCapture(ctx,"kbvs2-window-duplicates.png");
        GuiTests::ExecuteShortcut(ctx,Application::Get(),"Ctrl+4","window.group.4");ctx->Yield(2); // groups keep Ctrl+1..9 (Re-import is Ctrl+Alt+4)
        for(int i=0;i<3;++i){IM_CHECK(doc.undo->Undo());ctx->Yield(2);}
        IM_CHECK_EQ(graphs(),before);
    });
    // LAP-47 (owner 12-15): Folder Contents Ctrl/Shift multi-select, then Ctrl+C / Ctrl+V / Ctrl+D and the context menu.
    add("LAP-47_ExplorerItemsCopyPasteDuplicate",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto root=p.root();const auto depth=doc.undo->GetUndoDepth();
        const auto a=doc.Create(root,8,"Notes A"),b=doc.Create(root,8,"Notes B");
        WorkspaceTestAccess::Browse(*f->panel,root);ctx->Yield(6);
        const auto count=[&]{return pl::folderContents(p,root).size();};const auto start=count();
        const auto first="##item:"+std::to_string(a),second="##item:"+std::to_string(b);
        ctx->ItemClick(Item(ctx,first.c_str()));ctx->KeyDown(ImGuiMod_Ctrl);ctx->ItemClick(Item(ctx,second.c_str()));ctx->KeyUp(ImGuiMod_Ctrl);ctx->Yield(2);
        IM_CHECK_EQ(WorkspaceTestAccess::ContentsSelection(*f->panel).size(),2u);
        GuiTests::ExecuteShortcut(ctx,Application::Get(),"Ctrl+C","plotlab.ui.copy");ctx->Yield(3);
        IM_CHECK_EQ(WorkspaceTestAccess::WindowClipboard(*f->panel).size(),2u);
        GuiTests::ExecuteShortcut(ctx,Application::Get(),"Ctrl+V","plotlab.ui.paste");ctx->Yield(4);
        IM_CHECK_EQ(count(),start+2);IM_CHECK_EQ(WorkspaceTestAccess::ContentsSelection(*f->panel).size(),2u); // the copies are selected
        GuiTests::ExecuteShortcut(ctx,Application::Get(),"Ctrl+D","plotlab.ui.add_columns");ctx->Yield(4);IM_CHECK_EQ(count(),start+4);
        ctx->ItemClick(Item(ctx,first.c_str()));ctx->Yield(2);
        ctx->ItemClick(Item(ctx,first.c_str()),ImGuiMouseButton_Right);ctx->Yield(2);
        ObjectCapture(ctx,"LAP-47-context-menu.png");
        ctx->ItemClick(Item(ctx,"Duplicate"));ctx->Yield(4);IM_CHECK_EQ(count(),start+5);
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+5);
        for(int i=0;i<3;++i){IM_CHECK(doc.undo->Undo());ctx->Yield(2);}
        IM_CHECK_EQ(count(),start);
    });
    // kbvs2 item 4 (owner 12-15): Ctrl+Z in a focused text field undoes the field text, never the document.
    add("KBVS2-02_CtrlZInTextFieldUndoesFieldText",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;
        const auto note=doc.Create(p.root(),8,"Field undo");const auto depth=doc.undo->GetUndoDepth();
        WorkspaceTestAccess::Browse(*f->panel,p.root());ctx->Yield(6);
        const auto row="##item:"+std::to_string(note);
        ctx->ItemClick(Item(ctx,row.c_str()),ImGuiMouseButton_Right);ctx->Yield(2);ctx->ItemClick(Item(ctx,"Rename"));ctx->Yield(3);
        ctx->ItemInput(Item(ctx,"###Name"));ctx->KeyCharsReplace("Typed text");ctx->Yield(2);
        IM_CHECK_EQ(WorkspaceTestAccess::RenameText(*f->panel),"Typed text");IM_CHECK(ImGui::GetIO().WantTextInput);
        GuiTests::PressChord(ctx,Application::Get(),"Ctrl+Z",true);ctx->Yield(2);   // Core key path: no document undo from a text field
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth);IM_CHECK(p.objects().contains(note));
        ctx->KeyPress(ImGuiMod_Ctrl|ImGuiKey_Z);ctx->Yield(2);                         // ImGui field: undo (part of) the typing
        IM_CHECK_NE(WorkspaceTestAccess::RenameText(*f->panel),"Typed text");IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth);
        ctx->KeyPress(ImGuiMod_Ctrl|ImGuiKey_Y);ctx->Yield(2);
        IM_CHECK_EQ(WorkspaceTestAccess::RenameText(*f->panel),"Typed text");
        ObjectCapture(ctx,"kbvs2-field-undo.png");
        ctx->KeyPress(ImGuiKey_Escape);ctx->Yield(3);IM_CHECK(!ImGui::GetIO().WantTextInput);
        GuiTests::PressChord(ctx,Application::Get(),"Ctrl+Z",false);ctx->Yield(3);  // focus left the field: document undo again
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth-1);IM_CHECK(!p.objects().contains(note));
    });
    // kbvs2 item 5: F5 runs the Python script like Ctrl+Enter.
    add("KBVS2-03_F5RunsScript",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;doc.TrustPython();
        WorkspaceTestAccess::Script(*f->panel,"print('kbvs2')\n");ctx->Yield(4);
        auto* window=UiWindow("Python Script");IM_CHECK(window!=nullptr);if(!window)return;
        ctx->WindowFocus(window->ID);ctx->Yield(2);
        const std::string before=WorkspaceTestAccess::PythonOutput(*f->panel);  // earlier tests in the shared fixture may have run Python
        ctx->KeyPress(ImGuiKey_F5);
        for(int i=0;i<600 && WorkspaceTestAccess::PythonOutput(*f->panel)==before;++i)ctx->Yield();
        IM_CHECK_NE(std::string(WorkspaceTestAccess::PythonOutput(*f->panel)),before);
        IM_CHECK(std::string(WorkspaceTestAccess::PythonOutput(*f->panel)).find("kbvs2")!=std::string::npos);
        ObjectCapture(ctx,"kbvs2-f5-script.png");
    });
    // LAP-25 (owner 12-14): Plot Details gets Origin's Subset tab and the Line tab's Compound Style; Panel and Centroid are not built.
    add("LAP-25_PlotDetailsSubsetAndCompoundStyle",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        const auto column=doc.AddColumn(f->sheet);std::vector<double> values;for(int i=0;i<12;++i)values.push_back(std::sin(i*.6)+i*.2);doc.SetValues(column,values);
        doc.PlotColumns(f->sheet,{column},plot::SeriesKind::LineScatter,f->graph);ctx->Yield(4);const auto curve=p.children(layer).back();
        FocusGraph(ctx,*f);ctx->Yield(3);
        ctx->MenuClick("//##MainMenuBar/Graph/Plot Details...");ctx->Yield(3);
        auto& editor=f->session->plotEditors[layer];editor.selected={std::to_string(curve)};editor.detailsNode=curve;editor.detailsLevel=2;editor.detailsSection=0;ctx->Yield(4);
        ctx->ItemClick(Item(ctx,"Line"));ctx->Yield(3);
        Choose(ctx,Item(ctx,"###Compound Style"),"Double");ctx->Yield(10);
        IM_CHECK(p.series(curve).style.compound==plot::CompoundLine::Double);
        ctx->ItemClick(Item(ctx,"Subset"));ctx->Yield(3);
        Choose(ctx,Item(ctx,"###Enable Subset"),"By Size");ctx->Yield(10);IM_CHECK(p.series(curve).style.subset.mode==plot::SubsetMode::BySize);
        Choose(ctx,Item(ctx,"###Increment"),"Between Subset");ctx->Yield(10);IM_CHECK(p.series(curve).style.subset.increment==plot::SubsetIncrement::Between);
        IM_CHECK(p.series(curve).style.subset.connectWithin);
        ObjectCapture(ctx,"LAP-25-subset-tab.png");
        const auto depth=doc.undo->GetUndoDepth();IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK(p.series(curve).style.subset.increment==plot::SubsetIncrement::None);
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth-1);IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("OWN-25_SeriesPopupOpensFullPlotDetailsEditor",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        const auto layer=pl::activeLayer(*f->session->document->project,f->graph);
        auto& editor=f->session->plotEditors[layer];IM_CHECK(editor.surface.has_value());
        const auto surface=*editor.surface;
        ctx->MouseMoveToPos({(surface.dataMin.x+surface.dataMax.x)*.5f,(surface.dataMin.y+surface.dataMax.y)*.5f});
        ctx->MouseClick(ImGuiMouseButton_Right);ctx->Yield(2);
        IM_CHECK(!GImGui->OpenPopupStack.empty());ctx->SetRef(GImGui->OpenPopupStack.back().Window);
        GuiTests::ClickAndCheck(ctx,"Plot Details",[&]{return editor.details;},false);ctx->Yield(3);
        auto* details=UiWindow("Plot Details");IM_CHECK(details!=nullptr);ctx->SetRef(details);
        IM_CHECK(ctx->WindowInfo("##details-tree").Window!=nullptr);IM_CHECK(ctx->WindowInfo("##details-main").Window!=nullptr);
        IM_CHECK_NE(Item(ctx,"OK"),0u);IM_CHECK_NE(Item(ctx,"Cancel"),0u);IM_CHECK_NE(Item(ctx,"Apply"),0u);IM_CHECK_NE(Item(ctx,"Workbook"),0u);
        ctx->ItemClick(Item(ctx,"Cancel"));ctx->Yield(3);IM_CHECK(!editor.details);
    });
    add("OWN-27_ColumnHeaderDragOntoGraphAddsSeries",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;
        const auto extra=doc.AddColumn(f->sheet);doc.SetValues(extra,std::vector<double>{3,6,9,12});f->columns.push_back(extra);
        auto windows=Application::Get().GetEditorLayer().GetWindows();if(windows->IsLocked())ctx->MenuClick("//##MainMenuBar/Window/Lock layout");
        DockDocuments(ctx,*f);ctx->MenuClick("//##MainMenuBar/Window/Tile vertically");ctx->Yield(5);FocusSheet(ctx,*f);
        ctx->Yield(3);
        const auto layer=pl::activeLayer(p,f->graph);const auto before=p.children(layer);const auto depth=doc.undo->GetUndoDepth();
        const auto header=Item(ctx,"C(Y)");IM_CHECK_NE(header,0u);const auto& editor=f->session->plotEditors[layer];IM_CHECK(editor.surface.has_value());
        const auto target=ImVec2((editor.surface->dataMin.x+editor.surface->dataMax.x)*.5f,(editor.surface->dataMin.y+editor.surface->dataMax.y)*.5f);
        ctx->MouseMove(header);ctx->MouseDown();ctx->MouseMoveToPos(target);ctx->Yield(3);IM_CHECK(ImGui::GetDragDropPayload()!=nullptr);
        const auto highlight=ImGui::GetColorU32(ImGuiCol_DragDropTarget);bool shown=false;
        for(auto* window:GImGui->Windows)if(window->Active)for(const auto& v:window->DrawList->VtxBuffer)if(v.col==highlight)shown=true;
        IM_CHECK(shown);
        ctx->MouseUp();ctx->Yield(5);
        IM_CHECK_EQ(p.children(layer).size(),before.size()+1);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        const auto added=p.children(layer).back();IM_CHECK_EQ(std::get<pl::Plot>(p.object(added).data).y,extra);IM_CHECK_EQ(std::get<pl::Plot>(p.object(added).data).x,f->columns[0]);
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK(p.children(layer)==before);IM_CHECK(doc.undo->Redo());ctx->Yield(3);IM_CHECK_EQ(p.children(layer).size(),before.size()+1);
    });
    add("OWN28_ToolsAndPlotTypesAreOverlayStripsOnTheGraph",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        FocusGraph(ctx,*f);ctx->Yield(5);auto& editor=f->session->plotEditors[layer];
        IM_CHECK(editor.legendCanvas.has_value());const auto page=*editor.legendCanvas;
        auto* tools=OverlayWindow("##tools-overlay");auto* types=OverlayWindow("##plot-types-overlay");
        IM_CHECK(tools!=nullptr);IM_CHECK(types!=nullptr);
        // Neither palette is a dock / floating window any more: no title bar, no layout column.
        for(auto* window:GImGui->Windows)if(window->Active && !(window->Flags&ImGuiWindowFlags_ChildWindow)) {
            const std::string_view name=window->Name;
            IM_CHECK(!name.starts_with("Tools") && name.find("Graphs Toolbar")==std::string_view::npos);
        }
        IM_CHECK_EQ(tools->DockId,0u);IM_CHECK_EQ(types->DockId,0u);IM_CHECK(tools->ParentWindow!=nullptr);
        // Both strips are slim: the tools strip a narrow column, the plot-type strip a bottom row.
        // OWN1210-4 (owner 12-10): they sit in a reserved band left of / below the page, so they never cover axis or tick labels.
        IM_CHECK_LE(tools->Pos.x+tools->Size.x,page[0]+1.f);IM_CHECK_GE(tools->Pos.y,page[1]);IM_CHECK_LE(tools->Pos.y+tools->Size.y,page[3]);
        IM_CHECK_LT(tools->Size.x,(page[2]-page[0])*.12f);
        IM_CHECK_GE(types->Pos.y,page[3]-1.f);IM_CHECK_LE(types->Pos.x+types->Size.x,page[2]+1.f);
        // Only the strip band is carved out of the graph area.
        IM_CHECK_LT(std::abs(page[0]-(tools->Pos.x+tools->Size.x)),20.f);
        // Buttons still run the shared commands; the View menu entry (keyboard reachable) hides and restores the strip.
        ctx->SetRef(tools);ctx->ItemClick(ImHashStr(ICON_FA_LOCATION_CROSSHAIRS,0,ImHashStr("tool_screen",0,tools->ID)));ctx->Yield(3);
        IM_CHECK(doc.graphViews.at(layer).reader.tool==plot::PlotTool::ScreenReader);
        ctx->SetRef("");ObjectCapture(ctx,"OWN-28-tools-overlay-after.png");
        ctx->SetRef(OverlayWindow("##tools-overlay"));ctx->ItemClick(ImHashStr(ICON_FA_ARROW_POINTER,0,ImHashStr("reader_end",0,OverlayWindow("##tools-overlay")->ID)));ctx->Yield(3);
        IM_CHECK(doc.graphViews.at(layer).reader.tool==plot::PlotTool::Pointer);
        ctx->SetRef("");ctx->MenuClick("//##MainMenuBar/View/Tools");ctx->Yield(4);IM_CHECK(OverlayWindow("##tools-overlay")==nullptr);
        ctx->MenuClick("//##MainMenuBar/View/Tools");ctx->Yield(4);IM_CHECK(OverlayWindow("##tools-overlay")!=nullptr);
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("OWN29_InPlaceTextEditorHasNoBackgroundBox",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        auto object=p.object(layer);std::get<pl::Layer>(object.data).spec.annotations={{.1,.8,"Fit parameters",true}};
        doc.Execute(p.change("Annotation fixture",{std::move(object)}));FocusGraph(ctx,*f);ctx->Yield(6);
        auto& editor=f->session->plotEditors[layer];const plot::InlineTextTarget* target=nullptr;
        for(const auto& candidate:editor.inlineTargets)if(candidate.annotation)target=&candidate;
        IM_CHECK(target!=nullptr);const auto text=target->rect;const float fontPx=target->fontPx;
        ObjectCapture(ctx,"OWN-29-before-edit.png");
        ctx->MouseMoveToPos({text[0]+4,text[1]+4});ctx->Yield(2);ctx->MouseDoubleClick(0);ctx->Yield(4);
        IM_CHECK(editor.inlineEdit.has_value());
        const auto field=Item(ctx,"##inline-text");IM_CHECK_NE(field,0u);
        const auto info=ctx->ItemInfo(field);IM_CHECK_NE(info.ID,0u);
        // In place: the field starts exactly where the text is painted and is as tall as the text itself (no frame padding), in the text's own size.
        IM_CHECK_LT(std::abs(info.RectFull.Min.x-text[0]),2.f);IM_CHECK_LT(std::abs(info.RectFull.Min.y-text[1]),2.f);
        IM_CHECK_LT(std::abs(info.RectFull.GetHeight()-fontPx),1.5f);
        // No filled box: no vertex of the hosting window paints any frame-background colour inside the field.
        ImGuiWindow* host=info.Window;IM_CHECK(host!=nullptr);
        const ImU32 frames[]={ImGui::GetColorU32(ImGuiCol_FrameBg),ImGui::GetColorU32(ImGuiCol_FrameBgHovered),ImGui::GetColorU32(ImGuiCol_FrameBgActive)};
        int filled=0;
        for(const auto& v:host->DrawList->VtxBuffer)
            if(info.RectFull.Contains(v.pos))for(const auto colour:frames)if(v.col==colour)++filled;
        IM_CHECK_EQ(filled,0);
        ObjectCapture(ctx,"OWN-29-editing.png");
        ctx->KeyCharsReplace("Edited in place");ctx->KeyPress(ImGuiKey_Enter);ctx->Yield(5);
        IM_CHECK_EQ(std::get<pl::Layer>(p.object(layer).data).spec.annotations.front().text,std::string("Edited in place"));
    });
    add("OWN30_PlotAbsorbsCurvesColumnResizeWithFixedMargins",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        FocusGraph(ctx,*f);ctx->Yield(5);auto& editor=f->session->plotEditors[layer];
        auto& view=f->session->views[layer];view.curvesColumn=true;
        struct Rects {std::array<float,4> plot,page;};
        const auto measure=[&](float curves)->Rects {
            view.curvesWidth=curves;ctx->Yield(6);
            IM_CHECK_RETV(editor.dataRect.has_value() && editor.legendCanvas.has_value(),(Rects{}));
            return {*editor.dataRect,*editor.legendCanvas};
        };
        const auto wide=measure(300),narrow=measure(200),widest=measure(400);
        ObjectCapture(ctx,"OWN-30-margins-after.png");
        const auto width=[](const std::array<float,4>& r){return r[2]-r[0];};
        // OWN1210-46: the N sidebar overlays the page, so resizing it moves neither the page nor the plot.
        IM_CHECK_LT(std::abs(width(narrow.plot)-width(wide.plot)),1.f);
        IM_CHECK_LT(std::abs(width(widest.plot)-width(wide.plot)),1.f);
        IM_CHECK_LT(std::abs(width(narrow.page)-width(wide.page)),1.f);
        // Margins stay constant in pixels on all four sides...
        for(const auto& other:{narrow,widest}) {
            IM_CHECK_LT(std::abs((other.plot[0]-other.page[0])-(wide.plot[0]-wide.page[0])),1.f);
            IM_CHECK_LT(std::abs((other.page[2]-other.plot[2])-(wide.page[2]-wide.plot[2])),1.f);
            IM_CHECK_LT(std::abs((other.plot[1]-other.page[1])-(wide.plot[1]-wide.page[1])),1.f);
            IM_CHECK_LT(std::abs((other.page[3]-other.plot[3])-(wide.page[3]-wide.plot[3])),1.f);
        }
        // ...and are small: the plot fills most of the page (the old fractional frame plus aspect letterbox left far more empty).
        IM_CHECK_GT(width(wide.plot)/width(wide.page),.7f);
        IM_CHECK_GT((wide.plot[3]-wide.plot[1])/(wide.page[3]-wide.page[1]),.7f);
    });
    add("OWN31_DrawnObjectsSelectResizeEditAnchorAndPersist",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);
        FocusGraph(ctx,*f);ctx->Yield(4);auto& editor=f->session->plotEditors[layer];
        const auto notes=[&]()->const std::vector<plot::Annotation>&{return std::get<pl::Layer>(p.object(layer).data).spec.annotations;};
        const auto before=notes().size();const auto index=before;
        doc.SetTool(layer,plot::PlotTool::Arrow);ctx->Yield(4);IM_CHECK(editor.dataRect.has_value());
        const auto r=*editor.dataRect;const ImVec2 centre{(r[0]+r[2])*.5f,(r[1]+r[3])*.5f};
        const ImVec2 start{centre.x-80,centre.y+40},end{centre.x+80,centre.y-40};
        ctx->MouseMoveToPos(start);ctx->Yield(2);ctx->MouseDown(0);ctx->MouseMoveToPos(end);ctx->Yield(2);ctx->MouseUp(0);ctx->Yield(4);
        IM_CHECK_EQ(notes().size(),before+1);IM_CHECK(notes().back().kind==plot::Annotation::Kind::Arrow);
        doc.EndReader();ctx->Yield(4);
        // Select by clicking the line: handles appear on both endpoints.
        ctx->MouseMoveToPos(centre);ctx->Yield(2);ctx->MouseClick(0);ctx->Yield(3);
        IM_CHECK(editor.shapeSelected.has_value());IM_CHECK_EQ(*editor.shapeSelected,index);
        ObjectCapture(ctx,"OWN-31-selected-handles.png");
        // Dragging the end handle moves only that endpoint, as one undoable edit.
        const auto original=notes()[index];auto depth=doc.undo->GetUndoDepth();
        ctx->MouseMoveToPos(end);ctx->Yield(2);ctx->MouseDown(0);ctx->MouseMoveToPos({end.x-50,end.y+30});ctx->Yield(2);ctx->MouseUp(0);ctx->Yield(4);
        IM_CHECK_EQ(notes()[index].x,original.x);IM_CHECK_EQ(notes()[index].y,original.y);
        IM_CHECK(notes()[index].x2!=original.x2 && notes()[index].y2!=original.y2);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK_EQ(notes()[index].x2,original.x2);IM_CHECK(doc.undo->Redo());ctx->Yield(3);
        // Double click on an endpoint opens the properties; every property is its own undoable edit.
        ctx->MouseMoveToPos(start);ctx->Yield(2);ctx->MouseDoubleClick(0);ctx->Yield(4);
        const auto propertiesOpen=[&] {for(auto* w:GImGui->Windows)if(w->Active && (w->Flags&ImGuiWindowFlags_Popup))return true;return false;};
        IM_CHECK(propertiesOpen());ObjectCapture(ctx,"OWN-31-properties.png");
        depth=doc.undo->GetUndoDepth();
        ctx->ItemInputValue(Item(ctx,"###Width (pt)"),3.f);ctx->Yield(3);IM_CHECK_LT(std::abs(notes()[index].widthPt-3.f),1e-4f);
        Choose(ctx,Item(ctx,"###Head"),"Filled");ctx->Yield(3);IM_CHECK(notes()[index].head==plot::Annotation::Head::Filled);
        Choose(ctx,Item(ctx,"###Anchored to"),"Page");ctx->Yield(3);
        IM_CHECK(notes()[index].pageRelative);
        const auto& canvas=*editor.legendCanvas;
        IM_CHECK_LT(std::abs(notes()[index].x-(start.x-canvas[0])/(canvas[2]-canvas[0])),.01);          // anchoring changed, the object did not move
        IM_CHECK_LT(std::abs(notes()[index].y-(canvas[3]-start.y)/(canvas[3]-canvas[1])),.01);
        IM_CHECK_GE(doc.undo->GetUndoDepth(),depth+3);
        // Persisted in the project and shared with the export path (WYSIWYG): same annotation in the saved project and in the graph snapshot.
        const auto file=std::filesystem::absolute("own31-objects.plotlab");doc.Save(file);const auto saved=pl::Project::load(file);std::filesystem::remove(file);
        const auto& reloaded=std::get<pl::Layer>(saved.object(layer).data).spec.annotations[index];
        IM_CHECK(reloaded==notes()[index]);IM_CHECK(reloaded.head==plot::Annotation::Head::Filled);IM_CHECK(reloaded.pageRelative);
        const auto snapshot=doc.SnapshotGraph(f->graph);IM_CHECK(snapshot!=nullptr);IM_CHECK(snapshot->annotations[index]==notes()[index]);
        // Delete from the properties popup, then undo.
        const auto count=notes().size();ctx->ItemClick(Item(ctx,"Delete"));ctx->Yield(4);
        IM_CHECK_EQ(notes().size(),count-1);GuiTests::ExecuteShortcut(ctx,Application::Get(),"Ctrl+Z","edit.undo");ctx->Yield(3);IM_CHECK_EQ(notes().size(),count);
        // F2 reopens the properties of the selected object instead of Plot Details.
        ctx->KeyPress(ImGuiKey_Escape);ctx->Yield(3);
        editor.shapeSelected=index;FocusGraph(ctx,*f);ctx->Yield(3);ctx->KeyPress(ImGuiKey_F2);ctx->Yield(4);IM_CHECK(propertiesOpen());IM_CHECK(!editor.details);
        ctx->KeyPress(ImGuiKey_Escape);ctx->Yield(3);
    });
    add("OWN21_PythonColumnFormulaReferencingAFormulaColumnCommitsAndClearsStale",true,[f](ImGuiTestContext* ctx) {
        // 2026-12-07 remark 21 (laptop screenshot): A = np.arange(..) formula, C635 = np.sin(A) filled, then C643 = np.cos(A) previewed correctly but
        // stayed Dirty ("previous values retained"), the column empty and the graph stale. Same chain here: formula column -> formula column -> new column.
        auto& doc=*f->session->document;auto& p=*doc.project;
        const auto numbers=[&](pl::Id column)->std::vector<double> {return std::get<std::vector<double>>(std::get<pl::Column>(p.object(column).data).values());};
        const auto setFormula=[&](pl::Id column,const char* source) {
            ctx->SetRef("");FocusSheet(ctx,*f);WorkspaceTestAccess::Select(*f->panel,f->sheet,column);ctx->Yield(2);
            ctx->MenuClick("//##MainMenuBar/Column/Set Column Values...");ctx->SetRef("Set Values");ctx->Yield(3);Choose(ctx,"###Language","Python");
            FormulaText(ctx,source);ctx->Yield(3);ctx->ItemClick("OK");ctx->SetRef("");ctx->Yield(3);
        };
        // The commit may land a few frames after OK: wait until the column holds new values, not only until it reports Clean.
        const auto waitClean=[&](pl::Id column,const std::vector<double>& before) {
            for(int frame=0;frame<900 && !(p.recomputeInfo(column).state==pl::RecomputeState::Clean && !p.recomputeInfo(column).stale && !numbers(column).empty() && numbers(column).front()==numbers(column).front() && numbers(column)!=before);++frame)ctx->Yield();
        };
        {const auto before=numbers(f->columns[0]);setFormula(f->columns[0],"np.arange(4)*0.01");waitClean(f->columns[0],before);}
        IM_CHECK_LT(std::abs(numbers(f->columns[0])[3]-0.03),1e-12);
        {const auto before=numbers(f->columns[1]);setFormula(f->columns[1],"np.sin(X)");waitClean(f->columns[1],before);}
        IM_CHECK_LT(std::abs(numbers(f->columns[1])[3]-std::sin(0.03)),1e-12);
        doc.WorksheetCommand(pl::WorksheetInsert{f->sheet,1,false,f->columns[1]});ctx->Yield(3);
        const auto third=p.children(f->sheet).back();IM_CHECK(third!=f->columns[1]);
        {const auto before=numbers(third);setFormula(third,"np.cos(X)");waitClean(third,before);}
        const auto& info=p.recomputeInfo(third);
        IM_CHECK_EQ(numbers(third).size(),4u);IM_CHECK_LT(std::abs(numbers(third)[3]-std::cos(0.03)),1e-12);
        IM_CHECK(info.state==pl::RecomputeState::Clean);IM_CHECK(!info.stale);
        FocusGraph(ctx,*f);ctx->Yield(3);
        for(auto column:p.children(f->sheet))IM_CHECK(!p.recomputeInfo(column).stale);
    });
    add("GAD-04_InterpolationMethodSelector",true,[f](ImGuiTestContext* ctx) {
        auto& workflow=f->session->document->Workflow();pl::AnalysisRecipe recipe;recipe.id="GAD-04";recipe.worksheet=f->sheet;recipe.xColumn=f->columns[0];recipe.yColumn=f->columns[1];recipe.settings.operation=pl::ScientificOperation::Interpolate;
        workflow.panel.SetRecipe(recipe);workflow.panel.open=true;ctx->Yield(4);
        Choose(ctx,Item(ctx,"###Method"),"PCHIP");ctx->Yield(3);
        IM_CHECK_EQ(workflow.panel.Recipe().settings.method,pl::AnalysisMethod::Pchip);
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"GAD-04-interpolation.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
    });
    add("KB-01_TwoPartShortcutShowsHintRunsOnceAndSaveAsIsSingle",true,[f](ImGuiTestContext* ctx) {
        // kbfix1: chords go through the live CoreLayer key path one at a time, as from the keyboard.
        auto& app=Application::Get();const auto commands=app.GetRuntimeServices().commandRegistry.lock();IM_CHECK(commands!=nullptr);if(!commands)return;
        // Every Core and PlotLab default is registered by now: a clean start has no single/prefix collision.
        const auto keys=app.GetRuntimeServices().keymapResolver.lock();IM_CHECK(keys!=nullptr);if(!keys)return;
        for(const auto& c:keys->GetConflicts())ctx->LogError("conflict %s / %s on %s",c.existingBinding.id.c_str(),c.newBinding.id.c_str(),ToString(c.newBinding.chord).c_str());
        IM_CHECK_EQ(keys->GetConflicts().size(),std::size_t{0});
        auto runs=std::make_shared<std::atomic<int>>(0);
        const auto observer=commands->AddObserver([runs](const CommandExecutionEvent& e){if(e.id.value=="window.group.next" && e.state==CommandExecutionState::Started)++*runs;});
        GuiTests::PressChord(ctx,app,"Ctrl+E");
        IM_CHECK(app.GetKeySequenceHint().find("Ctrl+E was pressed")!=std::string::npos);IM_CHECK_EQ(runs->load(),0);
        ObjectCapture(ctx,"KB-01-pending-hint.png");
        IM_CHECK(app.GetKeySequenceHint().find("Ctrl+E was pressed")!=std::string::npos);
        GuiTests::PressChord(ctx,app,"Ctrl+N");
        IM_CHECK_EQ(runs->load(),1);IM_CHECK(app.GetKeySequenceHint().find("was pressed")==std::string::npos);
        GuiTests::PressChord(ctx,app,"Ctrl+E");GuiTests::PressChord(ctx,app,"Q");   // wrong second key: swallowed, nothing runs
        IM_CHECK_EQ(runs->load(),1);IM_CHECK(app.GetKeySequenceHint().find("No shortcut Ctrl+E, Q")!=std::string::npos);
        commands->RemoveObserver(observer);
        // Ctrl+Shift+S used to be the window-duplicate prefix and shadowed Save As.
        const auto file=std::filesystem::absolute("kb01-save-as.plotlab");std::error_code ignored;std::filesystem::remove(file,ignored);
        GuiTests::SetFileDialogAnswers({Path(file)});GuiTests::PressChord(ctx,app,"Ctrl+Shift+S");ctx->Yield(5);
        IM_CHECK(std::filesystem::is_regular_file(file));
        GuiTests::SetFileDialogAnswers({});
    });
    add("BATCH-01_DialogRunPublishesSummaryWorkbook",true,[f](ImGuiTestContext* ctx) {
        auto& doc=*f->session->document;auto& workflow=doc.Workflow();
        const auto folder=std::filesystem::temp_directory_path()/"plbatch1-gui";std::filesystem::remove_all(folder);std::filesystem::create_directories(folder);
        auto& t=doc.workflowState.batchTemplate;t.name="GUI batch";t.import.mapping={{"V","V","V",pl::Role::X},{"I","I","A",pl::Role::Y}};t.x="V";t.y="I";
        t.analysis.operation=pl::ScientificOperation::LinearFit;doc.workflowState.batchFiles.clear();
        for(int i=0;i<4;++i){const auto path=folder/("iv_"+std::to_string(i)+".csv");std::ofstream out(path);out<<"V,I\n[V],[A]\n";for(int k=0;k<=5;++k)out<<k<<","<<(i+1)*k<<"\n";doc.workflowState.batchFiles.push_back(path.string());}
        ctx->MenuClick(R"(//##MainMenuBar/Analysis/Batch Processing...)");ctx->Yield(3);ctx->SetRef(UiWindow("Batch Processing"));
        const auto before=doc.undo->GetUndoDepth();
        ctx->ItemClick(Item(ctx,"Run"));
        for(int frame=0;frame<1200 && workflow.batchAnalysis.Status().stage==BatchStage::Running;++frame)ctx->Yield();
        IM_CHECK_EQ(workflow.batchAnalysis.Status().stage,BatchStage::Published);
        IM_CHECK_EQ(workflow.batchAnalysis.Status().analysed,4u);IM_CHECK_EQ(doc.undo->GetUndoDepth(),before+1);
        const auto book=workflow.batchAnalysis.Status().workbook;IM_CHECK(doc.project->objects().contains(book));IM_CHECK_EQ(doc.project->object(book).name,std::string("GUI batch"));
        const auto sheet=doc.project->children(book).front();IM_CHECK_EQ(std::get<pl::Worksheet>(doc.project->object(sheet).data).rows.size(),4u);
        ctx->CaptureReset();ImStrncpy(ctx->CaptureArgs->InOutputFile,"BATCH-01-dialog.png",IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));IM_CHECK(ctx->CaptureScreenshot());
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);std::filesystem::remove_all(folder);
    });

    add("LAP-44_TwoLayerObjectsSelectMoveEditDelete",true,[f](ImGuiTestContext* ctx) {
        const auto t=OwnerTwoLayers(ctx,*f);auto& doc=*f->session->document;auto& p=*doc.project;
        const auto notes=[&](pl::Id l)->const std::vector<plot::Annotation>&{return std::get<pl::Layer>(p.object(l).data).spec.annotations;};
        // The owner points arrows at curves: the head of each arrow ends ON a data point of its layer's curve.
        struct Drawn {pl::Id layer;ImVec2 start,end;};std::vector<Drawn> drawn;
        for(const auto& [layer,y]:{std::pair{t.first,6.},std::pair{t.second,std::exp(3.)}}) {
            ActivateLayer(ctx,*f,layer);WorkspaceTestAccess::Run(*f->panel,"tool_arrow");ctx->Yield(3);
            const auto end=ReaderPixel(*f,layer,3,y);const ImVec2 start{end.x-120,end.y+70};
            Drag(ctx,start,end);
            IM_CHECK_EQ(notes(layer).size(),1u);if(notes(layer).empty())return;
            IM_CHECK(notes(layer).front().kind==plot::Annotation::Kind::Arrow);drawn.push_back({layer,start,end});
            doc.EndReader();ctx->Yield(3);
        }
        auto& first=f->session->plotEditors[t.first];auto& second=f->session->plotEditors[t.second];
        first.shapeSelected.reset();second.shapeSelected.reset();ActivateLayer(ctx,*f,t.second);ctx->MouseMoveToPos({20,20});ctx->Yield(3);
        ObjectCapture(ctx,"LAP-44-two-layers-arrows.png");
        // Layer1's arrow under the Layer2 overlay, clicked 3 px from its head where it touches Layer1's curve: the arrow wins and Layer1 becomes active.
        const auto along=[](const Drawn& d,float k){return ImVec2{d.end.x+(d.start.x-d.end.x)*k,d.end.y+(d.start.y-d.end.y)*k};};
        ctx->MouseMoveToPos(along(drawn[0],.025f));ctx->Yield(3);ctx->MouseClick(0);ctx->Yield(4);
        IM_CHECK(first.shapeSelected.has_value());IM_CHECK(!second.shapeSelected.has_value());IM_CHECK_EQ(pl::activeLayer(p,f->graph),t.first);
        ObjectCapture(ctx,"LAP-44-layer1-arrow-selected.png");
        // Drag the body: one undoable move of Layer1's arrow; Layer2's arrow stays.
        const auto before=notes(t.first).front();const auto other=notes(t.second).front();const auto depth=doc.undo->GetUndoDepth();
        Drag(ctx,along(drawn[0],.5f),{along(drawn[0],.5f).x+40,along(drawn[0],.5f).y-30});
        IM_CHECK(notes(t.first).front().x!=before.x);IM_CHECK(notes(t.second).front()==other);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        // Double click opens its properties (one undoable edit per property).
        const ImVec2 middle{along(drawn[0],.5f).x+40,along(drawn[0],.5f).y-30};
        ctx->MouseMoveToPos(middle);ctx->Yield(2);ctx->MouseDoubleClick(0);ctx->Yield(4);
        const auto propertiesOpen=[&] {for(auto* w:GImGui->Windows)if(w->Active && (w->Flags&ImGuiWindowFlags_Popup))return true;return false;};
        IM_CHECK(propertiesOpen());ObjectCapture(ctx,"LAP-44-layer1-arrow-properties.png");
        ctx->ItemInputValue(Item(ctx,"###Width (pt)"),3.f);ctx->Yield(3);IM_CHECK_LT(std::abs(notes(t.first).front().widthPt-3.f),1e-4f);
        ctx->KeyPress(ImGuiKey_Escape);ctx->PopupCloseAll();ctx->Yield(3);
        // Layer2's arrow head lies on the exp() curve: clicking it selects that arrow (not the curve), moves the selection to Layer2 ...
        ctx->MouseMoveToPos(along(drawn[1],.025f));ctx->Yield(3);ctx->MouseClick(0);ctx->Yield(4);
        IM_CHECK(second.shapeSelected.has_value());IM_CHECK(!first.shapeSelected.has_value());IM_CHECK_EQ(pl::activeLayer(p,f->graph),t.second);
        IM_CHECK(second.graphSelection.empty());
        // ... and Delete removes it; Undo brings it back.
        FocusGraph(ctx,*f);GuiTests::ExecuteShortcut(ctx,Application::Get(),"Delete","plotlab.ui.clear");ctx->Yield(4);
        IM_CHECK(notes(t.second).empty());IM_CHECK_EQ(notes(t.first).size(),1u);
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK_EQ(notes(t.second).size(),1u);
        ObjectCapture(ctx,"LAP-44-after.png");IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("LAP-38_DeleteRemovesSelectedCurveFromItsLayer",true,[f](ImGuiTestContext* ctx) {
        const auto t=OwnerTwoLayers(ctx,*f);auto& doc=*f->session->document;auto& p=*doc.project;
        const auto curves=p.children(t.first).size();const auto curve=p.children(t.first).front();
        // Layer2 (overlay) is active and on top; the click on Layer1's first curve selects it and activates Layer1, as in Origin.
        ctx->MouseMoveToPos(ReaderPixel(*f,t.first,2.5,5));ctx->Yield(3);ctx->MouseClick(0);ctx->Yield(4);
        auto& editor=f->session->plotEditors[t.first];
        IM_CHECK_EQ(pl::activeLayer(p,f->graph),t.first);IM_CHECK_EQ(editor.graphSelection,std::to_string(curve));
        ObjectCapture(ctx,"LAP-38-curve-selected.png");
        GuiTests::ExecuteShortcut(ctx,Application::Get(),"Delete","plotlab.ui.clear");ctx->Yield(4);
        IM_CHECK_EQ(p.children(t.first).size(),curves-1);IM_CHECK(!p.objects().contains(curve));
        IM_CHECK_EQ(p.children(t.second).size(),1u);             // the other layer keeps its curve
        ObjectCapture(ctx,"LAP-38-after-delete.png");
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK_EQ(p.children(t.first).size(),curves);
    });
    add("LAP-46_DeleteHidesSelectedAxisAndRemovesAxesOnlyLayer",true,[f](ImGuiTestContext* ctx) {
        const auto t=OwnerTwoLayers(ctx,*f);auto& doc=*f->session->document;auto& p=*doc.project;
        const auto spec=[&](pl::Id l)->const plot::PlotSpec&{return std::get<pl::Layer>(p.object(l).data).spec;};
        auto& editor=f->session->plotEditors[t.second];IM_CHECK(editor.dataRect.has_value());if(!editor.dataRect)return;
        const auto r=*editor.dataRect;
        IM_CHECK(spec(t.second).right.has_value() && spec(t.second).right->visible);
        // Click Layer2's right axis (its tick labels), Delete: the axis disappears (undoable).
        ctx->MouseMoveToPos({r[2]+12,(r[1]+r[3])*.5f});ctx->Yield(3);ctx->MouseClick(0);ctx->Yield(4);
        IM_CHECK(editor.selectedAxis==plot::AxisSide::Right);ObjectCapture(ctx,"LAP-46-axis-selected.png");
        GuiTests::ExecuteShortcut(ctx,Application::Get(),"Delete","plotlab.ui.clear");ctx->Yield(4);
        IM_CHECK(!spec(t.second).right || !spec(t.second).right->visible);
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK(spec(t.second).right && spec(t.second).right->visible);
        // An extra numeric axis from Graph > New Layer (Axes) is a layer without curves: Delete on its axis removes that layer.
        const auto layers=p.children(f->graph).size();WorkspaceTestAccess::Run(*f->panel,"add_layer_offset_right_y");ctx->Yield(5);
        IM_CHECK_EQ(p.children(f->graph).size(),layers+1);const auto extra=pl::activeLayer(p,f->graph);IM_CHECK(p.children(extra).empty());
        ObjectCapture(ctx,"LAP-46-extra-axis.png");
        f->session->plotEditors[extra].selectedAxis=plot::AxisSide::Right;   // ponytail: set like the click above; the offset axis position varies
        GuiTests::ExecuteShortcut(ctx,Application::Get(),"Delete","plotlab.ui.clear");ctx->Yield(4);
        IM_CHECK_EQ(p.children(f->graph).size(),layers);IM_CHECK(!p.objects().contains(extra));
        ObjectCapture(ctx,"LAP-46-after.png");
    });
    add("LAP-40_ShareAxisStyleUntickAndLabelsPerAxis",true,[f](ImGuiTestContext* ctx) {
        const auto t=OwnerTwoLayers(ctx,*f);auto& doc=*f->session->document;auto& p=*doc.project;(void)doc;
        const auto spec=[&](pl::Id l)->const plot::PlotSpec&{return std::get<pl::Layer>(p.object(l).data).spec;};
        ActivateLayer(ctx,*f,t.first);auto& editor=f->session->plotEditors[t.first];
        editor.axisDialog=plot::AxisSide::Bottom;editor.axisSection=0;ctx->Yield(4);
        const auto share=[&]{const auto id=Item(ctx,"###Share axis style for all axes");IM_CHECK_NE(id,0u);ctx->ItemClick(id);ctx->Yield(4);};
        share();IM_CHECK(spec(t.first).x.shareStyle && spec(t.first).y.shareStyle);
        ObjectCapture(ctx,"LAP-40-shared.png");
        share();IM_CHECK(!spec(t.first).x.shareStyle && !spec(t.first).y.shareStyle);   // unticks for every axis of the layer
        ObjectCapture(ctx,"LAP-40-unshared.png");
        // LAP-41: Show tick labels off on the bottom axis leaves the left axis labels on.
        editor.axisSection=2;editor.axisScrollTo=-2;ctx->Yield(3);   // -2 = select the tab, as the context menu does
        const auto labels=Item(ctx,"###Show tick labels");IM_CHECK_NE(labels,0u);ctx->ItemClick(labels);ctx->Yield(4);
        IM_CHECK(!spec(t.first).x.labelsVisible);IM_CHECK(spec(t.first).y.labelsVisible);
        ObjectCapture(ctx,"LAP-41-bottom-labels-off.png");
        ctx->ItemClick(Item(ctx,"OK"));ctx->Yield(3);
    });
    add("LAP-43_AxisEditorFollowsTreeLayerSelection",true,[f](ImGuiTestContext* ctx) {
        const auto t=OwnerTwoLayers(ctx,*f);auto& doc=*f->session->document;auto& p=*doc.project;(void)doc;
        const auto spec=[&](pl::Id l)->const plot::PlotSpec&{return std::get<pl::Layer>(p.object(l).data).spec;};
        ActivateLayer(ctx,*f,t.first);auto& editor=f->session->plotEditors[t.first];
        editor.axisDialog=plot::AxisSide::Bottom;editor.axisSection=0;ctx->Yield(4);
        // Tree: Layer1 > Bottom/Left/Top/Right, Layer2 > ... The second "Right" row is Layer2 > Right.
        const auto right=NthItem(ctx,"Axis editor","      Right",1);IM_CHECK_NE(right,0u);ctx->ItemClick(right);ctx->Yield(6);
        IM_CHECK_EQ(editor.axisLayer,t.second);IM_CHECK(editor.axisDialog==plot::AxisSide::Right);
        // The Show boxes are Layer2's: Right on, Bottom/Left off and marked as drawn by Layer1.
        IM_CHECK(UiText(ctx).find("Shown by Layer1")!=std::string::npos);ObjectCapture(ctx,"LAP-43-layer2-right.png");
        const auto layer1=spec(t.first);
        const auto bottom=Item(ctx,"###Show Bottom axis");IM_CHECK_NE(bottom,0u);ctx->ItemClick(bottom);ctx->Yield(4);
        IM_CHECK(spec(t.second).x.visible);IM_CHECK(spec(t.first).x==layer1.x);      // the click edits Layer2, never Layer1
        const auto showRight=Item(ctx,"###Show Right axis");IM_CHECK_NE(showRight,0u);ctx->ItemClick(showRight);ctx->Yield(4);
        IM_CHECK(spec(t.second).right && !spec(t.second).right->visible);
        ObjectCapture(ctx,"LAP-43-after.png");
        ctx->ItemClick(Item(ctx,"Cancel"));ctx->Yield(3);
        IM_CHECK(spec(t.second).right && spec(t.second).right->visible);IM_CHECK(!spec(t.second).x.visible);   // Cancel restores Layer2
    });
    add("LAP-39_PointerDragDoesNotMoveCurveAndRescaleReachesOverlay",true,[f](ImGuiTestContext* ctx) {
        const auto t=OwnerTwoLayers(ctx,*f);auto& doc=*f->session->document;(void)doc;
        auto& view=f->session->views[t.second];IM_CHECK(view.viewport.has_value());if(!view.viewport)return;
        const auto before=*view.viewport;
        // Pointer: a left drag on the exp() curve does not slide it (no pan of the overlay's Y axis).
        const auto a=ReaderPixel(*f,t.second,2.5,std::exp(2.5));Drag(ctx,a,{a.x,a.y-80});
        IM_CHECK_LT(std::abs(view.viewport->minY-before.minY),1e-9);IM_CHECK_LT(std::abs(view.viewport->maxY-before.maxY),1e-9);
        ObjectCapture(ctx,"LAP-39-after-left-drag.png");
        // The middle button still pans; then Ctrl+R with Layer1 active brings Layer2's curve back too.
        Drag(ctx,a,{a.x,a.y-150},ImGuiMouseButton_Middle);ctx->Yield(30);
        IM_CHECK_GT(std::abs(view.viewport->minY-before.minY),1e-6);
        ActivateLayer(ctx,*f,t.first);FocusGraph(ctx,*f);
        GuiTests::ExecuteShortcut(ctx,Application::Get(),"Ctrl+R","plotlab.ui.rescale");ctx->Yield(6);
        IM_CHECK_LE(view.viewport->minY,std::exp(1.)+1e-9);IM_CHECK_GE(view.viewport->maxY,std::exp(4.)-1e-9);
        ObjectCapture(ctx,"LAP-39-after-rescale.png");
    });
    add("LAP-42_ShareRangesLinkChosenAxisVisibly",true,[f](ImGuiTestContext* ctx) {
        const auto t=OwnerTwoLayers(ctx,*f);auto& doc=*f->session->document;auto& p=*doc.project;
        const auto chart=[&](pl::Id layer)->ImPlotPlot*{const auto& s=f->session->plotEditors.at(layer).surface;return s?GImPlot->Plots.GetByKey(s->inputId):nullptr;};
        IM_CHECK(chart(t.first)!=nullptr && chart(t.second)!=nullptr);if(!chart(t.first) || !chart(t.second))return;
        const auto y1=chart(t.first)->Axes[ImAxis_Y1].Range;const auto y2=chart(t.second)->Axes[ImAxis_Y1].Range;
        IM_CHECK_GT(std::abs(y1.Max-y2.Max),1.);                                     // exp() needs its own Y range
        FocusGraph(ctx,*f);IM_CHECK(doc.commands->Execute(CommandID{"plotlab.ui.layers"}));ctx->Yield(3);
        Choose(ctx,Item(ctx,"###Share Y range"),(p.object(t.first).name+"###layer"+std::to_string(t.first)).c_str());ctx->Yield(6);
        IM_CHECK_EQ(std::get<pl::Layer>(p.object(t.second).data).sharedY,t.first);
        const auto linked=chart(t.second)->Axes[ImAxis_Y1].Range;
        IM_CHECK_LT(std::abs(linked.Min-chart(t.first)->Axes[ImAxis_Y1].Range.Min),1e-6);IM_CHECK_LT(std::abs(linked.Max-chart(t.first)->Axes[ImAxis_Y1].Range.Max),1e-6);
        ObjectCapture(ctx,"LAP-42-shared-y.png");
        Choose(ctx,Item(ctx,"###Share Y range"),"Independent");ctx->Yield(6);
        IM_CHECK_EQ(std::get<pl::Layer>(p.object(t.second).data).sharedY,0u);
        ctx->PopupCloseAll();ctx->Yield(3);ObjectCapture(ctx,"LAP-42-independent.png");
    });
    add("LAP-36_TextToolTextResizesByShortcutAndHandle",true,[f](ImGuiTestContext* ctx) {
        const auto t=OwnerTwoLayers(ctx,*f);auto& doc=*f->session->document;auto& p=*doc.project;(void)doc;
        const auto notes=[&]()->const std::vector<plot::Annotation>&{return std::get<pl::Layer>(p.object(t.second).data).spec.annotations;};
        auto& editor=f->session->plotEditors[t.second];IM_CHECK(editor.dataRect.has_value());if(!editor.dataRect)return;
        const auto r=*editor.dataRect;
        WorkspaceTestAccess::Run(*f->panel,"tool_text");ctx->Yield(3);
        ctx->MouseMoveToPos({r[0]+(r[2]-r[0])*.3f,r[1]+(r[3]-r[1])*.3f});ctx->Yield(2);ctx->MouseClick(0);ctx->Yield(4);
        ctx->KeyCharsReplace("$\\alpha$ text");ctx->KeyPress(ImGuiKey_Enter);ctx->Yield(5);
        IM_CHECK_EQ(notes().size(),1u);if(notes().empty())return;
        doc.EndReader();ctx->Yield(3);
        const auto box=[&]()->std::optional<std::array<float,4>>{for(const auto& c:editor.inlineTargets)if(c.annotation && !c.fresh && c.index==0)return c.rect;return std::nullopt;};
        IM_CHECK(box().has_value());if(!box())return;
        ctx->MouseMoveToPos({((*box())[0]+(*box())[2])*.5f,((*box())[1]+(*box())[3])*.5f});ctx->Yield(2);ctx->MouseClick(0);ctx->Yield(3);
        IM_CHECK(editor.shapeSelected==std::optional<std::size_t>{0});
        const auto font=[&]{return notes().front().fontSizePt;};const float start=font();
        ctx->KeyPress(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_Period);ctx->Yield(4);
        IM_CHECK_GT(font(),start);const float stepped=font();
        ObjectCapture(ctx,"LAP-36-after-shortcut.png");
        // Bottom-right handle dragged down: the text grows with the box.
        const auto b=*box();Drag(ctx,{b[2],b[3]},{b[2]+20,b[3]+(b[3]-b[1])});
        IM_CHECK_GT(font(),stepped*1.5f);
        ObjectCapture(ctx,"LAP-36-after-handle.png");
        ctx->KeyPress(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_Comma);ctx->Yield(4);IM_CHECK_LT(font(),stepped*2.5f);
    });
    add("LAP-37_FitLayerPageAndAxisTitleOrLabelsFont",true,[f](ImGuiTestContext* ctx) {
        const auto t=OwnerTwoLayers(ctx,*f);auto& doc=*f->session->document;auto& p=*doc.project;
        const auto frame=[&](pl::Id l){return std::get<pl::Layer>(p.object(l).data).frame;};
        for(auto layer:{t.first,t.second}){auto l=std::get<pl::Layer>(p.object(layer).data);l.frame={.1,.2,.5,.6};doc.Execute(pl::editLayer(p,layer,std::move(l)));}
        ActivateLayer(ctx,*f,t.first);FocusGraph(ctx,*f);ctx->Yield(4);ObjectCapture(ctx,"LAP-37-small-layers.png");
        const auto width=std::get<pl::Graph>(p.object(f->graph).data).widthMm;
        ctx->MenuClick("//##MainMenuBar/Graph/Fit Page to Layers");ctx->Yield(5);
        IM_CHECK_LT(std::abs(std::get<pl::Graph>(p.object(f->graph).data).widthMm-width*.5),1e-6);
        for(auto layer:{t.first,t.second}){const auto g=frame(layer);IM_CHECK_LT(std::abs(g[0]),1e-9);IM_CHECK_LT(std::abs(g[2]-1),1e-9);IM_CHECK_LT(std::abs(g[3]-1),1e-9);}
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK_LT(std::abs(frame(t.first)[2]-.5),1e-9);
        ctx->MenuClick("//##MainMenuBar/Graph/Fit Layer to Page");ctx->Yield(5);
        IM_CHECK(frame(t.first)==(std::array<double,4>{0,0,1,1}));IM_CHECK_LT(std::abs(frame(t.second)[2]-.5),1e-9);
        ObjectCapture(ctx,"LAP-37-fit-layer-to-page.png");
        // Ctrl+Shift+> on the selected axis TITLE grows only the title; on the tick labels only the labels.
        auto& editor=f->session->plotEditors[t.first];ctx->Yield(4);
        const plot::InlineTextTarget* title=nullptr;for(const auto& c:editor.inlineTargets)if(!c.annotation && c.side==plot::AxisSide::Bottom)title=&c;
        IM_CHECK(title!=nullptr);if(!title)return;
        const auto spec=[&]()->const plot::PlotSpec&{return std::get<pl::Layer>(p.object(t.first).data).spec;};
        const float labels=spec().x.labels.fontSizePt,titleSize=spec().x.title.fontSizePt;
        ctx->MouseMoveToPos({(title->rect[0]+title->rect[2])*.5f,(title->rect[1]+title->rect[3])*.5f});ctx->Yield(2);ctx->MouseClick(0);ctx->Yield(3);
        IM_CHECK(editor.selectedAxis==plot::AxisSide::Bottom);IM_CHECK(editor.selectedAxisTitle);
        ctx->KeyPress(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_Period);ctx->Yield(4);
        IM_CHECK_GT(spec().x.title.fontSizePt,titleSize);IM_CHECK_EQ(spec().x.labels.fontSizePt,labels);
        ObjectCapture(ctx,"LAP-37-title-selected.png");
        const auto r=*editor.dataRect;ctx->MouseMoveToPos({(r[0]+r[2])*.5f,r[3]+6});ctx->Yield(2);ctx->MouseClick(0);ctx->Yield(3);
        IM_CHECK(editor.selectedAxis==plot::AxisSide::Bottom);IM_CHECK(!editor.selectedAxisTitle);
        const float grown=spec().x.title.fontSizePt;
        ctx->KeyPress(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_Period);ctx->Yield(4);
        IM_CHECK_GT(spec().x.labels.fontSizePt,labels);IM_CHECK_EQ(spec().x.title.fontSizePt,grown);
        ObjectCapture(ctx,"LAP-37-labels-selected.png");
    });
    // LAP-33 (owner 12-15): the legend mini toolbar stays inside the graph window, off the data area when there is room, and wraps
    // into more rows in a narrow window instead of running past its right edge.
    add("LAP-33_LegendToolbarInsideWindowAndOffPlot",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        auto& doc=*f->session->document;const auto layer=pl::activeLayer(*doc.project,f->graph);auto& editor=f->session->plotEditors[layer];
        const auto key="###Graph: "+std::to_string(doc.project->id())+":"+std::to_string(f->graph);
        const auto graphWindow=[&]{ImGuiWindow* window=nullptr;for(auto* candidate:GImGui->Windows)if(candidate->Active && std::string_view(candidate->Name).ends_with(key))window=candidate;return window;};
        const auto check=[&](const char* shot,bool narrow) {
            ctx->Yield(6);IM_CHECK(editor.legendRect.has_value() && editor.legendCanvas.has_value() && editor.dataRect.has_value());
            if(!editor.legendRect || !editor.legendCanvas || !editor.dataRect)return;
            const auto r=*editor.legendRect;ctx->MouseMoveToPos({r[0]+2,r[1]+2});ctx->MouseClick();ctx->Yield(6);IM_CHECK(editor.legendSelected);
            auto* toolbar=UiWindow("Legend toolbar###");IM_CHECK(toolbar!=nullptr);if(!toolbar)return;
            const auto page=*editor.legendCanvas;const auto data=*editor.dataRect;
            IM_CHECK_GE(toolbar->Pos.x,page[0]-.5f);IM_CHECK_LE(toolbar->Pos.x+toolbar->Size.x,page[2]+.5f);   // inside the graph window
            IM_CHECK_GE(toolbar->Pos.y,page[1]-.5f);IM_CHECK_LE(toolbar->Pos.y+toolbar->Size.y,page[3]+.5f);
            auto* graph=graphWindow();IM_CHECK(graph!=nullptr);                                               // drawn over the graph window
            if(graph)IM_CHECK_GT(ImGui::FindWindowDisplayIndex(toolbar),ImGui::FindWindowDisplayIndex(graph->RootWindowDockTree));
            const float row=ImGui::GetFrameHeight()+8;
            if(narrow)IM_CHECK_GT(toolbar->Size.y,row+4);                                                    // wrapped into rows
            else IM_CHECK(toolbar->Pos.y+toolbar->Size.y<=data[1]+.5f || toolbar->Pos.y>=data[3]-.5f);      // one row, off the data area
            ObjectCapture(ctx,shot);
            ctx->ItemClick(ImHashStr("X##close-legend-toolbar",0,toolbar->ID));ctx->Yield(3);IM_CHECK(!editor.legendSelected);
        };
        check("LAP-33-wide.png",false);
        // Narrow window: undock the graph and make it 430 px wide (the toolbar is ~600 px in one row).
        auto* window=graphWindow();IM_CHECK(window!=nullptr);if(!window)return;
        const std::string name=window->Name;ctx->UndockWindow(name.c_str());ctx->Yield(3);
        ctx->WindowMove(name.c_str(),{360,80});ctx->WindowResize(name.c_str(),{430,560});ctx->Yield(8);
        check("LAP-33-narrow.png",true);
        DockDocuments(ctx,*f);
    });
    // LAP-35 (owner 12-15): the default legend follows the theme: entry text in the page ink (white on the dark theme, black on the
    // light one) and a frame of good contrast; export uses the same rule (golden dark_page_arrhenius).
    add("LAP-35_LegendFollowsThemeDarkAndLight",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        auto& doc=*f->session->document;const auto layer=pl::activeLayer(*doc.project,f->graph);auto& editor=f->session->plotEditors[layer];
        editor.selected.clear();editor.graphSelection.clear();editor.legendSelected=false;ctx->MouseMoveToPos({4,4});
        const auto check=[&](const char* shot,bool dark) {
            ImGuiCaptureImageBuf captured;ctx->Yield(6);IM_CHECK(editor.legendRect.has_value());if(!editor.legendRect)return;
            ctx->CaptureReset();ctx->CaptureArgs->InOutputImageBuf=&captured;ImStrncpy(ctx->CaptureArgs->InOutputFile,shot,IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile));
            const bool ok=ctx->CaptureScreenshot();ctx->CaptureArgs->InOutputImageBuf=nullptr;IM_CHECK(ok);IM_CHECK(captured.SaveFile(shot));if(!ok)return;
            const auto pixel=[&](int x,int y){const auto c=captured.Data[std::clamp(y,0,captured.Height-1)*captured.Width+std::clamp(x,0,captured.Width-1)];
                return std::array<int,3>{int(c&255),int((c>>8)&255),int((c>>16)&255)};};
            const auto r=*editor.legendRect;int ink=0;
            for(int y=int(r[1])+3;y<int(r[3])-3;++y)for(int x=int(r[0])+3;x<int(r[2])-3;++x) {   // inside the frame
                const auto c=pixel(x,y);if(dark?std::min({c[0],c[1],c[2]})>120:std::max({c[0],c[1],c[2]})<120)++ink;
            }
            IM_CHECK_GT(ink,4);                                    // entry text in the page ink (old dark-theme legend: 0, black text)
            int frame=dark?0:255;const int y=int((r[1]+r[3])*.5f);
            for(int x=int(r[0])-1;x<=int(r[0])+2;++x){const auto c=pixel(x,y);const int l=(c[0]+c[1]+c[2])/3;frame=dark?std::max(frame,l):std::min(frame,l);}
            if(dark)IM_CHECK_GE(frame,120);else IM_CHECK_LE(frame,110);   // frame: light grey on dark, dark grey on light
        };
        check("LAP-35-dark.png",true);
        const auto style=ImGui::GetStyle();ImGui::StyleColorsLight();ctx->Yield(3);
        check("LAP-35-light.png",false);
        ImGui::GetStyle()=style;ctx->Yield(2);
    });
    // LAP-45 (owner 12-15, Origin Object Properties > Dimensions): a rectangle shows centre, width, height and rotation; every change
    // is live and undoable; a rotated box is drawn, hit and resized rotated (handles turn with it, the opposite corner stays).
    add("LAP-45_RectangleDimensionsAndRotation",true,[f](ImGuiTestContext* ctx) {
        FocusGraph(ctx,*f);ctx->Yield(3);
        auto& doc=*f->session->document;auto& p=*doc.project;const auto layer=pl::activeLayer(p,f->graph);auto& editor=f->session->plotEditors[layer];
        const auto notes=[&]()->const std::vector<plot::Annotation>&{return std::get<pl::Layer>(p.object(layer).data).spec.annotations;};
        IM_CHECK(editor.dataRect.has_value());if(!editor.dataRect)return;
        const auto r=*editor.dataRect;
        WorkspaceTestAccess::Run(*f->panel,"tool_rect");ctx->Yield(3);
        Drag(ctx,{r[0]+(r[2]-r[0])*.30f,r[1]+(r[3]-r[1])*.30f},{r[0]+(r[2]-r[0])*.62f,r[1]+(r[3]-r[1])*.62f});
        IM_CHECK_EQ(notes().size(),1u);if(notes().empty())return;doc.EndReader();ctx->Yield(3);
        IM_CHECK(notes().front().kind==plot::Annotation::Kind::Rectangle);
        editor.shapeSelected=0;editor.shapePropertiesRequest=true;ctx->Yield(4);
        for(const char* label:{"###Centre X","###Centre Y","###Width","###Height","###Rotation"})IM_CHECK_NE(Item(ctx,label),0u);
        ObjectCapture(ctx,"LAP-45-dimensions.png");
        const auto start=notes().front();const double cx=(start.x+start.x2)*.5,cy=(start.y+start.y2)*.5,width=std::abs(start.x2-start.x);
        const auto depth=doc.undo->GetUndoDepth();
        ctx->ItemInputValue(Item(ctx,"###Width"),float(width*1.5));ctx->Yield(3);
        IM_CHECK_LT(std::abs(std::abs(notes().front().x2-notes().front().x)-width*1.5),width*1e-4);              // width applied ...
        IM_CHECK_LT(std::abs((notes().front().x+notes().front().x2)*.5-cx),width*1e-4);                          // ... about the centre
        IM_CHECK_LT(std::abs((notes().front().y+notes().front().y2)*.5-cy),width*1e-4);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+1);
        ctx->ItemInputValue(Item(ctx,"###Rotation"),30.f);ctx->Yield(3);
        IM_CHECK_LT(std::abs(notes().front().rotationDeg-30.f),1e-4f);IM_CHECK_EQ(doc.undo->GetUndoDepth(),depth+2);    // one undo step each
        IM_CHECK(doc.undo->Undo());ctx->Yield(2);IM_CHECK_EQ(notes().front().rotationDeg,0.f);IM_CHECK(doc.undo->Redo());ctx->Yield(2);
        ctx->KeyPress(ImGuiKey_Escape);ctx->PopupCloseAll();ctx->Yield(3);
        // The turned corner (x2,y) lies outside the unturned box: a click there selects the rectangle (rotated hit test).
        const auto corners=[&]{const auto& n=notes().front();const auto a=ReaderPixel(*f,layer,n.x,n.y),b=ReaderPixel(*f,layer,n.x2,n.y2);
            const auto q=SST::PlotGeometry::RectangleCorners(a.x,a.y,b.x,b.y,n.rotationDeg);
            return std::array<ImVec2,4>{ImVec2(float(q[0][0]),float(q[0][1])),ImVec2(float(q[1][0]),float(q[1][1])),ImVec2(float(q[2][0]),float(q[2][1])),ImVec2(float(q[3][0]),float(q[3][1]))};};
        editor.shapeSelected.reset();ctx->MouseMoveToPos({r[0]+6,r[3]-6});ctx->Yield(2);
        auto q=corners();ctx->MouseMoveToPos(q[1]);ctx->Yield(3);ctx->MouseClick(0);ctx->Yield(4);
        IM_CHECK(editor.shapeSelected==std::optional<std::size_t>{0});
        ObjectCapture(ctx,"LAP-45-rotated-selected.png");
        // Drag the (x2,y2) handle outwards along the diagonal: the box grows, the opposite corner (x,y) stays put, rotation stays.
        q=corners();const ImVec2 from=q[2],to{q[2].x+(q[2].x-q[0].x)*.25f,q[2].y+(q[2].y-q[0].y)*.25f};
        const auto before=doc.undo->GetUndoDepth();Drag(ctx,from,to);
        const auto after=corners();
        IM_CHECK_EQ(doc.undo->GetUndoDepth(),before+1);IM_CHECK_LT(std::abs(notes().front().rotationDeg-30.f),1e-4f);
        IM_CHECK_LT(std::hypot(after[0].x-q[0].x,after[0].y-q[0].y),2.f);IM_CHECK_LT(std::hypot(after[2].x-to.x,after[2].y-to.y),2.f);
        ObjectCapture(ctx,"LAP-45-rotated-resized.png");
    });
    // LAP-48 (owner 12-15, Origin): a right click on a curve offers Group / Ungroup; Group opens Plot Details on that curve's Group tab.
    add("LAP-48_CurveRightClickGroupOpensGroupTab",true,[f](ImGuiTestContext* ctx) {
        const auto t=OwnerTwoLayers(ctx,*f);auto& doc=*f->session->document;auto& p=*doc.project;
        const auto group=[&](pl::Id curve){return std::get<pl::Plot>(p.object(curve).data).group;};
        const auto curves=p.children(t.first);IM_CHECK_EQ(curves.size(),2u);if(curves.size()!=2)return;
        auto& editor=f->session->plotEditors[t.first];
        const auto rightClick=[&]{ctx->MouseMoveToPos(ReaderPixel(*f,t.first,2.5,5));ctx->Yield(3);ctx->MouseClick(1);ctx->Yield(4);};
        // Layer2 (overlay) is active and on top; the right click on Layer1's first curve selects it and activates Layer1.
        rightClick();
        IM_CHECK_EQ(editor.contextCurve,std::to_string(curves.front()));IM_CHECK_EQ(pl::activeLayer(p,f->graph),t.first);
        IM_CHECK_NE(Item(ctx,"Group"),0u);ObjectCapture(ctx,"LAP-48-curve-menu.png");
        ctx->ItemClick(Item(ctx,"Group"));ctx->Yield(6);
        IM_CHECK(!group(curves[0]).empty());IM_CHECK_EQ(group(curves[0]),group(curves[1]));               // every curve of the layer
        IM_CHECK(group(t.expCurve).empty());                                                               // the other layer stays
        IM_CHECK(editor.details);IM_CHECK_EQ(editor.detailsNode,curves.front());
        IM_CHECK(UiText(ctx).find("Group: "+group(curves[0]))!=std::string::npos);                        // the Group tab is shown
        ObjectCapture(ctx,"LAP-48-group-tab.png");
        ctx->ItemClick(Item(ctx,"OK"));ctx->Yield(4);IM_CHECK(!editor.details);IM_CHECK(!group(curves[0]).empty());
        // Right click again: Ungroup (and Edit Group...) for the grouped curve; Undo brings the group back.
        rightClick();IM_CHECK_NE(Item(ctx,"Edit Group..."),0u);
        ctx->ItemClick(Item(ctx,"Ungroup"));ctx->Yield(4);
        IM_CHECK(group(curves[0]).empty() && group(curves[1]).empty());
        IM_CHECK(doc.undo->Undo());ctx->Yield(3);IM_CHECK(!group(curves[0]).empty());
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });

}
}
int main(int argc,char** argv) {
    int outputIndex=0;
    for(int i=1;i+1<argc;++i)if(std::string_view(argv[i])=="--output")outputIndex=++i;
    std::string output;
    if(outputIndex) {
        // Recovery snapshots add nested staging directories to the evidence path.
        output=std::filesystem::absolute(argv[outputIndex]).lexically_normal().make_preferred().string();
        if(!output.starts_with("\\\\?\\"))output=output.starts_with("\\\\")?"\\\\?\\UNC\\"+output.substr(2):"\\\\?\\"+output;
        argv[outputIndex]=output.data();
    }
    return GuiTests::Run(argc,argv,SetupApplication,Register);
}
