#include "Core/Testing/GuiTestHarness.hpp"
#include "Core/Testing/GuiTestFileDialogs.hpp"
#include "Core/Platform/ProcessRunner.hpp"
#include "Core/Diagnostics/LocalDiagnostics.hpp"
#include "Core/App/Application.hpp"
#include "Core/Presentation/EditorLayer.hpp"
#include "PlotLabWorkspace.hpp"
#include "PlotWorkflow.hpp"
#include <sst/plotlab/GraphSnapshot.hpp>
#include <implot.h>
#include <implot_internal.h>
#include <imgui_te_engine.h>
#include <imgui_te_context.h>
#include <sst/plotlab/GraphTemplates.hpp>
#include <stdexcept>
#include <fstream>
#include <cmath>
#include <thread>
#include "Vendor/ImGuiNotify/win32Example/fonts/IconsFontAwesome6.h"

namespace SST { void SetupApplication(Application&); }
namespace SST::Prototypes::PlotLab {
struct WorkspaceTestAccess {
    static Ref<Session> State(WorkspacePanel& panel) { return panel.state; }
    static void Select(WorkspacePanel& panel,pl::Id sheet,pl::Id column) { panel.SelectColumn(sheet,column,false,false); }
    static auto Effects(WorkspacePanel& panel) {
        return std::tuple{panel.IsVisible(),panel.metadata,panel.rename,panel.remove,panel.operationsSheet,
            panel.targetGraph,panel.sheetChoice,panel.exportGraph,panel.valuesDialog,panel.helpDialog,
            panel.consoleWindow,panel.scriptWindow,panel.historyWindow,panel.layerPopupGraph,panel.errorPopupGraph};
    }
    static void ClearDialogs(WorkspacePanel& panel) {
        panel.metadata=panel.remove=panel.copySource=panel.operationsSheet=0;
        panel.valuesDialog=false;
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
        if(window->Active && !(window->Flags&ImGuiWindowFlags_ChildWindow) && std::string_view(window->Name).find(prefix)!=std::string_view::npos)return window;
    return nullptr;
}
void FormulaText(ImGuiTestContext* ctx,const char* text) {
    auto* window=UiWindow("Set Values");IM_CHECK(window!=nullptr);
    const auto input=ImHashStr("##code",0,ImHashStr("Column formula",0,window->ID));
    ctx->ItemInput(input);ctx->KeyCharsReplace(text);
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
            table.columns[0].role=pl::Role::X;table.columns[0].values=std::vector<double>{1,2,3,4};
            table.columns[1].role=pl::Role::Y;table.columns[1].values=std::vector<double>{2,4,6,8};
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
    for(auto* window:GImGui->Windows)if(window->Active)windows.push_back(window->ID);
    for(auto id:windows) {
        ImGuiTestItemList items;ctx->GatherItems(&items,id);
        for(const auto& item:items)if(std::string_view(item.DebugLabel)==label || (item.ParentID && item.ID==ImHashStr(label,0,item.ParentID)))return item.ID;
    }
    return 0;
}
void Choose(ImGuiTestContext* ctx,ImGuiTestRef combo,const char* choice) {
    ctx->ItemClick(combo);ctx->Yield();const auto item=Item(ctx,choice);IM_CHECK_NE(item,0u);ctx->ItemClick(item);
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
    return std::get<std::vector<double>>(std::get<pl::Column>(f.session->document->project->object(f.columns[column]).data).values);
}

void FocusSheet(ImGuiTestContext* ctx,Fixture& f) {
    auto* window=UiWindow("Workbook:");if(!window)throw std::runtime_error("Missing workbook window");
    ctx->WindowFocus(window->ID);ctx->Yield(2);WorkspaceTestAccess::Select(*f.panel,f.sheet,f.columns[1]);
}
void FocusGraph(ImGuiTestContext* ctx,Fixture& f) {
    auto* window=UiWindow("Graph:");if(!window)throw std::runtime_error("Missing graph window");
    ctx->WindowFocus(window->ID);ctx->Yield(2);f.session->selected=f.graph;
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

void Register(ImGuiTestEngine* engine,Application& app) {
    auto f=std::make_shared<Fixture>();
    for(const auto& item:app.GetEditorLayer().PanelsForTesting())
        if(auto panel=std::dynamic_pointer_cast<WorkspacePanel>(item.panel)) f->panel=panel;
    if(!f->panel) throw std::runtime_error("Normal PlotLab setup did not register WorkspacePanel");
    f->session=WorkspaceTestAccess::State(*f->panel);
    auto add=[&](const char* name,bool sample,ImFuncPtr(ImGuiTestTestFunc) body) {
        auto* test=IM_REGISTER_TEST(engine,"PlotLab",name);
        test->TestFunc=[f,sample,body](ImGuiTestContext* ctx) {
            try { f->Reset(sample);ctx->Yield(6);if(sample){FocusSheet(ctx,*f);ctx->Yield(2);}body(ctx); }
            catch(const std::exception& e) {ctx->LogError("Unhandled test/app exception: %s",e.what());IM_CHECK(false);}
            catch(...) {ctx->LogError("Unhandled nonstandard test/app exception");IM_CHECK(false);}
        };
        test->TeardownFunc=[f](ImGuiTestContext* ctx) {
            WorkspaceTestAccess::ClearDialogs(*f->panel);
            ctx->PopupCloseAll();ctx->Yield(2);
        };
    };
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
    add("PL_19_SetValuesCtrlEnter",true,[f](ImGuiTestContext* ctx) {
        ctx->MenuClick("//##MainMenuBar/Column/Set Column Values...");ctx->SetRef("Set Values");ctx->Yield(3);
        FormulaText(ctx,"col(X)*4");
        ctx->KeyPress(ImGuiMod_Ctrl|ImGuiKey_Enter);ctx->Yield(4);
        const auto& col=std::get<pl::Column>(f->session->document->project->object(f->columns[1]).data);
        IM_CHECK(col.formula.has_value());
        IM_CHECK_EQ(col.formula->expression,"col(X)*4");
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
        GuiTests::ClickAndCheck(ctx,R"(//##MainMenuBar/Column/Add New Columns)",[&]{return Effects(*f)!=before;});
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
        const auto label=std::string("Folder: ")+f->session->document->project->object(f->session->document->project->root()).name+"##"+std::to_string(f->session->document->project->root());
        ctx->ItemClick(label.c_str(),ImGuiMouseButton_Right);ctx->Yield(2);
        IM_CHECK(!GImGui->OpenPopupStack.empty());ctx->SetRef(GImGui->OpenPopupStack.back().Window);
        GuiTests::ClickAndCheck(ctx,"New Folder",[&]{return Effects(*f)!=before;},false);
    });
    add("PL_28_Menu_new_book",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        ImGuiWindow* explorer=nullptr;
        for(const auto& hosted:Application::Get().GetEditorLayer().GetWindows()->Windows())
            if(hosted->GetTitle()=="Project Explorer")explorer=ImGui::FindWindowByName(hosted->ImGuiName().c_str());
        IM_CHECK(explorer!=nullptr);ctx->SetRef(explorer);
        const auto label=std::string("Folder: ")+f->session->document->project->object(f->session->document->project->root()).name+"##"+std::to_string(f->session->document->project->root());
        ctx->ItemClick(label.c_str(),ImGuiMouseButton_Right);ctx->Yield(2);
        IM_CHECK(!GImGui->OpenPopupStack.empty());ctx->SetRef(GImGui->OpenPopupStack.back().Window);
        GuiTests::ClickAndCheck(ctx,"New Workbook",[&]{return Effects(*f)!=before;},false);
    });
    add("PL_28_Menu_new_graph",true,[f](ImGuiTestContext* ctx) {
        const auto before=Effects(*f);
        ImGuiWindow* explorer=nullptr;
        for(const auto& hosted:Application::Get().GetEditorLayer().GetWindows()->Windows())
            if(hosted->GetTitle()=="Project Explorer")explorer=ImGui::FindWindowByName(hosted->ImGuiName().c_str());
        IM_CHECK(explorer!=nullptr);ctx->SetRef(explorer);
        const auto label=std::string("Folder: ")+f->session->document->project->object(f->session->document->project->root()).name+"##"+std::to_string(f->session->document->project->root());
        ctx->ItemClick(label.c_str(),ImGuiMouseButton_Right);ctx->Yield(2);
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
        const auto label="Folder: "+project.object(project.root()).name+"##"+std::to_string(project.root())+"/Workbook: "+project.object(project.object(f->sheet).parent).name+"##"+std::to_string(project.object(f->sheet).parent);
        ctx->ItemClick(label.c_str(),ImGuiMouseButton_Right);ctx->Yield(2);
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
        const auto label="Folder: "+project.object(project.root()).name+"##"+std::to_string(project.root())+"/Workbook: "+project.object(project.object(f->sheet).parent).name+"##"+std::to_string(project.object(f->sheet).parent);
        ctx->ItemClick(label.c_str(),ImGuiMouseButton_Right);ctx->Yield(2);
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
        std::filesystem::create_directories("import-fixture");std::vector<Path> paths;
        for(int i=0;i<16;++i) {
            const auto path=std::filesystem::absolute("import-fixture/HZB_T"+std::to_string(300+i)+"K.csv");
            std::ofstream(path)<<"X,Y\n1,2\n2,4\n3,6\n";paths.push_back(Path::FromResolved(path));
        }
        GuiTests::SetFileDialogAnswers(std::move(paths));ctx->MenuClick("//##MainMenuBar/File/Import...");ctx->Yield(20);
        auto& doc=*f->session->document;ctx->Yield(30);doc.WaitImport();ctx->Yield(3);
        ctx->ItemClick(Item(ctx,"Use displayed column names / roles"));
        ctx->Yield(30);doc.WaitImport();ctx->Yield(3);
        const auto accept=Item(ctx,"Import accepted items");IM_CHECK_NE(accept,0u);ctx->ItemClick(accept);ctx->Yield(2);doc.WaitImport();ctx->Yield(3);
        int sheets=0,withTemperature=0;
        for(const auto& [id,object]:doc.project->objects())if(const auto* sheet=std::get_if<pl::Worksheet>(&object->data)) {
            ++sheets;for(const auto& parameter:sheet->parameters)if(parameter.name=="T")++withTemperature;
        }
        IM_CHECK_EQ(sheets,16);IM_CHECK_EQ(withTemperature,16);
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
        IM_CHECK(child!=nullptr);
        // Inspect the actual input child: parent decorations are painted underneath it.
        for(const auto& [token,colour]:std::vector<std::pair<std::string_view,ImU32>>{{"True",IM_COL32(125,170,235,255)},{"12",IM_COL32(180,205,150,255)},{"'ab'",IM_COL32(210,165,110,255)},{"# note",IM_COL32(106,160,110,255)},{"where",IM_COL32(220,205,125,255)}}) {
            const auto begin=source.find(token);const float left=child->Pos.x+ImGui::GetStyle().FramePadding.x+ImGui::CalcTextSize(source.data(),source.data()+begin).x;
            const float right=left+ImGui::CalcTextSize(token.data(),token.data()+token.size()).x;
            int vertices=0;for(const auto& v:child->DrawList->VtxBuffer)if(v.col==colour && child->InnerClipRect.Contains(v.pos) && v.pos.x>=left && v.pos.x<=right)++vertices;
            IM_CHECK_GE(vertices,4);
        }
        ctx->CaptureScreenshotWindow(parent->ID);
        ctx->ItemClick("Cancel");
    });
    add("PL_10_PythonFormulaLengthMismatch",true,[f](ImGuiTestContext* ctx) {
        ctx->MenuClick("//##MainMenuBar/Column/Set Column Values...");ctx->SetRef("Set Values");ctx->Yield(3);Choose(ctx,"###Language","Python");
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

}
}
int main(int argc,char** argv) { return GuiTests::Run(argc,argv,SetupApplication,Register); }
