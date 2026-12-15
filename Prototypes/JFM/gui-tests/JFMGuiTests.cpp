#include "Core/IO/TextFileIO.hpp"
#include "Core/Testing/GuiTestHarness.hpp"
#include "Core/Testing/GuiTestFileDialogs.hpp"
#include "Core/App/Application.hpp"
#include "Core/Presentation/EditorLayer.hpp"
#include "Core/Presentation/Panels/WindowWorkspace.hpp"
#include "Workspace/JFMWorkspaceStore.hpp"
#include "Presentation/Panels/RawPlotPanel.hpp"
#include "Presentation/Panels/ControlPanel.hpp"
#include "Presentation/Panels/JFMImportDialogPanel.hpp"
#include "Presentation/Panels/MonteCarloSettingsPanel.hpp"
#include "Presentation/Panels/MonteCarloScatterPanel.hpp"
#include "Presentation/JFMFitMonteCarloWidgets.hpp"
#include "Presentation/JFMPlotWidgets.hpp"
#include "IO/JFMNativeDat.hpp"
#include "IO/JFMReimport.hpp"
#include "IO/JFMImportScript.hpp"
#include "Core/ScientificRuntime/Python/PythonGilScope.hpp"
#if DS_PYTHON_CAPI_AVAILABLE
#include <Python.h>
#endif
#include "App/JFMCommands.hpp"
#include "Core/Input/KeymapResolver.hpp"
#include "Core/Input/KeyBinding.hpp"
#include "IO/JFMImportPaths.hpp"
#include "IO/JFMCampaignJobs.hpp"
#include "IO/JFMMonteCarloStorage.hpp"
#include "IO/JFMProjectYamlSerializer.hpp"
#include "IO/JFMPlotExport.hpp"
#include "Analysis/JFMFitEngine.hpp"
#include "Analysis/JFMMonteCarloStatistics.hpp"
#include "Analysis/JFMCampaign.hpp"
#include "Core/JobSystem/JobSystem.hpp"
#include <imgui_internal.h>
#include <imgui_te_context.h>
#include <imgui_capture_tool.h>
#include <implot.h>
#include <implot_internal.h>
#include <GLFW/glfw3.h>
#include <sst/plotlab/host/PlotExport.hpp>
#include <algorithm>
#include <chrono>
#include <format>
#include <fstream>
#include <thread>
#include <cmath>
#include <atomic>
#include <future>

namespace SST { void SetupApplication(Application&); }
namespace SST::Prototypes::JFM {
void RegisterJFMModelTests(ImGuiTestEngine*, SST::Application&, Ref<JFMUserSettingsStore>);
// Reuse the existing test seam; application code and its normal setup stay unchanged.
struct JFMPlotSessionTestAccess {
    static void CloseImport(JFMImportDialogPanel& p) { p.m_Open=false;p.m_PreviewOpen=false; }
    static ProjectHandle Staging(JFMImportDialogPanel& p) { return p.m_StagingProject; }
    static auto Reimport(JFMImportDialogPanel& p) {return p.m_ReimportPlan;}
    static auto Preview(JFMImportDialogPanel& p) {return p.m_PreviewLoading?Ref<const JFMImportPreviewPayload>{}:p.m_PreviewPayload;}
    static auto Store(RawPlotPanel& p) { return p.m_Store; }
    static auto Settings(RawPlotPanel& p) { return p.m_Settings; }
    static auto LegacyPlot(RawPlotPanel& panel,ProjectHandle project,CharacteristicId id) {
        panel.PlotRequest(PlotRequested{project,{},{{"legacy","Saved colours",{id},{},{}}}});
        auto& area=panel.m_PlotAreas.back();area.groups.front().colours[id]={.8f,.2f,.4f,1};return area.document;
    }
    static void Clear(RawPlotPanel& p) { p.m_PlotAreas.clear(); }
    // plview2: tool level per figure and its round trip through the saved view state.
    static std::vector<PlotToolLevel> ToolLevels(RawPlotPanel& p) {std::vector<PlotToolLevel> out;for(auto& area:p.m_PlotAreas)out.push_back(area.toolLevel);return out;}
    static void SetToolLevel(RawPlotPanel& p,std::size_t area,PlotToolLevel level) {p.m_PlotAreas.at(area).toolLevel=level;}
    static std::vector<PlotToolLevel> RoundTripToolLevels(RawPlotPanel& p,bool dropToolLevel) {
        auto json=nlohmann::json::parse(p.EncodeViewState(p.CaptureViewState()));
        if(dropToolLevel)for(auto& area:json)area.erase("toolLevel");   // a session saved before plview2
        const auto decoded=std::any_cast<std::vector<RawPlotPanel::PlotArea>>(p.DecodeViewState(json.dump()));
        std::vector<PlotToolLevel> out;for(const auto& area:decoded)out.push_back(area.toolLevel);return out;
    }
    static auto Documents(RawPlotPanel& p) {
        std::vector<Ref<JFMPlotDocument>> out;
        for (auto& area:p.m_PlotAreas) out.push_back(area.document);
        return out;
    }
    static ImGuiID PlotId(RawPlotPanel& panel,const Ref<JFMPlotDocument>& doc,ImGuiID window) {
        for(const auto& area:panel.m_PlotAreas)if(area.document==doc) {
            const int id=static_cast<int>(area.id);
            return ImHashStr(("##jfm_raw_plot_"+std::to_string(area.id)).c_str(),0,ImHashData(&id,sizeof(id),window));
        }
        return 0;
    }
    static auto Documents(MonteCarloScatterPanel& p) {
        std::vector<Ref<JFMPlotDocument>> out;
        for(auto& group:p.m_Groups)for(auto& plot:group.plots)out.push_back(plot.document);
        return out;
    }
    static auto RunResult(MonteCarloScatterPanel& p) {return p.m_RunView?p.m_RunView->result:Ref<const JFMMonteCarloResult>{};}
    static auto RunDocument(MonteCarloScatterPanel& p) {return p.m_RunView?p.m_RunView->document:Ref<JFMPlotDocument>{};}
    static std::string RunId(MonteCarloScatterPanel& p) {return p.m_RunView?p.m_RunView->runId:std::string{};}
    static int RunKind(MonteCarloScatterPanel& p) {return p.m_RunView?p.m_RunView->kind:-1;}
    static std::size_t ScatterCount(MonteCarloScatterPanel& p) {
        std::size_t n=0; for(auto& g:p.m_Groups)n+=g.plots.size(); return n;
    }
};
}
using namespace SST;
using namespace SST::Prototypes::JFM;
namespace {
std::filesystem::path HzbDirectory() {
    const char* directory=std::getenv("SST_JFM_GUI_HZB");
    if(!directory)throw std::runtime_error("Set SST_JFM_GUI_HZB to the 16 original HZB .dat files");
    return std::filesystem::u8path(directory);
}
std::filesystem::path CompatibilityDirectory() {
    return std::filesystem::path(__FILE__).parent_path().parent_path()/"tests/fixtures/compatibility";
}
std::vector<JFMCharacteristic> ImportFixtureCurves(const std::filesystem::path& directory) {
    std::vector<Path> paths;
    for(auto& entry:std::filesystem::directory_iterator(directory))
        if(entry.path().extension()==".dat")paths.push_back(Path::FromResolved(entry.path()));
    std::sort(paths.begin(),paths.end(),[](const Path& a,const Path& b){return a.Native()<b.Native();});
    JFMImportOptions options;options.seriesLayout="single";
    auto imported=ImportNativeDat(paths,options,{});
    if(!imported)throw std::runtime_error(imported.Error().userMessage);
    return std::move(imported.Value().characteristics);
}
std::vector<JFMCharacteristic> Hzb() {return ImportFixtureCurves(HzbDirectory());}
ImGuiWindow* Window(const char* prefix) {
    // "Raw Plot N Curves###jfm_raw_plot_curves_N" also contains "Raw Plot "; it matches only when asked for by its id.
    const bool curves=std::string_view(prefix).find("jfm_raw_plot_curves_")!=std::string_view::npos;
    for(auto* w:GImGui->Windows)
        if(w->Active && !(w->Flags&ImGuiWindowFlags_ChildWindow) && std::string_view(w->Name).find(prefix)!=std::string_view::npos
           && (curves || std::string_view(w->Name).find("jfm_raw_plot_curves_")==std::string_view::npos))return w;
    return nullptr;
}
ImGuiID Item(ImGuiTestContext* ctx,const char* label) {
    std::vector<ImGuiID> windows;
    const auto current=ctx->GetRef().ID;
    if(auto* w=ImGui::FindWindowByID(current);w && w->Active)windows.push_back(current);
    for(auto* w:GImGui->Windows)if(w->Active && w->ID!=current)windows.push_back(w->ID);
    for(auto id:windows) {
        ImGuiTestItemList items;ctx->GatherItems(&items,id);
        for(auto& item:items)
            if(std::string_view(item.DebugLabel)==label || (item.ParentID && item.ID==ImHashStr(label,0,item.ParentID)))return item.ID;
    }
    return 0;
}
void Click(ImGuiTestContext* ctx,const char* label) {
    const auto id=Item(ctx,label);IM_CHECK_NE(id,0u);ctx->ItemClick(id);ctx->Yield(3);
}
void Chrome(ImGuiTestContext* ctx,const char* name,int slot) {
    auto* w=ImGui::FindWindowByName(name);IM_CHECK(w!=nullptr);if(!w)return;ctx->WindowFocus(w->ID);ctx->Yield(2);
    IM_CHECK(w->DockNode==nullptr);const auto bar=w->TitleBarRect();
    ctx->MouseMoveToPos({bar.Max.x-(slot+.5f)*bar.GetHeight(),bar.GetCenter().y});ctx->MouseClick();ctx->Yield(4);
}
void Choose(ImGuiTestContext* ctx,const char* combo,const char* value) {
    Click(ctx,combo);if(!ctx->IsError())Click(ctx,value);
}
void Wait(ImGuiTestContext* ctx,const std::function<bool()>& done,int seconds=90) {
    const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(seconds);
    while(!ctx->IsError() && !done() && std::chrono::steady_clock::now()<end) {
        ctx->Yield();std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    IM_CHECK(done());
}
struct Fixture {
    Application& app;
    GLFWwindow* native=glfwGetCurrentContext();
    Ref<RawPlotPanel> raw;
    Ref<JFMImportDialogPanel> import;
    WindowLayout initialLayout;
    Ref<JFMWorkspaceStore> store;
    Ref<JFMUserSettingsStore> settings;
    ProjectHandle project=InvalidProjectHandle;
    CharacteristicId id=InvalidCharacteristicId;
    std::vector<CharacteristicId> ids;
    JFMCharacteristicRef RefId() const { return {project,id}; }
    void Reset(std::vector<JFMCharacteristic> curves) {
        JFMPlotSessionTestAccess::Clear(*raw);
        store->ResetProject("JFM owner remarks QA");project=store->GetActiveProjectHandle();
        const auto series=store->AddSeries("QA input");
        ids=store->AddCharacteristics(std::move(curves),series.id);
        id=ids.front();store->SelectCharacteristic(id);
        auto config=settings->GetSnapshot().fitMonteCarlo;
        config.preferGpu=false;config.useCpuWithGpu=false;config.saveSamples=false;
        config.monteCarloSamples=128;config.fitMethod="lm";
        settings->SetFitMonteCarloSettings(config);
        settings->SetAutoRangeAnalysis(false,false);
        GuiTests::SetFileDialogAnswers({});
    }
    void Select(double temperature) {
        for(auto& info:store->GetProjectSnapshot().characteristics)
            if(info.temperatureK && std::abs(*info.temperatureK-temperature)<.1) { id=info.id;store->SelectCharacteristic(id);return; }
        throw std::runtime_error("Missing requested fixture temperature");
    }
    void Show(ImGuiTestContext* ctx,const char* title) {
        Ref<EditorWindow> panel;
        for(auto& entry:app.GetEditorLayer().PanelsForTesting())
            if(auto w=std::dynamic_pointer_cast<EditorWindow>(entry.panel);w && w->GetTitle()==title)panel=w;
        if(std::string_view(title)=="Raw Plot") {
            if(!Window("Raw Plot ")) {app.GetEventBusRef()->Queue(PlotRequested{project,{},{}});ctx->Yield(6);}
            auto* plot=Window("Raw Plot ");
            for(auto& window:app.GetEditorLayer().GetWindows()->Windows())if(window->ImGuiName()==plot->Name)panel=window;
        }
        if(!panel)throw std::runtime_error(std::string("Missing panel: ")+title);
        if(!panel->IsVisible())ctx->MenuClick((std::string("//##MainMenuBar/View/")+title).c_str());
        auto state=panel->GetState();state.visible=true;state.dockId=0;state.x=40;state.y=50;state.width=1250;state.height=680;
        panel->ApplyState(state);
        (void)app.GetEditorLayer().GetWindows()->Apply({WindowAction::Float,panel->GetId()});
        ctx->Yield(6);auto* window=ImGui::FindWindowByName(panel->ImGuiName().c_str());IM_CHECK(window!=nullptr);if(!window)return;ctx->WindowFocus(window->ID);ctx->SetRef(window->ID);ctx->Yield(2);
    }
    void Stage(ImGuiTestContext* ctx,std::vector<Path> paths) {
        GuiTests::SetFileDialogAnswers(std::move(paths));
        ctx->MenuClick("//##MainMenuBar/File/Import/Files...");ctx->Yield(6);
        auto* dialog=Window("Import Data");IM_CHECK(dialog!=nullptr);if(!dialog)return;
        ctx->WindowFocus(dialog->ID);ctx->SetRef(dialog->ID);
        Choose(ctx,"###Series layout","single");
        Click(ctx,"Data range & prefit");
        Wait(ctx,[&]{project=JFMPlotSessionTestAccess::Staging(*import);return project!=InvalidProjectHandle && !store->GetProjectSnapshot(project).characteristics.empty() && !store->IsImportRunning(project);});
        ids.clear();for(const auto& info:store->GetProjectSnapshot(project).characteristics)ids.push_back(info.id);
        if(ids.empty())return;id=ids.front();store->SetSelectedCharacteristics(project,ids,id);ctx->Yield(3);
    }
    void Prefit(ImGuiTestContext* ctx) {
        Show(ctx,"Control Panel");const auto previous=store->GetPrefitCurve(RefId());Click(ctx,"Prefit");
        Wait(ctx,[&]{auto s=store->GetPrefitState(RefId());return s && s->status!="running" && s->status!="not_started" && (s->status=="failed" || store->GetPrefitCurve(RefId())!=previous);});
        const auto state=store->GetPrefitState(RefId());IM_CHECK(state.has_value());
        if(state) {ctx->LogInfo("prefit: %s model=%s",state->status.c_str(),state->modelId.c_str());IM_CHECK_EQ(state->status,"completed");}
    }
    void Fit(ImGuiTestContext* ctx) {
        const auto previous=store->GetFitCurve(RefId());Click(ctx,"Fit");
        Wait(ctx,[&]{auto s=store->GetFitState(RefId());return s && s->status!="running" && s->status!="not_started" && (s->status=="failed" || store->GetFitCurve(RefId())!=previous);});
        const auto fit=store->GetFitState(RefId());IM_CHECK(fit.has_value());
        if(fit) {
            ctx->LogInfo("fit: %s method=%s stop=%s chi2=%.12g accepted=%d converged=%d flat=%d",fit->status.c_str(),fit->fitMethod.c_str(),fit->stopReason.c_str(),fit->reducedChiSquared,fit->accepted,fit->converged,fit->flatDirections);
            IM_CHECK_EQ(fit->status,"completed");IM_CHECK(std::isfinite(fit->reducedChiSquared));IM_CHECK(!fit->stopReason.empty());
        }
    }
    void MC(ImGuiTestContext* ctx,bool gpu=false,bool fixtureOnly=false) {
        auto config=settings->GetSnapshot().fitMonteCarlo;config.preferGpu=gpu;settings->SetFitMonteCarloSettings(config);
        if(fixtureOnly)app.GetEventBusRef()->Queue(MonteCarloRequested{project,{id}});
        else {Show(ctx,"MC Settings");Click(ctx,"Restore");Click(ctx,"Perform MC selected");if(ctx->IsError())return;}
        Wait(ctx,[&]{auto s=store->GetMonteCarloState(RefId());return s && s->status!="running" && s->status!="not_started";});
        const auto state=store->GetMonteCarloState(RefId());IM_CHECK(state.has_value());
        if(state) {
            ctx->LogInfo("MC: %s backend=%s accepted=%d/%d converged=%d time_ms=%.3f",state->status.c_str(),state->backend.c_str(),state->acceptedCount,state->sampleCount,state->convergedCount,state->totalMilliseconds);
            IM_CHECK_EQ(state->status,"completed");IM_CHECK_EQ(state->sampleCount,128);
        }
        const auto result=store->GetMonteCarloResult(RefId());IM_CHECK(result!=nullptr);
        if(result)IM_CHECK_EQ(result->samples.size(),128u);
    }
};
std::vector<JFMCharacteristic> Scaps(bool light) {
    std::vector<JFMCharacteristic> curves;
    for(auto& entry:std::filesystem::directory_iterator(std::filesystem::path(SST_JFM_GUI_FIXTURES)/"scaps-gold1")) {
        if(entry.path().extension()!=".tsv" || (entry.path().filename().string().find("-light-")!=std::string::npos)!=light)continue;
        JFMCharacteristic curve;curve.info.name=entry.path().stem().string();curve.info.sourcePath=Path::FromResolved(entry.path());
        curve.info.temperatureK=std::stod(curve.info.name.substr(curve.info.name.find("-T")+2));
        curve.info.columns={{"voltage","V","voltage"},{"current","A","current"}};
        std::ifstream input(entry.path());std::string header;std::getline(input,header);
        double v,i;while(input>>v>>i) {curve.data.voltage.push_back(v);curve.data.current.push_back(i);}
        if(curve.data.voltage.empty())throw std::runtime_error("Empty SCAPS fixture");
        curves.push_back(std::move(curve));
    }
    return curves;
}
void Register(ImGuiTestEngine* engine,Application& app) {
    GuiTests::RegisterAppearanceTest(engine, app, "JFM");
    // The batch waits have real 240 s deadlines; the harness clock advances at 60 Hz offscreen.
    ImGuiTestEngine_GetIO(engine).ConfigWatchdogKillTest=3600;
    ImGuiTestEngine_GetIO(engine).ConfigWatchdogKillApp=3900;
    auto f=std::make_shared<Fixture>(Fixture{app});
    for(auto& entry:app.GetEditorLayer().PanelsForTesting())
        { if(auto raw=std::dynamic_pointer_cast<RawPlotPanel>(entry.panel))f->raw=raw;
          if(auto p=std::dynamic_pointer_cast<JFMImportDialogPanel>(entry.panel))f->import=p; }
    if(!f->raw)throw std::runtime_error("Normal setup has no RawPlotPanel");
    f->initialLayout=app.GetEditorLayer().GetWindows()->CaptureLayout();
    f->store=JFMPlotSessionTestAccess::Store(*f->raw);f->settings=JFMPlotSessionTestAccess::Settings(*f->raw);
    f->settings->SetDefaultProjectsDirectory(Path::FromResolved(std::filesystem::current_path()/"projects"));
    f->settings->SetDefaultScriptsDirectory(Path::FromResolved(std::filesystem::current_path()/"scripts"));
    auto add=[&](const char* name,ImFuncPtr(ImGuiTestTestFunc) body,bool reset=true) {
        auto* test=IM_REGISTER_TEST(engine,"JFM",name);
        test->TestFunc=[f,body,reset,compatibility=std::string_view(name)=="IMP-45"](ImGuiTestContext* ctx) {
            Wait(ctx,[&]{const auto selected=f->store->GetSelectedCharacteristicRecord();return selected && selected->data && !selected->data->voltage.empty() && !f->store->IsImportRunning();});
            if(reset) {
                f->Reset(compatibility?ImportFixtureCurves(CompatibilityDirectory()):Hzb());ctx->Yield(6);
                const auto restored=f->app.GetEditorLayer().GetWindows()->LoadLayout(f->initialLayout);
                IM_CHECK(restored.HasValue());ctx->Yield(3);
            } else ctx->Yield(6);
            IM_CHECK_EQ(glfwGetWindowAttrib(f->native,GLFW_VISIBLE),GLFW_FALSE);
            const auto style=ImGui::GetStyle();body(ctx);ImGui::GetStyle()=style;
        };
        test->TeardownFunc=[f](ImGuiTestContext* ctx) {ctx->PopupCloseAll();JFMPlotSessionTestAccess::CloseImport(*f->import);ctx->Yield(2);};
    };
    add("JFM_11_StartupProjectArgument",[f](ImGuiTestContext* ctx) {
        // --open is forwarded by the shared harness to the real Application constructor.
        const auto p=f->store->GetProjectSnapshot();IM_CHECK_EQ(p.name,"JFM startup fixture");IM_CHECK_EQ(p.characteristics.size(),16u);
        const auto record=f->store->GetSelectedCharacteristicRecord();IM_CHECK(record.has_value());
        if(record) {IM_CHECK(record->data!=nullptr);IM_CHECK_GT(record->data->voltage.size(),100u);}
    },false);
    for(int testNumber : {1,2}) add(testNumber==1?"JFMX-FIX1_ThemeContrast":"JFMX-FIX2_DataArea",[f,testNumber](ImGuiTestContext* ctx) {
        const auto savedStyle=ImGui::GetStyle();
        const bool baseline=std::getenv("SST_JFM_FIX_BASELINE")!=nullptr;
        for(bool light:{false,true}) {
            if(light)ImGui::StyleColorsLight();else ImGui::GetStyle()=savedStyle;
            f->Reset(Hzb());ctx->Yield(4);
            f->store->SetSelectedCharacteristics(f->project,f->ids,f->ids.front());
            f->Show(ctx,"Raw Plot");Click(ctx,"Plot Selection");ctx->Yield(6);
            Ref<JFMPlotDocument> doc;
            for(const auto& candidate:JFMPlotSessionTestAccess::Documents(*f->raw))if(candidate->Snapshot()->series.size()==16)doc=candidate;
            IM_CHECK(doc!=nullptr);if(!doc)break;
            auto* raw=Window(("###jfm_raw_plot_window_"+std::to_string(doc->project.id())).c_str());
            IM_CHECK(raw!=nullptr);if(!raw)break;
            ctx->WindowFocus(raw->ID);ctx->SetRef(raw->ID);ctx->Yield(3);
            const auto plotId=JFMPlotSessionTestAccess::PlotId(*f->raw,doc,raw->ID);IM_CHECK_NE(plotId,0u);
            auto* plot=ImPlot::GetCurrentContext()->Plots.GetByKey(plotId);IM_CHECK(plot!=nullptr);if(!plot)break;
            ImRect data=plot->PlotRect,page=plot->FrameRect;
            ImGuiCaptureImageBuf captured;ctx->CaptureReset();ctx->CaptureArgs->InCaptureRect=raw->Rect();
            ctx->CaptureArgs->InOutputImageBuf=&captured;const bool ok=ctx->CaptureScreenshot();ctx->CaptureArgs->InOutputImageBuf=nullptr;
            IM_CHECK(ok);if(!ok)break;
            const std::string name="JFMX-FIX"+std::to_string(testNumber)+(light?"-light.png":"-dark.png");
            IM_CHECK(captured.SaveFile(name.c_str()));
            plot=ImPlot::GetCurrentContext()->Plots.GetByKey(plotId);IM_CHECK(plot!=nullptr);if(!plot)break;
            data=plot->PlotRect;page=plot->FrameRect;
            const float largest=data.GetArea();
            auto available=raw->InnerRect;available.Min.y=page.Min.y;
            const float share=largest/available.GetArea();
            ctx->LogInfo("%s: data area %.1f%% (%g px), window %g x %g",name.c_str(),share*100,largest,raw->Size.x,raw->Size.y);
            ctx->LogInfo("publication page offset %.3f %.3f, size %.3f %.3f",page.Min.x-raw->Pos.x,page.Min.y-raw->Pos.y,page.GetWidth(),page.GetHeight());
            if(testNumber==2 && !baseline) {IM_CHECK_GE(share,.36f);IM_CHECK(!doc->Snapshot()->spec.legend.visible);}
            else {
                // Sample real axis/tick/title pixels outside the data rectangle, excluding toolbar and Curves column.
                const auto bg=ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
                const auto lum=[](double v){return v<=.04045?v/12.92:std::pow((v+.055)/1.055,2.4);};
                const auto luminance=[&](double r,double g,double b){return .2126*lum(r)+.7152*lum(g)+.0722*lum(b);};
                const double background=luminance(bg.x,bg.y,bg.z);int horizontal=0,vertical=0,axes=0,title=0;
                for(int y=0;y<captured.Height;++y)for(int x=0;x<captured.Width;++x) {
                    const float px=raw->Pos.x+x,py=raw->Pos.y+y;
                    const bool hx=px>=data.Min.x && px<=data.Max.x && py>data.Max.y && py<data.Max.y+65;
                    const bool vy=px<data.Min.x && px>data.Min.x-85 && py>=data.Min.y && py<=data.Max.y;
                    const bool border=(std::abs(px-data.Min.x)<2 && py>=data.Min.y && py<=data.Max.y) || (std::abs(py-data.Max.y)<2 && px>=data.Min.x && px<=data.Max.x);
                    const bool heading=px>=data.Min.x && px<=data.Max.x && py>=data.Min.y-40 && py<data.Min.y;
                    if(!hx && !vy && !border && !heading)continue;
                    const auto p=captured.Data[y*captured.Width+x];const double l=luminance((p&255)/255.,((p>>8)&255)/255.,((p>>16)&255)/255.);
                    const double contrast=(std::max(l,background)+.05)/(std::min(l,background)+.05);
                    if(contrast>=4.5){horizontal+=hx;vertical+=vy;axes+=border;title+=heading;}
                }
                ctx->LogInfo("contrast >= 4.5: horizontal %d pixels, vertical %d pixels, axes %d pixels, title %d pixels",horizontal,vertical,axes,title);
                if(!baseline){IM_CHECK_GT(horizontal,100);IM_CHECK_GT(vertical,100);IM_CHECK_GT(axes,100);IM_CHECK_GT(title,20);}
                if(!baseline) {
                    const auto snapshot=doc->Snapshot();
                    IM_CHECK(snapshot->pageBackground==doc->view.renderedPageBackground);
                    const std::string file=light?"JFMX-FIX1-export-light.png":"JFMX-FIX1-export-dark.png";
                    const auto exported=ExportJFMPlot(snapshot,(std::filesystem::current_path()/file).string(),"png",doc->preview.metrics.Dpi());
                    IM_CHECK(exported.HasValue());if(!exported)return;
                    Wait(ctx,[&]{const auto job=JFMPlotExportStatus(*exported);return job && (job->status==JobStatus::Completed || job->status==JobStatus::Failed);});
                    IM_CHECK_EQ(int(JFMPlotExportStatus(*exported)->status),int(JobStatus::Completed));
                    IM_CHECK(std::filesystem::file_size(file)>1000);
                }
            }
            if(testNumber==2 && !baseline) {
                const auto toggle=Item(ctx,"###Figure legend");IM_CHECK_NE(toggle,0u);
                ctx->ItemCheck(toggle);ctx->Yield(3);IM_CHECK(doc->Snapshot()->spec.legend.visible);
                const auto snapshot=doc->Snapshot();IM_CHECK(snapshot->legendLayout.has_value());IM_CHECK(snapshot->frame.has_value());
                if(snapshot->legendLayout && snapshot->frame)
                    IM_CHECK_GE(snapshot->legendLayout->boxPt[0],((*snapshot->frame)[0]+(*snapshot->frame)[2])*snapshot->widthMm*72/25.4-.1);
                ctx->CaptureReset();ctx->CaptureArgs->InCaptureRect=raw->Rect();
                ctx->CaptureArgs->InOutputImageBuf=&captured;const bool legendOk=ctx->CaptureScreenshot();ctx->CaptureArgs->InOutputImageBuf=nullptr;
                IM_CHECK(legendOk);if(legendOk)IM_CHECK(captured.SaveFile((light?"JFMX-FIX2-legend-light.png":"JFMX-FIX2-legend-dark.png")));
                ctx->ItemUncheck(toggle);ctx->Yield(3);IM_CHECK(!doc->Snapshot()->spec.legend.visible);
                const auto restored=doc->Snapshot();IM_CHECK(restored->frame.has_value());
                if(restored->frame) {IM_CHECK_FLOAT_EQ((*restored->frame)[2],.82f);IM_CHECK_FLOAT_EQ((*restored->frame)[3],.78f);}
            }
        }
        ImGui::GetStyle()=savedStyle;
    });
    add("JFMX-FIX3_RunDocuments",[f](ImGuiTestContext* ctx) {
        f->Select(247);f->Prefit(ctx);if(ctx->IsError())return;f->Fit(ctx);if(ctx->IsError())return;f->MC(ctx,false,true);if(ctx->IsError())return;
        const auto result=f->store->GetMonteCarloResult(f->RefId());
        f->Show(ctx,"Monte Carlo");Click(ctx,"Open result documents");ctx->Yield(6);
        for(const auto& entry:f->app.GetEditorLayer().PanelsForTesting())if(auto panel=std::dynamic_pointer_cast<MonteCarloScatterPanel>(entry.panel);panel && JFMPlotSessionTestAccess::RunResult(*panel)==result) {
            const int kind=JFMPlotSessionTestAccess::RunKind(*panel);const std::string prefix=kind==0?"Curves":kind==1?"Scatter":"Summary";
            IM_CHECK(panel->GetTitle().starts_with(prefix+" / Run "));
            IM_CHECK(panel->GetState().longName.find(JFMPlotSessionTestAccess::RunId(*panel))!=std::string::npos);
            auto* w=ImGui::FindWindowByName(panel->ImGuiName().c_str());IM_CHECK(w!=nullptr);if(!w)continue;
            ctx->WindowFocus(w->ID);ctx->Yield(6);
            IM_CHECK_GE(w->InnerRect.GetHeight(),430.f);
            ctx->CaptureReset();ctx->CaptureArgs->InCaptureRect=w->Rect();ImGuiCaptureImageBuf captured;
            ctx->CaptureArgs->InOutputImageBuf=&captured;const bool ok=ctx->CaptureScreenshot();ctx->CaptureArgs->InOutputImageBuf=nullptr;
            IM_CHECK(ok);if(ok)IM_CHECK(captured.SaveFile(("JFMX-FIX3-"+prefix+".png").c_str()));
            if(kind==0)IM_CHECK(!JFMPlotSessionTestAccess::RunDocument(*panel)->Snapshot()->spec.legend.visible);
            if(kind==1 && ok) {
                int points=0;
                for(int y=200;y<captured.Height-30;++y)for(int x=20;x<int(captured.Width*.6f);++x) {
                    const auto pixel=captured.Data[y*captured.Width+x];const int r=pixel&255,g=(pixel>>8)&255,b=(pixel>>16)&255;
                    if(std::max({r,g,b})-std::min({r,g,b})>25 && std::max({r,g,b})>80)++points;
                }
                ctx->LogInfo("scatter data pixels: %d",points);IM_CHECK_GT(points,5);
            }
        }
    });
    add("FITFIX2_UncertaintyQuality",[f](ImGuiTestContext* ctx) {
        f->Select(247);f->Prefit(ctx);if(ctx->IsError())return;f->Fit(ctx);if(ctx->IsError())return;f->MC(ctx,false,true);if(ctx->IsError())return;
        auto result=CreateRef<JFMMonteCarloResult>(*f->store->GetMonteCarloResult(f->RefId()));
        const auto it=std::find(result->parameterNames.begin(),result->parameterNames.end(),"Rsh");IM_CHECK(it!=result->parameterNames.end());if(it==result->parameterNames.end())return;
        const auto j=std::size_t(it-result->parameterNames.begin());
        IM_CHECK_EQ(result->determinability.size(),result->parameterNames.size());
        result->determinability[j].classification=JFMParameterClass::Determined;
        result->determinability[j].fixed=false;
        result->determinability[j].reason="determined display fixture; MC population intentionally perturbed";
        result->parameterUpperBounds[j]=1e15;
        result->parameterLowerBounds[j]=1e-6;
        for(std::size_t i=0;i<result->samples.size();++i)result->samples[i].parameters[j]=100.+i;
        for(std::size_t i=0;i<5 && i<result->samples.size();++i)result->samples[i].parameters[j]=1e15;
        result->samples.back().solverConverged=false;result->uncertainty=CalculateJFMUncertainty(*result);
        IM_CHECK_EQ(result->uncertainty[j].upperBoundCount,5);IM_CHECK(result->uncertainty[j].resistanceLowerLimit.has_value());
        auto state=*f->store->FindCharacteristicRecord(f->RefId())->info.monteCarlo;
        IM_CHECK(f->store->ApplyMonteCarloResult(f->RefId(),f->store->BeginMonteCarlo(f->RefId()),state,result));
        f->Show(ctx,"Monte Carlo");Click(ctx,"Open result documents");ctx->Yield(6);
        for(const auto& entry:f->app.GetEditorLayer().PanelsForTesting())if(auto panel=std::dynamic_pointer_cast<MonteCarloScatterPanel>(entry.panel);
            panel && JFMPlotSessionTestAccess::RunResult(*panel)==result && JFMPlotSessionTestAccess::RunKind(*panel)==1) {
            auto* window=ImGui::FindWindowByName(panel->ImGuiName().c_str());IM_CHECK(window!=nullptr);if(!window)continue;
            ctx->WindowFocus(window->ID);ctx->Yield(6);ctx->CaptureReset();ctx->CaptureArgs->InCaptureRect=window->Rect();ImGuiCaptureImageBuf captured;
            ctx->CaptureArgs->InOutputImageBuf=&captured;const bool ok=ctx->CaptureScreenshot();ctx->CaptureArgs->InOutputImageBuf=nullptr;
            IM_CHECK(ok);if(ok)IM_CHECK(captured.SaveFile("FITFIX2-quality.png"));
        }
    });
    add("JFMX-FIX4_CampaignLayout",[f](ImGuiTestContext* ctx) {
        f->Select(247);f->Prefit(ctx);if(ctx->IsError())return;f->Fit(ctx);if(ctx->IsError())return;f->MC(ctx,false,true);if(ctx->IsError())return;
        Ref<EditorWindow> panel;
        for(const auto& entry:f->app.GetEditorLayer().PanelsForTesting())if(auto p=std::dynamic_pointer_cast<EditorWindow>(entry.panel);p && p->GetTitle()=="Campaigns")panel=p;
        IM_CHECK(panel!=nullptr);if(!panel)return;
        ctx->MenuClick("//##MainMenuBar/View/Campaigns");ctx->Yield(6);
        auto* w=ImGui::FindWindowByName(panel->ImGuiName().c_str());IM_CHECK(w!=nullptr);if(!w)return;
        ctx->WindowFocus(w->ID);ctx->Yield(3);IM_CHECK_GE(w->Size.x,760.f);
        ctx->CaptureReset();ctx->CaptureArgs->InCaptureRect=w->Rect();ImGuiCaptureImageBuf captured;
        ctx->CaptureArgs->InOutputImageBuf=&captured;const bool ok=ctx->CaptureScreenshot();ctx->CaptureArgs->InOutputImageBuf=nullptr;
        IM_CHECK(ok);if(ok)IM_CHECK(captured.SaveFile("JFMX-FIX4-Campaigns.png"));
        auto state=panel->GetState();state.width=815;state.height=640;panel->ApplyState(state);ctx->Yield(4);
        auto workspace=f->app.GetEditorLayer().GetWindows();const auto layout=workspace->CaptureLayout();
        IM_CHECK(workspace->LoadLayout(layout).HasValue());ctx->Yield(4);
        IM_CHECK_EQ(panel->GetState().width,815.f);
    });
    add("JFMX-FIX5_CancelRunningCell",[f](ImGuiTestContext* ctx) {
        auto commands=f->app.GetEditorLayer().GetServices().commandRegistry.lock();IM_CHECK(commands!=nullptr);if(!commands)return;
        const auto call=[&](JFMCampaignRequest r) {
            r.project=f->project;auto response=CreateRef<JFMCampaignResponse>();CommandContext context;
            context.Set("request",std::move(r));context.Set("response",response);
            const auto outcome=commands->Execute(CommandID{JFMCampaignCommandId},std::move(context));
            if(!outcome)throw std::runtime_error(outcome.Error().technicalDetails);return response;
        };
        struct Barrier {std::atomic<bool> reached=false;std::promise<void> release;std::shared_future<void> ready=release.get_future().share();};
        auto barrier=std::make_shared<Barrier>();
        struct Cleanup {std::shared_ptr<Barrier> b;bool released=false;~Cleanup(){SetJFMCampaignRunningTestHook({});if(!released)b->release.set_value();}} cleanup{barrier};
        SetJFMCampaignRunningTestHook([barrier](const JFMRunRecord& run) {
            if(run.input->settings.monteCarloSeed==42 && run.durable==7) {barrier->reached=true;barrier->ready.wait_for(std::chrono::seconds(90));}
        });
        f->Select(330);JFMCampaignRequest create;auto& d=create.definition;
        d.curves={f->id};d.models={{"SD-0",{}}};d.noisePercent={1};d.sampleCounts={28};d.seeds={42,43};d.chunkSize=7;
        d.settings=f->settings->GetSnapshot().fitMonteCarlo;d.settings.fitMaxIterations=30;d.settings.monteCarloMaxIterations=30;
        d.output=JFMCampaignOutput::ParameterSamples;
        const auto plan=call(std::move(create));IM_CHECK(plan->plan!=nullptr);if(!plan->plan)return;
        JFMCampaignRequest submit;submit.operation=JFMCampaignOperation::Submit;submit.campaignId=plan->campaignId;
        const auto submitted=call(std::move(submit));IM_CHECK_EQ(submitted->runIds.size(),2u);if(submitted->runIds.size()!=2)return;
        Wait(ctx,[&]{return barrier->reached.load();});if(ctx->IsError())return;
        const auto first=submitted->runIds[0],other=submitted->runIds[1];const auto running=f->store->FindAnalysisRun(f->project,first);
        IM_CHECK_EQ(int(running->status),int(JFMRunStatus::Sampling));IM_CHECK_EQ(running->durable,7);
        const auto jobs=f->app.GetJobSystemHandle().lock();IM_CHECK_EQ(int(jobs->GetJob(running->jobId)->status),int(JobStatus::Running));
        Wait(ctx,[&]{return f->store->FindAnalysisRun(f->project,other)->status==JFMRunStatus::Completed;});
        JFMCampaignRequest cancel;cancel.operation=JFMCampaignOperation::Cancel;cancel.runIds={first};call(std::move(cancel));
        SetJFMCampaignRunningTestHook({});barrier->release.set_value();cleanup.released=true;
        Wait(ctx,[&]{return JFMRunFinished(f->store->FindAnalysisRun(f->project,first)->status);});
        const auto stopped=f->store->FindAnalysisRun(f->project,first);IM_CHECK_EQ(int(stopped->status),int(JFMRunStatus::Cancelled));
        IM_CHECK_EQ(stopped->durable,7);IM_CHECK_EQ(stopped->chunks.size(),1u);IM_CHECK(ReadJFMCampaignChunk(stopped->chunks.front()).HasValue());
        JFMCampaignRequest resume;resume.operation=JFMCampaignOperation::Resume;resume.runIds={first};call(std::move(resume));
        Wait(ctx,[&]{return JFMRunFinished(f->store->FindAnalysisRun(f->project,first)->status);});
        const auto resumed=f->store->FindAnalysisRun(f->project,first);IM_CHECK_EQ(int(resumed->status),int(JFMRunStatus::Completed));
        IM_CHECK_EQ(resumed->durable,28);IM_CHECK_EQ(resumed->attemptId,stopped->attemptId);IM_CHECK_EQ(resumed->chunks.front().contentHash,stopped->chunks.front().contentHash);
        IM_CHECK_EQ(int(f->store->FindAnalysisRun(f->project,other)->status),int(JFMRunStatus::Completed));
    });
    add("JFMX-LEG1_CurvesWindowNotColumn",[f](ImGuiTestContext* ctx) {
        // jfmfam1 (owner 12-10): the separate Curves window of 11-18 lists the curves; the embedded column starts hidden.
        f->store->SetSelectedCharacteristics(f->project,f->ids,f->ids.front());
        f->Show(ctx,"Raw Plot");Click(ctx,"Plot Selection");ctx->Yield(5);
        IM_CHECK(Window("jfm_raw_plot_curves_")!=nullptr);
        for(const auto& doc:JFMPlotSessionTestAccess::Documents(*f->raw))if(!doc->Snapshot()->series.empty()) {
            IM_CHECK(!doc->view.curvesColumn); // the Host keeps only its collapsed strip
            doc->view.curvesWidth=345;doc->view.curvesFilter="300";const auto copy=doc->Clone();
            IM_CHECK_EQ(copy->view.curvesWidth,345.f);IM_CHECK_EQ(copy->view.curvesFilter,"300");
        }
    });
    add("JFMX-LEG2_LegacyColourMigratesToPlotLab",[f](ImGuiTestContext* ctx) {
        const auto doc=JFMPlotSessionTestAccess::LegacyPlot(*f->raw,f->project,f->id);ctx->Yield(6);
        const auto ids=doc->project.children(doc->layer);IM_CHECK_EQ(ids.size(),1u);if(ids.empty())return;
        const auto& source=std::get<sst::plotlab::Plot>(doc->project.object(ids.front()).data);
        // Saved per-curve colours are curve-family overrides now; no layer group rule recolours them.
        IM_CHECK(!std::get<sst::plotlab::Layer>(doc->project.object(doc->layer).data).groupRules.contains(source.group));
        IM_CHECK(doc->project.series(ids.front()).style.color==(sst::ui::plot::Color{.8f,.2f,.4f,1}));
    });
    add("JFMFAM1_CurvesWindowArrowsHoverGradient",[f](ImGuiTestContext* ctx) {
        // Owner 12-10: the 11-18 Curves window as the shared PlotLab curve-family panel: Up/Down step the active curve,
        // hovering a row bolds that curve without changing the figure, rank gradient colours, Show only active.
        f->store->SetSelectedCharacteristics(f->project,f->ids,f->ids.front());
        f->Show(ctx,"Raw Plot");Click(ctx,"Plot Selection");ctx->Yield(6);
        auto* curves=Window("jfm_raw_plot_curves_");IM_CHECK(curves!=nullptr);if(!curves)return;
        Ref<JFMPlotDocument> doc;for(const auto& candidate:JFMPlotSessionTestAccess::Documents(*f->raw))if(!candidate->Snapshot()->series.empty())doc=candidate;
        IM_CHECK(doc!=nullptr);if(!doc)return;
        const auto active=[&]{return f->store->CaptureProjectState(f->project)->selectedCharacteristicId;};
        ctx->WindowFocus(curves->ID);ctx->SetRef(curves->ID);ctx->Yield(2);
        ctx->KeyPress(ImGuiKey_DownArrow);ctx->Yield(3);IM_CHECK_EQ(active(),f->ids[1]);
        ctx->KeyPress(ImGuiKey_DownArrow);ctx->Yield(3);IM_CHECK_EQ(active(),f->ids[2]);
        ctx->KeyPress(ImGuiKey_UpArrow);ctx->Yield(3);IM_CHECK_EQ(active(),f->ids[1]);
        const auto plots=doc->project.children(doc->layer);IM_CHECK_GE(plots.size(),16u);if(plots.size()<16)return;
        IM_CHECK(doc->project.series(plots.front()).style.color!=doc->project.series(plots[15]).style.color);
        const auto record=f->store->FindCharacteristicRecord({f->project,f->ids[3]});IM_CHECK(record.has_value());if(!record)return;
        const auto shortName=record->info.metadata.find("short_name");
        const auto label=shortName!=record->info.metadata.end() && !shortName->second.empty()?shortName->second:record->info.name;
        const auto row=Item(ctx,label.c_str());IM_CHECK_NE(row,0u);if(!row)return;
        ctx->MouseMove(row);ctx->Yield(3);const auto revision=doc->project.revision();
        IM_CHECK(!doc->editor.emphasized.empty());ctx->Yield(5);IM_CHECK_EQ(doc->project.revision(),revision);
        Click(ctx,"Show only active");ctx->Yield(4);IM_CHECK_EQ(doc->Snapshot()->series.size(),1u);
        Click(ctx,"Show only active");ctx->Yield(4);IM_CHECK_EQ(doc->Snapshot()->series.size(),16u);
    });
    add("JFMX-OVL1_HzbOneLayer",[f](ImGuiTestContext* ctx) {
        std::vector<CharacteristicId> first(f->ids.begin(),f->ids.begin()+8),second(f->ids.begin()+8,f->ids.end());
        f->store->SetSelectedCharacteristics(f->project,first,first.front());
        f->Show(ctx,"Raw Plot");Click(ctx,"Plot Selection");ctx->Yield(5);
        Ref<JFMPlotDocument> doc;for(const auto& candidate:JFMPlotSessionTestAccess::Documents(*f->raw))if(!candidate->Snapshot()->series.empty())doc=candidate;
        IM_CHECK(doc!=nullptr);if(!doc)return;
        JFMPlotOverlayRequested event;event.project=f->project;event.target=doc;event.groups={{"other","Other temperatures",second,{}, {}}};
        f->app.GetEventBusRef()->Queue(event);ctx->Yield(5);
        IM_CHECK_EQ(doc->project.children(doc->graph).size(),1u);IM_CHECK_EQ(doc->Snapshot()->series.size(),16u);
        f->app.GetEventBusRef()->Queue(event);ctx->Yield(4);IM_CHECK_EQ(doc->Snapshot()->series.size(),16u);
    });
    add("JFMX-COL1_SelectedAndUndo",[f](ImGuiTestContext* ctx) {
        f->store->SetSelectedCharacteristics(f->project,f->ids,f->ids.front());f->Show(ctx,"Raw Plot");Click(ctx,"Plot Selection");ctx->Yield(5);
        for(const auto& doc:JFMPlotSessionTestAccess::Documents(*f->raw))if(doc->project.children(doc->layer).size()>2) {
            const auto ids=doc->project.children(doc->layer);const auto untouched=doc->project.series(ids[1]).style;
            std::vector<sst::ui::plot::SeriesEntryView> entries;for(auto id:ids){auto e=doc->project.series(id);e.id=std::to_string(id);entries.push_back(e);}
            doc->editor.selected={std::to_string(ids.front()),std::to_string(ids.back())};
            auto edit=sst::ui::plot::SelectedColourEdit(entries.data(),entries.size(),doc->editor.selected,{{1,0,0,1},{0,0,1,1}},true);
            IM_CHECK_EQ(edit.details.size(),2u);doc->editor.pending.push_back(edit);doc->ApplyEdits();ctx->Yield(3);
            IM_CHECK(doc->project.series(ids[1]).style==untouched);IM_CHECK_EQ(doc->editUndo->GetUndoDepth(),1u);
            IM_CHECK(doc->editUndo->Undo().HasValue());IM_CHECK_EQ(doc->editUndo->GetUndoDepth(),0u);
            IM_CHECK(sst::ui::plot::SelectedColourEdit(entries.data(),entries.size(),{},{{1,0,0,1}}).details.empty());
        }
    });
    add("JFMX-MCW1_SharedRunUndockDuplicate",[f](ImGuiTestContext* ctx) {
        f->Select(247);f->Prefit(ctx);if(ctx->IsError())return;f->Fit(ctx);if(ctx->IsError())return;f->MC(ctx,false,true);if(ctx->IsError())return;
        const auto result=f->store->GetMonteCarloResult(f->RefId());f->Show(ctx,"Monte Carlo");Click(ctx,"Open result documents");ctx->Yield(6);
        Ref<MonteCarloScatterPanel> curves;int count=0;
        for(const auto& entry:f->app.GetEditorLayer().PanelsForTesting())if(auto panel=std::dynamic_pointer_cast<MonteCarloScatterPanel>(entry.panel)) {
            if(JFMPlotSessionTestAccess::RunResult(*panel)==result)++count;
            if(JFMPlotSessionTestAccess::RunKind(*panel)==0)curves=panel;
        }
        IM_CHECK_EQ(count,3);IM_CHECK(curves!=nullptr);if(!curves)return;
        const auto duplicate=std::dynamic_pointer_cast<MonteCarloScatterPanel>(curves->Duplicate().window);
        IM_CHECK(JFMPlotSessionTestAccess::RunResult(*duplicate)==result);
        IM_CHECK(f->app.GetEditorLayer().GetWindows()->Execute({WindowAction::Float,curves->GetId()}).HasValue());ctx->Yield(4);
        IM_CHECK_EQ(curves->GetState().dockId,0u);IM_CHECK(JFMPlotSessionTestAccess::RunResult(*curves)==result);
        IM_CHECK(f->store->GetMonteCarloResult(f->RefId())==result);
        const auto workspace=f->app.GetEditorLayer().GetWindows();
        const auto session=workspace->SaveLayout(workspace->CaptureLayout());
        const auto decoded=workspace->ParseLayout(session);IM_CHECK(decoded.HasValue());if(!decoded)return;
        IM_CHECK(workspace->LoadLayout(decoded.Value()).HasValue());ctx->Yield(5);
        IM_CHECK(JFMPlotSessionTestAccess::RunResult(*curves)==result);
    });
    add("JFMX-CMP03_ExactRunDocumentsFromDisk",[f](ImGuiTestContext* ctx) {
        f->Select(247);f->Prefit(ctx);if(ctx->IsError())return;f->Fit(ctx);if(ctx->IsError())return;f->MC(ctx,false,true);if(ctx->IsError())return;
        Wait(ctx,[&]{const auto p=f->store->GetProjectSnapshot();return !p.analysisRuns.empty() && p.analysisRuns.back()->status==JFMRunStatus::Completed;});
        const auto latest=f->store->GetMonteCarloResult(f->RefId());IM_CHECK(latest!=nullptr);if(!latest)return;
        auto run=CreateRef<JFMRunRecord>(*f->store->GetProjectSnapshot().analysisRuns.back());run->id=NewJFMCampaignId("run");
        auto samples=*latest;samples.samples[0].parameters[0]*=1.01;
        run->chunk.artifact=Path::FromResolved(GuiTests::EvidenceDirectory()/(run->id+".h5"));
        IM_CHECK(SaveJFMMonteCarloHdf5(run->chunk.artifact,samples).HasValue());
        run->chunk.contentHash=JFMCampaignArtifactHash(run->chunk.artifact);run->result.reset();run->summary.sampleStorageId=run->id;
        IM_CHECK(f->store->AppendAnalysisRun(f->project,run));
        f->Show(ctx,"Campaigns");ctx->ItemClick((std::string("**/")+run->id+"/Open result documents").c_str());ctx->Yield(8);
        Ref<const JFMMonteCarloResult> shared;int count=0;
        Ref<MonteCarloScatterPanel> curves;
        for(const auto& entry:f->app.GetEditorLayer().PanelsForTesting())if(auto panel=std::dynamic_pointer_cast<MonteCarloScatterPanel>(entry.panel);panel && JFMPlotSessionTestAccess::RunId(*panel)==run->id) {
            ++count;if(JFMPlotSessionTestAccess::RunKind(*panel)==2)continue;
            const auto result=JFMPlotSessionTestAccess::RunResult(*panel);IM_CHECK(result!=nullptr);IM_CHECK(result!=latest);
            if(shared)IM_CHECK(shared==result);else shared=result;
            if(JFMPlotSessionTestAccess::RunKind(*panel)==0)curves=panel;
        }
        IM_CHECK_EQ(count,3);IM_CHECK(curves!=nullptr);if(!curves || !shared)return;
        IM_CHECK_EQ(shared->samples[0].parameters[0],samples.samples[0].parameters[0]);
        const auto duplicate=std::dynamic_pointer_cast<MonteCarloScatterPanel>(curves->Duplicate().window);
        IM_CHECK(JFMPlotSessionTestAccess::RunResult(*duplicate)==shared);
        IM_CHECK(f->app.GetEditorLayer().GetWindows()->Execute({WindowAction::Float,curves->GetId()}).HasValue());ctx->Yield(4);
        IM_CHECK_EQ(curves->GetState().dockId,0u);IM_CHECK(JFMPlotSessionTestAccess::RunResult(*curves)==shared);
        const auto workspace=f->app.GetEditorLayer().GetWindows();const auto encoded=workspace->SaveLayout(workspace->CaptureLayout());
        const auto decoded=workspace->ParseLayout(encoded);IM_CHECK(decoded.HasValue());if(decoded)IM_CHECK(workspace->LoadLayout(*decoded).HasValue());ctx->Yield(5);
        IM_CHECK(JFMPlotSessionTestAccess::RunResult(*curves)==shared);IM_CHECK(f->store->GetMonteCarloResult(f->RefId())==latest);
        auto summary=CreateRef<JFMRunRecord>(*run);summary->id=NewJFMCampaignId("summary");summary->chunk={};
        auto input=CreateRef<JFMRunInput>(*summary->input);input->output=JFMCampaignOutput::SummaryOnly;summary->input=input;
        IM_CHECK(f->store->AppendAnalysisRun(f->project,summary));f->Show(ctx,"Campaigns");ctx->ItemClick((std::string("**/")+summary->id+"/Open result documents").c_str());ctx->Yield(6);
        int summaryViews=0;
        for(const auto& entry:f->app.GetEditorLayer().PanelsForTesting())if(auto panel=std::dynamic_pointer_cast<MonteCarloScatterPanel>(entry.panel);panel && JFMPlotSessionTestAccess::RunId(*panel)==summary->id) {
            ++summaryViews;IM_CHECK(!JFMPlotSessionTestAccess::RunResult(*panel));
        }
        IM_CHECK_EQ(summaryViews,3);
    });
    add("JFMX-CMP01_MatrixFreeze",[f](ImGuiTestContext* ctx) {
        f->Select(330);f->Show(ctx,"Campaigns");
        Click(ctx,"Add noise");Click(ctx,"Preview plan");
        IM_CHECK(f->store->GetProjectSnapshot().campaigns.empty());
        Click(ctx,"Freeze campaign");const auto project=f->store->GetProjectSnapshot();
        IM_CHECK_EQ(project.campaigns.size(),1u);if(project.campaigns.empty())return;
        IM_CHECK_EQ(project.campaigns.front()->cells.size(),2u);
        IM_CHECK_NE(project.campaigns.front()->cells[0].id,project.campaigns.front()->cells[1].id);
        IM_CHECK_EQ(project.campaigns.front()->cells[0].input->characteristic.info.temperatureK.value_or(0),330.);
        IM_CHECK(project.analysisRuns.empty());
    });
    add("JFMX-CMP02_QueueCancel",[f](ImGuiTestContext* ctx) {
        f->Select(330);f->Show(ctx,"Campaigns");Click(ctx,"Freeze campaign");
        auto jobs=f->app.GetJobSystemHandle().lock();IM_CHECK(jobs!=nullptr);if(!jobs)return;
        struct Resume {Ref<JobSystem> jobs;~Resume(){(void)jobs->ResumeAllJobs();}} resume{jobs};
        IM_CHECK(jobs->PauseAllJobs());Click(ctx,"Select all cells");Click(ctx,"Queue selected cells");
        const auto queued=f->store->GetProjectSnapshot();IM_CHECK_GT(queued.analysisRuns.size(),0u);
        for(const auto& r:queued.analysisRuns){IM_CHECK_EQ(int(r->status),int(JFMRunStatus::Queued));IM_CHECK_EQ(r->attempted,0);}
        Click(ctx,"Select active Runs");Click(ctx,"Cancel selected Runs");ctx->Yield(3);
        const auto cancelled=f->store->GetProjectSnapshot();IM_CHECK_EQ(cancelled.analysisRuns.size(),queued.analysisRuns.size());
        for(const auto& r:cancelled.analysisRuns){IM_CHECK_EQ(int(r->status),int(JFMRunStatus::Cancelled));IM_CHECK_EQ(r->durable,0);}
    });
    add("JFM_01_HzbSelectionAndVisibleXAxis",[f](ImGuiTestContext* ctx) {
        f->Select(181);f->Show(ctx,"Raw Plot");Click(ctx,"Plot Selection");
        IM_CHECK_EQ(f->store->GetSelectedCharacteristic()->info.temperatureK.value_or(0),181.);
        bool axis=false;
        for(const auto& doc:JFMPlotSessionTestAccess::Documents(*f->raw)) {
            const auto snapshot=doc->Snapshot();if(snapshot->series.empty())continue;
            axis=true;IM_CHECK(!snapshot->xTicks.empty());IM_CHECK(snapshot->spec.x.label.find("V")!=std::string::npos);
            for(const auto& tick:snapshot->xTicks)if(tick.major)IM_CHECK(!tick.label.empty()); // minor ticks (default style) carry no label
        }
        auto* raw=Window("Raw Plot ");IM_CHECK(raw!=nullptr);if(raw)IM_CHECK_LE(raw->InnerRect.Max.y,768.f);
        IM_CHECK(axis);
    });
    add("JFMX_BG1_ThemeBackground",[f](ImGuiTestContext* ctx) {
        f->Select(181);f->Show(ctx,"Raw Plot");Click(ctx,"Plot Selection");
        const auto docs=JFMPlotSessionTestAccess::Documents(*f->raw);
        const auto found=std::find_if(docs.begin(),docs.end(),[](const auto& doc){return !doc->Snapshot()->series.empty();});
        IM_CHECK(found!=docs.end());if(found==docs.end())return;const auto doc=*found;
        const auto suffix="###jfm_raw_plot_window_"+std::to_string(doc->project.id());
        auto* raw=Window(suffix.c_str());IM_CHECK(raw!=nullptr);if(!raw)return;
        ctx->WindowFocus(raw->ID);ctx->Yield(3);
        ImRect plotRect;float largest=0;
        auto* plots=ImPlot::GetCurrentContext();
        for(int i=0;i<plots->Plots.GetBufSize();++i) {
            const auto* plot=plots->Plots.GetByIndex(i);
            if(raw->InnerRect.Contains(plot->PlotRect) && plot->PlotRect.GetArea()>largest) {plotRect=plot->PlotRect;largest=plotRect.GetArea();}
        }
        IM_CHECK_GT(largest,10000.f);if(largest<=10000.f)return;
        const auto check=[&](const char* name,ImU32 expected) {
            ctx->Yield(3);ImGuiCaptureImageBuf captured;ctx->CaptureReset();
            ctx->CaptureArgs->InCaptureRect=plotRect;ctx->CaptureArgs->InOutputImageBuf=&captured;
            const bool ok=ctx->CaptureScreenshot();ctx->CaptureArgs->InOutputImageBuf=nullptr;IM_CHECK(ok);
            if(!ok)return;
            IM_CHECK(captured.SaveFile(name));
            const auto total=captured.Width*captured.Height;
            const auto matching=std::count_if(captured.Data,captured.Data+total,[&](auto pixel){return (pixel&0x00ffffff)==(expected&0x00ffffff);});
            ctx->LogInfo("background pixels: %d / %d",int(matching),total);
            IM_CHECK_GT(matching,total*0.8);
        };
        check("JFMX-BG1-theme.png",ImGui::GetColorU32(ImGuiCol_WindowBg));
        auto layer=doc->project.object(doc->layer);auto& spec=std::get<sst::plotlab::Layer>(layer.data).spec;
        spec.background={.2f,.3f,.4f,1};doc->project.change("BG1 explicit plot style",{layer}).apply(doc->project);
        check("JFMX-BG1-style.png",ImGui::ColorConvertFloat4ToU32({.2f,.3f,.4f,1}));
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("JFM_02_CloseRawKeepsDockAndSourceData",[f](ImGuiTestContext* ctx) {
        f->Show(ctx,"Raw Plot");Click(ctx,"Plot Selection");
        auto* plot=Window("Raw Plot ");IM_CHECK(plot!=nullptr);if(!plot)return;
        const auto data=f->store->GetSelectedCharacteristicRecord()->data;
        const auto count=f->store->GetProjectSnapshot().characteristics.size();
        const std::string name=plot->Name;
        Chrome(ctx,name.c_str(),0);ctx->Yield(5);IM_CHECK(!f->raw->IsVisible());
        bool tree=false;for(auto& panel:f->app.GetEditorLayer().GetWindows()->Windows())if(panel->GetTitle()=="Project Tree")tree=panel->IsVisible();IM_CHECK(tree);IM_CHECK(Window("Raw Plot ")==nullptr);
        IM_CHECK_EQ(f->store->GetProjectSnapshot().characteristics.size(),count);
        IM_CHECK(f->store->GetSelectedCharacteristicRecord()->data==data);
        const auto dock=ImGui::DockBuilderGetNode(WindowWorkspace::MainDockId);IM_CHECK(dock!=nullptr);
        f->Show(ctx,"Raw Plot");Click(ctx,"Plot Selection");plot=Window("Raw Plot ");IM_CHECK(plot!=nullptr);const auto dockId=plot?plot->DockId:0;
        for(int i=0;i<20;++i) {ctx->Yield();auto* next=Window("Raw Plot ");IM_CHECK(next!=nullptr);if(next)IM_CHECK_EQ(next->DockId,dockId);}
    });
    add("JFM_02_SharedPlotActionsRemainAvailable",[f](ImGuiTestContext* ctx) {
        f->Show(ctx,"Raw Plot");
        for(const auto* action:{"+ Empty Plot","Plot Selection","Plot Series","Plot Group"})IM_CHECK_NE(Item(ctx,action),0u);
        Click(ctx,"Plot Series");
        const auto docs=JFMPlotSessionTestAccess::Documents(*f->raw);IM_CHECK(!docs.empty());
        bool series=false;for(auto& doc:docs)series|=!doc->Snapshot()->series.empty();IM_CHECK(series);
        // Owner asked to retire the app-specific control panel after migrating its actions.
        IM_CHECK(!f->raw->IsVisible());
    });
    add("JFM_03_LMAndNMOnT181",[f](ImGuiTestContext* ctx) {
        f->Select(181);f->Show(ctx,"Control Panel");IM_CHECK_EQ(f->settings->GetSnapshot().fitMonteCarlo.fitMethod,"lm");
        f->Prefit(ctx);if(ctx->IsError())return;f->Fit(ctx);if(ctx->IsError())return;
        const auto lm=f->store->GetFitState(f->RefId());Choose(ctx,"###Fit method","NM");IM_CHECK_EQ(f->settings->GetSnapshot().fitMonteCarlo.fitMethod,"nm");f->Fit(ctx);
        const auto nm=f->store->GetFitState(f->RefId());IM_CHECK(lm && nm);
        if(lm && nm) {IM_CHECK(nm->fitMethod.find("NM")!=std::string::npos);IM_CHECK(std::abs(lm->reducedChiSquared-nm->reducedChiSquared)<=std::max(1e-12,std::abs(lm->reducedChiSquared)*1e-6));}
    });
    add("JFM_03_PrefitCurveIsRendered",[f](ImGuiTestContext* ctx) {
        f->Select(181);f->Prefit(ctx);if(ctx->IsError())return;
        const auto scope=ImHashStr("Prefit",0,ImHashStr("##jfm_overlay_settings",0,ctx->GetRef().ID));
        ctx->ItemCheck(ImHashStr("##show",0,scope));ctx->ItemUncheck(ImHashStr("##range",0,scope));ctx->Yield(3);
        IM_CHECK(f->settings->GetSnapshot().showPrefitCurves);IM_CHECK(!f->settings->GetSnapshot().prefitCurvesFitRangeOnly);
        f->Show(ctx,"Raw Plot");Click(ctx,"Plot Selection");bool prefit=false;
        for(const auto& doc:JFMPlotSessionTestAccess::Documents(*f->raw))
            for(const auto& series:doc->Snapshot()->series) {
                const auto curve=f->store->GetPrefitCurve(f->RefId());
                // jfmfam1: semi-log plots |I| as an explicit transform, so the series holds the magnitude of every point.
                std::vector<double> magnitude;
                if(curve)for(const double value:curve->current)magnitude.push_back(std::abs(value));
                prefit|=curve && series.x==curve->voltage && (series.y==curve->current || series.y==magnitude);
            }
        IM_CHECK(prefit);
    });
    add("JFM_03_ModelCurveFollowsItsMeasurement",[f](ImGuiTestContext* ctx) {
        // Results first step (owner 12-09): the prefit wears its measurement's colour, a dotted line and "<measurement> · prefit".
        f->Select(181);f->Prefit(ctx);if(ctx->IsError())return;
        f->Show(ctx,"Raw Plot");Click(ctx,"Plot Selection");ctx->Yield(3);
        constexpr std::string_view role=" · prefit";bool linked=false;
        for(const auto& doc:JFMPlotSessionTestAccess::Documents(*f->raw)) {
            const auto snapshot=doc->Snapshot();
            for(const auto& model:snapshot->legendEntries)if(model.label.ends_with(role))
                for(const auto& measured:snapshot->legendEntries)if(measured.label==model.label.substr(0,model.label.size()-role.size())) {
                    IM_CHECK(measured.style.color==model.style.color);
                    IM_CHECK(model.style.lineStyle==sst::ui::plot::LineStyle::Dotted);
                    linked=true;
                }
        }
        IM_CHECK(linked);
    });
    add("JFM_03_ExtendedLMAndNMOnT181",[f](ImGuiTestContext* ctx) {
        f->Select(181);f->Show(ctx,"Control Panel");Choose(ctx,"###Model","SD-RsRsh-alpha-Rsh2");
        ctx->ItemInputValue(Item(ctx,"###Lower index"),9);ctx->ItemInputValue(Item(ctx,"###Upper index"),92);f->Prefit(ctx);if(ctx->IsError())return;f->Fit(ctx);if(ctx->IsError())return;
        const auto lm=f->store->GetFitState(f->RefId());Choose(ctx,"###Fit method","NM");IM_CHECK_EQ(f->settings->GetSnapshot().fitMonteCarlo.fitMethod,"nm");f->Fit(ctx);
        const auto nm=f->store->GetFitState(f->RefId());IM_CHECK(lm && nm);
        if(lm && nm) {IM_CHECK(lm->accepted);IM_CHECK(nm->accepted);IM_CHECK(std::abs(lm->reducedChiSquared-nm->reducedChiSquared)<=std::max(1e-12,std::abs(lm->reducedChiSquared)*1e-6));}
    });
    add("JFM_04_CurveLegendAndRejectedSwitch",[f](ImGuiTestContext* ctx) {
        f->Select(247);f->Prefit(ctx);if(ctx->IsError())return;f->Fit(ctx);if(ctx->IsError())return;f->MC(ctx,false,true);if(ctx->IsError())return;
        f->Show(ctx,"Monte Carlo");Click(ctx,"Open result documents");
        const auto runId=f->store->GetMonteCarloState(f->RefId())->sampleStorageId;
        for(const auto& entry:f->app.GetEditorLayer().PanelsForTesting())
            if(auto panel=std::dynamic_pointer_cast<MonteCarloScatterPanel>(entry.panel);panel && JFMPlotSessionTestAccess::RunKind(*panel)==0 && JFMPlotSessionTestAccess::RunId(*panel)==runId)
                f->Show(ctx,panel->GetTitle().c_str());
        // The label owns the ID scope; the checkbox itself keeps a hidden label.
        ctx->ItemCheck(Item(ctx,"###Show rejected (dimmed)"));ctx->Yield(3);
        bool ideal=false,noisy=false,fitted=false;
        for(const auto& entry:f->app.GetEditorLayer().PanelsForTesting())
            if(auto panel=std::dynamic_pointer_cast<MonteCarloScatterPanel>(entry.panel);panel && JFMPlotSessionTestAccess::RunKind(*panel)==0 &&
                JFMPlotSessionTestAccess::RunId(*panel)==f->store->GetMonteCarloState(f->RefId())->sampleStorageId)
                if(const auto doc=JFMPlotSessionTestAccess::RunDocument(*panel))
                    for(const auto& legend:doc->Snapshot()->legendEntries) {
                        ideal|=legend.label=="Ideal";noisy|=legend.label=="Noisy";fitted|=legend.label=="Fitted";
                    }
        IM_CHECK(ideal);IM_CHECK(noisy);IM_CHECK(fitted);
        const auto result=f->store->GetMonteCarloResult(f->RefId());
        const auto n=std::count_if(result->samples.begin(),result->samples.end(),[](auto& s){return !s.accepted;});
        ctx->LogInfo("rejected_samples=%d; dimming needs a rejected-sample fixture when zero",int(n));
    });
    add("JFM_04_T247Cpu128Counters",[f](ImGuiTestContext* ctx) {
        f->Select(247);f->Show(ctx,"Control Panel");Choose(ctx,"###Model","SD-RsRsh-alpha-Rsh2");ctx->ItemInputValue(Item(ctx,"###Lower index"),9);ctx->ItemInputValue(Item(ctx,"###Upper index"),92);f->Prefit(ctx);if(ctx->IsError())return;f->Fit(ctx);if(ctx->IsError())return;f->MC(ctx);
    });
    add("JFM_04_SaveAsReopensFitAndMcHistory",[f](ImGuiTestContext* ctx) {
        f->Select(247);f->Prefit(ctx);if(ctx->IsError())return;f->Fit(ctx);if(ctx->IsError())return;f->MC(ctx,false,true);if(ctx->IsError())return;
        const auto path=Path::FromResolved(std::filesystem::current_path()/"roundtrip.jfm.yaml");
        GuiTests::SetFileDialogAnswers({path});ctx->MenuClick("//##MainMenuBar/File/Save Project As...");
        Wait(ctx,[&]{return std::filesystem::exists(path.Native()) && !f->store->IsDirty(f->project);});
        auto reopened=path.Native();reopened.replace_filename("reopened.jfm.yaml");
        std::filesystem::copy_file(path.Native(),reopened,std::filesystem::copy_options::overwrite_existing);
        GuiTests::SetFileDialogAnswers({Path::FromResolved(reopened)});ctx->MenuClick("//##MainMenuBar/File/Open Project...");
        Wait(ctx,[&]{return f->store->GetActiveProjectHandle()!=f->project && f->store->GetProjectPath()==std::optional<Path>{Path::FromResolved(reopened)};});
        f->project=f->store->GetActiveProjectHandle();
        Wait(ctx,[&]{return f->store->GetMonteCarloResult(f->RefId())!=nullptr;});
        const auto p=f->store->GetProjectSnapshot();IM_CHECK(!p.fitRuns.empty());IM_CHECK(!p.monteCarloRuns.empty());
        IM_CHECK(f->store->GetFitState(f->RefId()).has_value());IM_CHECK(f->store->GetMonteCarloResult(f->RefId())!=nullptr);
    });
    add("JFM_05_ScatterAxesAndExport",[f](ImGuiTestContext* ctx) {
        f->Select(247);f->Prefit(ctx);if(ctx->IsError())return;f->Fit(ctx);if(ctx->IsError())return;f->MC(ctx,false,true);if(ctx->IsError())return;
        f->Show(ctx,"Monte Carlo");Click(ctx,"Plot all MC");
        std::size_t count=0;for(auto& e:f->app.GetEditorLayer().PanelsForTesting())if(auto p=std::dynamic_pointer_cast<MonteCarloScatterPanel>(e.panel))count+=JFMPlotSessionTestAccess::ScatterCount(*p);
        IM_CHECK_GE(count,2u);bool axis=false;
        for(auto& e:f->app.GetEditorLayer().PanelsForTesting())if(auto panel=std::dynamic_pointer_cast<MonteCarloScatterPanel>(e.panel))
            for(const auto& doc:JFMPlotSessionTestAccess::Documents(*panel)) {
                const auto snapshot=doc->Snapshot();if(snapshot->series.empty())continue;
                axis=true;IM_CHECK(!snapshot->xTicks.empty());IM_CHECK(!snapshot->yTicks.empty());
                IM_CHECK_GT(snapshot->ranges.maxY-snapshot->ranges.minY,0.);IM_CHECK(snapshot->spec.legend.outside);
            }
        IM_CHECK(axis);const auto out=std::filesystem::current_path()/"scatter-export";std::filesystem::create_directories(out);
        GuiTests::SetFileDialogAnswers({Path::FromResolved(out)});Click(ctx,"Save all MC data");
        bool tsv=false;for(auto& e:std::filesystem::recursive_directory_iterator(out))if(e.path().extension()==".tsv")tsv|=e.file_size()>100;IM_CHECK(tsv);
        GuiTests::SetFileDialogAnswers({Path::FromResolved(out)});Click(ctx,"Save all MC plots");
        Wait(ctx,[&]{for(auto& e:std::filesystem::recursive_directory_iterator(out))if(e.path().extension()==".png" && e.file_size()>100)return true;return false;});
    });
    add("JFM_06_AutoPrefitHzbAllTemperatures",[f](ImGuiTestContext* ctx) {
        std::vector<Path> paths;for(auto& e:std::filesystem::directory_iterator(HzbDirectory()))if(e.path().extension()==".dat")paths.push_back(Path::FromResolved(e.path()));
        f->Stage(ctx,std::move(paths));if(ctx->IsError())return;Click(ctx,"Auto-detect model");
        Wait(ctx,[&]{for(auto id:f->ids) {auto s=f->store->GetPrefitState({f->project,id});if(!s || s->status=="running" || s->status=="not_started")return false;}return true;},240);
        int completed=0,extended=0;for(auto id:f->ids)if(auto p=f->store->GetPrefitState({f->project,id})) {completed+=p->status=="completed";extended+=p->modelId.find("alpha")!=std::string::npos;ctx->LogInfo("id=%llu %s %s %.6g..%.6g",id,p->status.c_str(),p->modelId.c_str(),p->fitRange.lowerVoltage,p->fitRange.upperVoltage);}
        IM_CHECK_EQ(f->ids.size(),16u);IM_CHECK_GE(completed,14);IM_CHECK_GE(extended,13);IM_CHECK_LE(extended,14);
    });
    add("JFM_07_ScapsAutoPrefit",[f](ImGuiTestContext* ctx) {
        auto curves=Scaps(false);auto light=Scaps(true);curves.insert(curves.end(),std::make_move_iterator(light.begin()),std::make_move_iterator(light.end()));f->Reset(std::move(curves));
        std::vector<Path> paths;for(auto& e:std::filesystem::directory_iterator(std::filesystem::path(SST_JFM_GUI_FIXTURES)/"scaps-gold1"))if(e.path().extension()==".tsv")paths.push_back(Path::FromResolved(e.path()));
        f->Stage(ctx,std::move(paths));if(ctx->IsError())return;Click(ctx,"Auto-detect model");
        Wait(ctx,[&]{for(auto id:f->ids) {auto s=f->store->GetPrefitState({f->project,id});if(!s || s->status=="running" || s->status=="not_started")return false;}return true;},240);
        IM_CHECK_EQ(f->ids.size(),32u);for(auto id:f->ids) {auto s=f->store->GetPrefitState({f->project,id});IM_CHECK(s && s->status=="completed");if(s)IM_CHECK_LT(s->fitRange.lowerVoltage,s->fitRange.upperVoltage);}
    });
    add("JFM_08_LightIscShiftAndMcAcceptance",[f](ImGuiTestContext* ctx) {
        f->Reset(Scaps(true));f->Select(300);f->Show(ctx,"Control Panel");Choose(ctx,"###Model","SD-RsRsh-I_ph");Choose(ctx,"###Objective","isc_shift");f->Prefit(ctx);if(ctx->IsError())return;f->Fit(ctx);if(ctx->IsError())return;
        const auto fit=f->store->GetFitState(f->RefId());IM_CHECK(fit && fit->objective.shift>0);
        const auto curve=f->store->GetFitCurve(f->RefId());IM_CHECK(curve!=nullptr);bool fourthQuadrant=false;
        if(curve)for(std::size_t n=0;n<curve->voltage.size();++n)fourthQuadrant|=curve->voltage[n]>0 && curve->current[n]<0;
        IM_CHECK(fourthQuadrant);f->MC(ctx);
        const auto state=f->store->GetMonteCarloState(f->RefId());if(state)IM_CHECK_GE(state->acceptedCount,127);
    });
    add("JFM_09_Gpu128ReportsActualBackend",[f](ImGuiTestContext* ctx) {
        f->Select(247);f->Prefit(ctx);if(ctx->IsError())return;f->Fit(ctx);if(ctx->IsError())return;f->MC(ctx,true);
        const auto state=f->store->GetMonteCarloState(f->RefId());if(state)IM_CHECK(state->backend.find("gpu")!=std::string::npos || state->backend.find("cuda")!=std::string::npos);
    });
    add("JFM_10_PrefitKeepsFramesResponsive",[f](ImGuiTestContext* ctx) {
        f->Select(181);f->Show(ctx,"Control Panel");const auto start=std::chrono::steady_clock::now();Click(ctx,"Prefit");
        double worst=0;int frames=0;
        while(std::chrono::steady_clock::now()-start<std::chrono::seconds(90)) {
            const auto before=std::chrono::steady_clock::now();ctx->Yield();worst=std::max(worst,std::chrono::duration<double>(std::chrono::steady_clock::now()-before).count());++frames;
            const auto p=f->store->GetPrefitState(f->RefId());if(p && p->status!="running" && p->status!="not_started")break;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        ctx->LogInfo("elapsed_s=%.3f frames=%d worst_yield_s=%.3f; no historical baseline",std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count(),frames,worst);
        // A fast prefit can complete during Click, before the first measured frame.
        IM_CHECK_LT(worst,1.);IM_CHECK_GE(frames,1);const auto p=f->store->GetPrefitState(f->RefId());IM_CHECK(p && p->status=="completed");
    });
    add("JFM_12_DragRetainsScrollbarAndResizeCursor",[f](ImGuiTestContext* ctx) {
        f->Stage(ctx,{Path::FromResolved(HzbDirectory()/"ivd_HZB25_T181_L0.dat")});if(ctx->IsError())return;
        const auto id=Item(ctx,"###Scroll out");IM_CHECK_NE(id,0u);const auto info=ctx->ItemInfo(id);
        auto* child=info.Window;IM_CHECK(child!=nullptr);if(!child)return;
        ctx->MouseMove(id);ctx->Yield();IM_CHECK_EQ(ImGui::GetMouseCursor(),ImGuiMouseCursor_ResizeEW);
        const bool scrollbar=child->ScrollbarY;const auto before=child->ScrollMax.y;
        ctx->MouseDown();ctx->MouseMoveToPos({info.RectFull.GetCenter().x+30,info.RectFull.GetCenter().y});ctx->Yield(4);
        IM_CHECK_EQ(child->ScrollbarY,scrollbar);IM_CHECK_EQ(child->ScrollMax.y,before);ctx->MouseUp();

    });
    add("JFM_13_CloseChildPlot",[f](ImGuiTestContext* ctx) {
        f->Show(ctx,"Raw Plot");Click(ctx,"Plot Selection");auto* plot=Window("Raw Plot ");IM_CHECK(plot!=nullptr);
        if(!plot)return;const std::string name=plot->Name;
        for(auto& panel:f->app.GetEditorLayer().GetWindows()->Windows())if(panel->ImGuiName()==name)(void)f->app.GetEditorLayer().GetWindows()->Apply({WindowAction::Float,panel->GetId()});
        ctx->Yield(4);Chrome(ctx,name.c_str(),0);ctx->Yield(4);
        IM_CHECK(Window(name.c_str())==nullptr);IM_CHECK(!f->raw->IsVisible());bool tree=false;for(auto& panel:f->app.GetEditorLayer().GetWindows()->Windows())if(panel->GetTitle()=="Project Tree")tree=panel->IsVisible();IM_CHECK(tree);
    });
    add("IMP-41",[f](ImGuiTestContext* ctx) {
        f->store->ResetProject("Recorded native import");const auto target=f->store->GetActiveProjectHandle();
        f->Stage(ctx,{Path::FromResolved(HzbDirectory()/"ivd_HZB25_T181_L0.dat")});if(ctx->IsError())return;
        Click(ctx,"Add Data to Project");ctx->Yield(5);
        const auto project=f->store->GetProjectSnapshot(target);IM_CHECK_EQ(project.importHistory.size(),1u);
        const auto expected=f->store->FindCharacteristicRecord({target,project.characteristics.back().id});IM_CHECK(expected.has_value());if(!expected)return;
        GuiTests::SetFileDialogAnswers({Path::FromResolved(HzbDirectory()/"ivd_HZB25_T181_L0.dat")});
        ctx->MenuClick("//##MainMenuBar/File/Import/Files...");ctx->Yield(6);
        auto* dialog=Window("Import Data");IM_CHECK(dialog!=nullptr);if(!dialog)return;ctx->SetRef(dialog->ID);
        const Path script{GuiTests::EvidenceDirectory()/"IMP-41-jfm-replay.py"};
        GuiTests::SetFileDialogAnswers({script});Click(ctx,"Save import script...");
        std::string source,error;IM_CHECK(TextFileIO::Load(script,source,error));IM_CHECK(!source.empty());
        Click(ctx,"Cancel");
#if DS_PYTHON_CAPI_AVAILABLE
        GuiTests::RunOnMainThread(ctx,[&] {
            PythonGilAcquireScope gil;IM_CHECK(gil.IsActive());
            const auto code="import sst_jfm\nsst_jfm.new_import_project('Native GUI replay')\nexec("+SST::PythonSource::String(source)+")\n";
            IM_CHECK_EQ(PyRun_SimpleString(code.c_str()),0);
        });
        const auto replay=f->store->GetSelectedCharacteristicRecord();IM_CHECK(replay.has_value());if(!replay)return;
        IM_CHECK_EQ(replay->info.id,expected->info.id);IM_CHECK(*replay->data==*expected->data);
        IM_CHECK(replay->info.importOptions==expected->info.importOptions);IM_CHECK(replay->info.importMetadata==expected->info.importMetadata);
#endif
        ctx->Yield(5);ctx->CaptureReset();ImFormatString(ctx->CaptureArgs->InOutputFile,IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile),"IMP-41-domain-replayed.png");IM_CHECK(ctx->CaptureScreenshot());
    });
    add("IMP-45",[f](ImGuiTestContext* ctx) {
        const auto data=CompatibilityDirectory();
        const Path original{data/"synthetic.jfm.yaml"};std::string text,error;IM_CHECK(TextFileIO::Load(original,text,error));
        auto project=JFMProjectYamlSerializer::Deserialize(text);IM_CHECK(project.HasValue());if(!project)return;
        GuiTests::SetFileDialogAnswers({original});ctx->MenuClick("//##MainMenuBar/File/Open Project...");
        Wait(ctx,[&]{return f->store->GetProjectPath()==std::optional<Path>{original};});
        const auto missing=std::count_if(project->characteristics.begin(),project->characteristics.end(),[](const auto& c){return !std::filesystem::exists(c.sourcePath.Native());});
        ctx->LogInfo("Synthetic project: %zu missing source files",missing);
        Wait(ctx,[&]{const auto record=f->store->GetSelectedCharacteristicRecord();return missing? !f->store->GetLastImportWarnings().empty() : record && record->data && !record->data->voltage.empty();});
        IM_CHECK_EQ(f->store->GetProjectSnapshot().characteristics.size(),3u);
        ctx->CaptureReset();ImFormatString(ctx->CaptureArgs->InOutputFile,IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile),"IMP-45-original-sources.png");IM_CHECK(ctx->CaptureScreenshot());
        for(auto& c:project->characteristics)c.sourcePath=Path::FromResolved(data/c.sourcePath.filename().Native());
        const Path copy{GuiTests::EvidenceDirectory()/"synthetic-copy.jfm.yaml"};auto encoded=JFMProjectYamlSerializer::Serialize(*project);IM_CHECK(encoded.HasValue());if(!encoded)return;IM_CHECK(TextFileIO::Save(copy,*encoded,error));
        GuiTests::SetFileDialogAnswers({copy});ctx->MenuClick("//##MainMenuBar/File/Open Project...");Wait(ctx,[&]{return f->store->GetProjectPath()==std::optional<Path>{copy};});
        f->project=f->store->GetActiveProjectHandle();f->id=project->characteristics.front().id;
        Wait(ctx,[&]{auto record=f->store->FindCharacteristicRecord(f->RefId());return record && record->data && !record->data->voltage.empty();});
        for(const auto& info:f->store->GetProjectSnapshot().characteristics){auto record=f->store->FindCharacteristicRecord({f->project,info.id});IM_CHECK(record && record->data && record->data->voltage.size()>10);}
        f->Show(ctx,"Raw Plot");ctx->CaptureReset();ImFormatString(ctx->CaptureArgs->InOutputFile,IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile),"IMP-45-materialized-synthetic-copy.png");IM_CHECK(ctx->CaptureScreenshot());
        std::string after;IM_CHECK(TextFileIO::Load(original,after,error));IM_CHECK(after==text);
    });
    add("PLVIEW2_RawPlotToolLevelsCtrlH",[f](ImGuiTestContext* ctx) {
        // Owner 12-13: three tool levels (None / Unhide / All) per figure; Ctrl+H next, Ctrl+Alt+H previous; the Unhide
        // set comes from the panel settings; hiding tools never changes the plotted data; only the focused plot changes.
        f->store->SetSelectedCharacteristics(f->project,f->ids,f->ids.front());
        f->Show(ctx,"Raw Plot");Click(ctx,"Plot Selection");ctx->Yield(6);
        const auto plotWindows=[] {std::vector<ImGuiWindow*> out;for(auto* w:GImGui->Windows)if(w->Active && !(w->Flags&ImGuiWindowFlags_ChildWindow) && std::string_view(w->Name).find("jfm_raw_plot_window_")!=std::string_view::npos)out.push_back(w);return out;};
        const auto has=[&](ImGuiWindow* w,const char* label) {
            ImGuiTestItemList items;ctx->GatherItems(&items,w->ID);
            const auto hidden="###"+std::string(label);   // labels-left controls name their item "###label"
            for(auto& item:items)if(std::string_view(item.DebugLabel)==label || item.DebugLabel==hidden)return true;
            return false;
        };
        const auto capture=[&](ImGuiWindow* w,const char* file) {
            ctx->Yield(3);ctx->CaptureReset();ctx->CaptureArgs->InCaptureRect=w->Rect();
            ImFormatString(ctx->CaptureArgs->InOutputFile,IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile),"%s",file);IM_CHECK(ctx->CaptureScreenshot());
        };
        Ref<JFMPlotDocument> doc;std::size_t areaIndex=0;
        {const auto docs=JFMPlotSessionTestAccess::Documents(*f->raw);for(std::size_t n=0;n<docs.size();++n)if(!docs[n]->Snapshot()->series.empty()){doc=docs[n];areaIndex=n;}}
        IM_CHECK(doc!=nullptr);if(!doc)return;
        ImGuiWindow* plot=nullptr;for(auto* w:plotWindows())if(std::string_view(w->Name).find("jfm_raw_plot_window_"+std::to_string(doc->project.id()))!=std::string_view::npos)plot=w;
        IM_CHECK(plot!=nullptr);if(!plot)return;
        const auto series=doc->Snapshot()->series.size();const auto level=[&]{return JFMPlotSessionTestAccess::ToolLevels(*f->raw).at(areaIndex);};
        IM_CHECK(level()==PlotToolLevel::All);IM_CHECK(has(plot,"Use Selection"));
        ctx->WindowFocus(plot->ID);ctx->Yield(3);
        GuiTests::ExecuteShortcut(ctx,f->app,"Ctrl+H",JFMRawPlotToolsNextCommandId);ctx->Yield(3);
        IM_CHECK(level()==PlotToolLevel::None);IM_CHECK(!has(plot,"Use Selection"));IM_CHECK(!has(plot,"Tools..."));IM_CHECK(!has(plot,"Export Graph..."));
        capture(plot,"PLVIEW2-none.png");
        ctx->WindowFocus(plot->ID);GuiTests::ExecuteShortcut(ctx,f->app,"Ctrl+H",JFMRawPlotToolsNextCommandId);ctx->Yield(3);
        IM_CHECK(level()==PlotToolLevel::Unhide);IM_CHECK(has(plot,"Tools..."));IM_CHECK(has(plot,"Auto fit"));IM_CHECK(!has(plot,"Use Selection"));IM_CHECK(!has(plot,"Export Graph..."));
        capture(plot,"PLVIEW2-unhide.png");
        // The Unhide set lives in the panel settings: adding the export tools shows them at Unhide.
        auto settings=JFMPlotSessionTestAccess::Settings(*f->raw);IM_CHECK(settings!=nullptr);
        if(settings) {
            auto unhide=settings->GetSnapshot().rawPlotUnhideTools.value_or(std::vector<std::string>{"scale","auto_fit","curves","tools"});
            unhide.push_back("export");settings->SetRawPlotUnhideTools(unhide);ctx->Yield(3);IM_CHECK(has(plot,"Export Graph..."));
            unhide.pop_back();settings->SetRawPlotUnhideTools(unhide);ctx->Yield(3);IM_CHECK(!has(plot,"Export Graph..."));
        }
        ctx->WindowFocus(plot->ID);GuiTests::ExecuteShortcut(ctx,f->app,"Ctrl+H",JFMRawPlotToolsNextCommandId);ctx->Yield(3);
        IM_CHECK(level()==PlotToolLevel::All);IM_CHECK(has(plot,"Use Selection"));IM_CHECK(has(plot,"Export Graph..."));
        capture(plot,"PLVIEW2-all.png");
        ctx->WindowFocus(plot->ID);GuiTests::ExecuteShortcut(ctx,f->app,"Ctrl+Alt+H",JFMRawPlotToolsPreviousCommandId);ctx->Yield(3);
        IM_CHECK(level()==PlotToolLevel::Unhide);
        IM_CHECK_EQ(doc->Snapshot()->series.size(),series);   // tools only: the figure keeps its curves
        // Saved view state keeps the level; a session saved before plview2 opens with All.
        {const auto saved=JFMPlotSessionTestAccess::RoundTripToolLevels(*f->raw,false);IM_CHECK(std::find(saved.begin(),saved.end(),PlotToolLevel::Unhide)!=saved.end());}
        {const auto old=JFMPlotSessionTestAccess::RoundTripToolLevels(*f->raw,true);IM_CHECK(std::all_of(old.begin(),old.end(),[](auto l){return l==PlotToolLevel::All;}));}
        // While typing (rename field active) the shortcut does not resolve.
        JFMPlotSessionTestAccess::SetToolLevel(*f->raw,areaIndex,PlotToolLevel::All);ctx->WindowFocus(plot->ID);ctx->Yield(3);
        const auto resolves=[&] {
            bool found=false;GuiTests::RunOnMainThread(ctx,[&] {
                const auto& services=f->app.GetRuntimeServices();const auto resolver=services.keymapResolver.lock();const auto contexts=services.contextManager.lock();
                if(resolver && contexts)found=resolver->Resolve(*ParseKeyChord("Ctrl+H"),*contexts).has_value();
            });return found;
        };
        IM_CHECK(resolves());
        ctx->SetRef(plot->ID);ctx->ItemClick("**/Rename figure...");ctx->Yield(2);
        ctx->ItemClick("**/##plot_rename");ctx->Yield(3);IM_CHECK(!resolves());
        ctx->KeyPress(ImGuiKey_Escape);ctx->ItemClick("**/OK");ctx->Yield(3);
        // A second plot: Ctrl+H changes only the focused one.
        ctx->SetRef(plot->ID);ctx->ItemClick("**/+ Empty Plot");ctx->Yield(6);
        const auto before=JFMPlotSessionTestAccess::ToolLevels(*f->raw);IM_CHECK_GE(before.size(),2u);
        ImGuiWindow* second=nullptr;for(auto* w:plotWindows())if(w!=plot)second=w;IM_CHECK(second!=nullptr);
        if(second && before.size()>=2) {
            ctx->WindowFocus(second->ID);ctx->Yield(3);GuiTests::ExecuteShortcut(ctx,f->app,"Ctrl+H",JFMRawPlotToolsNextCommandId);ctx->Yield(3);
            const auto after=JFMPlotSessionTestAccess::ToolLevels(*f->raw);
            IM_CHECK(after.at(areaIndex)==before.at(areaIndex));
            int changed=0;for(std::size_t n=0;n<after.size();++n)changed+=after[n]!=before[n];IM_CHECK_EQ(changed,1);
        }
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("IMP-43",[f](ImGuiTestContext* ctx) {
        const Path source{GuiTests::EvidenceDirectory()/"imp43_300K.dat"};std::string error;
        IM_CHECK(TextFileIO::Save(source,"V [V];I [A]\n0;1\n1;2\n",error));
        auto data=ImportNativeDat({source},{},{});IM_CHECK(data.HasValue());if(!data)return;f->Reset(std::move(data->characteristics));
        const auto revision=f->store->GetProjectRevision(f->project);
        GuiTests::ExecuteShortcut(ctx,f->app,"Ctrl+4","jfm.import.reimport");Wait(ctx,[&]{return JFMPlotSessionTestAccess::Reimport(*f->import)!=nullptr;});
        auto* dialog=Window("Re-import Data");IM_CHECK(dialog!=nullptr);if(!dialog)return;ctx->SetRef(dialog->ID);ctx->WindowFocus(dialog->ID);
        ctx->KeyPress(ImGuiKey_F5);ctx->Yield(8);Wait(ctx,[&]{return JFMPlotSessionTestAccess::Reimport(*f->import)!=nullptr;});
        ctx->CaptureReset();ImFormatString(ctx->CaptureArgs->InOutputFile,IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile),"IMP-43-shortcuts.png");IM_CHECK(ctx->CaptureScreenshot());
        ctx->KeyPress(ImGuiKey_Escape);ctx->Yield(4);IM_CHECK(Window("Re-import Data")==nullptr);
        GuiTests::ExecuteShortcut(ctx,f->app,"Ctrl+4","jfm.import.reimport");Wait(ctx,[&]{return JFMPlotSessionTestAccess::Reimport(*f->import)!=nullptr;});
        dialog=Window("Re-import Data");IM_CHECK(dialog!=nullptr);if(!dialog)return;ctx->WindowFocus(dialog->ID);
        ctx->KeyPress(ImGuiMod_Ctrl|ImGuiKey_Enter);ctx->Yield(5);IM_CHECK_EQ(f->store->GetProjectRevision(f->project),revision);
        IM_CHECK_EQ(GImGui->DebugDrawIdConflictsCount,0);
    });
    add("IMP-40",[f](ImGuiTestContext* ctx) {
        const Path source{FileSystem::TempDirectoryPath()/"imp40_300K.dat"};std::string error;
        IM_CHECK(TextFileIO::Save(source,"V [V];I [A]\n0;1\n1;2\n",error));
        auto data=ImportNativeDat({source},{},{});IM_CHECK(data.HasValue());if(!data)return;f->Reset(std::move(data->characteristics));
        const auto revision=f->store->GetProjectRevision(f->project);
        auto commands=f->app.GetEditorLayer().GetServices().commandRegistry.lock();IM_CHECK(commands!=nullptr);if(!commands)return;
        IM_CHECK(commands->Execute(CommandID{JFMReimportCommandId}).HasValue());
        Wait(ctx,[&]{return JFMPlotSessionTestAccess::Reimport(*f->import)!=nullptr;});
        auto* dialog=Window("Re-import Data");IM_CHECK(dialog!=nullptr);if(!dialog)return;ctx->SetRef(dialog->ID);
        IM_CHECK(JFMPlotSessionTestAccess::Reimport(*f->import)->items[0].diff.unchanged);
        ctx->CaptureReset();ImFormatString(ctx->CaptureArgs->InOutputFile,IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile),"IMP-40-no-op.png");IM_CHECK(ctx->CaptureScreenshot());
        Click(ctx,"Apply");IM_CHECK_EQ(f->store->GetProjectRevision(f->project),revision);
        IM_CHECK(TextFileIO::Save(source,"V [V];I [A]\n0;3\n2;4\n",error));
        IM_CHECK(commands->Execute(CommandID{JFMReimportCommandId}).HasValue());
        Wait(ctx,[&]{return JFMPlotSessionTestAccess::Reimport(*f->import)!=nullptr;});
        dialog=Window("Re-import Data");IM_CHECK(dialog!=nullptr);if(!dialog)return;ctx->SetRef(dialog->ID);
        IM_CHECK(JFMPlotSessionTestAccess::Reimport(*f->import)->items[0].diff.gridChanged);
        ctx->CaptureReset();ImFormatString(ctx->CaptureArgs->InOutputFile,IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile),"IMP-40-grid.png");IM_CHECK(ctx->CaptureScreenshot());
        Click(ctx,"Accept grid invalidation");Click(ctx,"Apply");
        IM_CHECK_EQ(f->store->FindCharacteristicRecord(f->RefId())->data->current[0],3.);
        IM_CHECK(commands->Execute(CommandID{"edit.undo"}).HasValue());
        IM_CHECK_EQ(f->store->FindCharacteristicRecord(f->RefId())->data->current[0],1.);
        std::error_code cleanup;std::filesystem::remove(source.Native(),cleanup);
    });
    add("IMP-20",[f](ImGuiTestContext* ctx) {
        std::vector<Path> paths;for(const auto& file:std::filesystem::directory_iterator(HzbDirectory()))if(file.path().extension()==".dat")paths.emplace_back(file.path());
        GuiTests::SetFileDialogAnswers(paths);ctx->MenuClick("//##MainMenuBar/File/Import/Files...");ctx->Yield(10);
        auto* dialog=Window("Import Data");IM_CHECK(dialog!=nullptr);if(!dialog)return;ctx->SetRef(dialog->ID);
        Choose(ctx,"###Measurement profile","HZB IV(T) [raw Unknown units]");ctx->Yield(8);
        ctx->CaptureReset();ImFormatString(ctx->CaptureArgs->InOutputFile,IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile),"IMP-20-preview.png");IM_CHECK(ctx->CaptureScreenshot());
        Click(ctx,"Data range & prefit");
        Wait(ctx,[&]{auto project=JFMPlotSessionTestAccess::Staging(*f->import);return project!=InvalidProjectHandle && !f->store->IsImportRunning(project) && f->store->GetProjectSnapshot(project).characteristics.size()==16;});
        const auto project=f->store->GetProjectSnapshot(JFMPlotSessionTestAccess::Staging(*f->import));
        std::vector<double> temperatures;for(const auto& c:project.characteristics){IM_CHECK(c.temperatureK.has_value());if(c.temperatureK)temperatures.push_back(*c.temperatureK);}
        std::sort(temperatures.begin(),temperatures.end());IM_CHECK_EQ(temperatures.front(),181.);IM_CHECK_EQ(temperatures.back(),330.);
        ctx->CaptureReset();ImFormatString(ctx->CaptureArgs->InOutputFile,IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile),"IMP-20-staging.png");IM_CHECK(ctx->CaptureScreenshot());
    });
    add("IMP-21",[f](ImGuiTestContext* ctx) {
        const Path path=Path::FromResolved(std::filesystem::current_path()/"review_T280.dat");std::string error;
        IM_CHECK(TextFileIO::Save(path,"# T = 290 K\n0 1\n1 2\n",error));
        GuiTests::SetFileDialogAnswers({path});ctx->MenuClick("//##MainMenuBar/File/Import/Files...");ctx->Yield(8);
        auto* dialog=Window("Import Data");IM_CHECK(dialog!=nullptr);if(!dialog)return;ctx->SetRef(dialog->ID);
        Wait(ctx,[&]{auto p=JFMPlotSessionTestAccess::Preview(*f->import);return p && !p->items.empty() && !p->items[0].characteristics.empty();});
        auto preview=JFMPlotSessionTestAccess::Preview(*f->import);IM_CHECK_EQ(preview->items[0].characteristics[0].info.importMetadata[0].status,sst::plotlab::MetadataStatus::Conflict);
        ImGuiTestItemList items;ctx->GatherItems(&items,dialog->ID);ImGuiID header=0;
        for(const auto& item:items)if(std::string_view(item.DebugLabel)=="Use candidate")header=item.ID;
        IM_CHECK_NE(header,0u);ctx->ItemClick(header);ctx->Yield(4);
        Wait(ctx,[&]{auto p=JFMPlotSessionTestAccess::Preview(*f->import);return p && !p->items.empty() && !p->items[0].characteristics.empty() && p->items[0].characteristics[0].info.temperatureK==290.;});
        preview=JFMPlotSessionTestAccess::Preview(*f->import);IM_CHECK(!preview->items[0].characteristics[0].info.importMetadata[0].resolution.empty());
        ctx->CaptureReset();ImFormatString(ctx->CaptureArgs->InOutputFile,IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile),"IMP-21-resolved.png");IM_CHECK(ctx->CaptureScreenshot());
    });
    add("IMP-22",[](ImGuiTestContext* ctx) {
        const Path source{std::filesystem::current_path()/"profile_315.dat"};std::string error;
        IM_CHECK(TextFileIO::Save(source,"0,1;1,5\n0,2;2,5\n",error));
        JFMImportOptions options;options.parser="dat_python";options.measurementProfile=sst::plotlab::ImportRecipe{};
        options.measurementProfile->options.delimiter=';';options.measurementProfile->options.decimal=',';
        sst::plotlab::MetadataRule rule;rule.id="temperature";rule.field="temperature_K";rule.token=1;rule.units="K";rule.numeric=true;rule.confirm=true;
        options.measurementProfile->variables.push_back(rule);
        JFMPythonImportBridge bridge(ResolveJFMPythonRoot(ApplicationConfig{}));
        auto result=bridge.ImportFiles({source},options,{});IM_CHECK(result.HasValue());if(!result)return;
        IM_CHECK_EQ(result->characteristics.size(),1u);const auto& curve=result->characteristics.front();
        IM_CHECK(std::abs(curve.data.voltage.front()-.1)<1e-12);IM_CHECK(std::abs(curve.data.current.front()-1.5)<1e-12);
        IM_CHECK(curve.info.temperatureK==315.);IM_CHECK(!curve.info.qc.hasMissingTemperature);IM_CHECK(curve.info.temperatureSource!="missing");
    });
    add("JFM_14_ImportLabelsUseLeftColumn",[f](ImGuiTestContext* ctx) {
        GuiTests::SetFileDialogAnswers({Path::FromResolved(HzbDirectory()/"ivd_HZB25_T181_L0.dat")});ctx->MenuClick("//##MainMenuBar/File/Import/Files...");ctx->Yield(8);if(ctx->IsError())return;
        for(const char* label:{"Parser","Name pattern","Placement"}) {
            const auto id=Item(ctx,(std::string("###")+label).c_str());IM_CHECK_NE(id,0u);
            bool row=false;for(int i=0;i<GImGui->Tables.GetMapSize();++i)if(auto* table=GImGui->Tables.TryGetMapData(i);table && table->ColumnsCount==2 && table->ID==ImHashStr((std::string(label)+"##row").c_str(),0,ctx->ItemInfo(id).ParentID)) {row=true;IM_CHECK_LT(table->Columns[0].MaxX,table->Columns[1].MaxX);}
            IM_CHECK(row);
        }
        Click(ctx,"Cancel");
    });
    add("JFM_15_BoundsHaveRoomAndPhysicalUnits",[f](ImGuiTestContext* ctx) {
        f->Show(ctx,"Control Panel");bool tableFound=false;
        for(int i=0;i<GImGui->Tables.GetMapSize();++i)if(auto* t=GImGui->Tables.TryGetMapData(i);t && t->ColumnsCount==4 && t->LastFrameActive>=GImGui->FrameCount-2 && t->ID==ImHashStr("##jfm_control_solver_params",0,ctx->GetRef().ID)) {
            tableFound=true;IM_CHECK_GE(t->Columns[2].WidthGiven,220.f);IM_CHECK_GE(t->Columns[3].WidthGiven,220.f);
        }
        IM_CHECK(tableFound);const auto info=f->store->GetSelectedCharacteristic()->info;
        IM_CHECK(JFMParameterLabel("Rs",&info).find("input")==std::string::npos);IM_CHECK(JFMParameterLabel("Rsh",&info).find("input")==std::string::npos);
        const auto before=f->settings->GetSnapshot().fitMonteCarlo.fitMaxIterations;
        ctx->ItemInputValue(Item(ctx,"###Fit iterations"),500);ctx->Yield(3);IM_CHECK_EQ(f->settings->GetSnapshot().fitMonteCarlo.fitMaxIterations,500);IM_CHECK_NE(before,500);
    });
    add("FITCLASS1_ParameterClasses",[f](ImGuiTestContext* ctx) {
        f->Select(181);
        (void)f->store->SetAutoModelSelection(f->project,{f->id},false);
        (void)f->store->SetPrefitModel(f->project,{f->id},"SD-RsRsh");
        JFMPrefitState pre;pre.modelId="SD-RsRsh";pre.status="completed";pre.fitRange={0,70,.11,.8,"display fixture"};
        IM_CHECK(f->store->ApplyPrefitResult(f->RefId(),f->store->BeginPrefit(f->RefId()),pre,{}));
        for(bool light:{false,true})for(int kind=0;kind<4;++kind) {
            if(light)ImGui::StyleColorsLight();else ImGui::StyleColorsDark();
            JFMFitState fit;fit.modelId="SD-RsRsh";fit.status="completed";fit.accepted=true;
            fit.minimumStatus=kind==3?JFMMinimumStatus::Failed:JFMMinimumStatus::Passed;fit.converged=kind!=3;
            fit.fitRange={0,70,.11,.8,"fixture"};fit.objective.mode="signed_sigma";fit.objective.sigmaRelative=.01;
            for(const auto& [name,value]:std::vector<std::pair<std::string,double>>{{"I0",1e-10},{"A",1.5},{"Rs",10},{"Rsh",1e15}}) {
                fit.parameters[name]={value,{},"fit_cpu_lm",{}};
                auto& p=fit.determinability.parameters[name];p.classification=JFMParameterClass::Determined;p.reason="Fisher local two-sided screening";
            }
            auto& diagnostic=fit.determinability.parameters["Rsh"];diagnostic.classification=static_cast<JFMParameterClass>(kind);
            if(kind==0)fit.parameters["Rsh"].value=28322.67;
            diagnostic.reason=kind==1?"linear shunt indistinguishable from zero; 95% profile upper limit in G":kind==2?"profile open on both sides":kind==3?"profile found a lower objective":"Fisher local two-sided screening";
            diagnostic.conductance=true;diagnostic.profiled=kind!=0;diagnostic.couplingPartners={"alpha","Rsh2"};
            if(kind==1){diagnostic.upper=1e-7;diagnostic.upperClosed=true;}
            if(kind==3)for(auto& [name,p]:fit.determinability.parameters){p.classification=JFMParameterClass::FitUnreliable;p.reason=diagnostic.reason;}
            IM_CHECK(f->store->ApplyFitResult(f->RefId(),f->store->BeginFit(f->RefId()),fit,{}));
            f->Show(ctx,"Control Panel");auto* window=ImGui::FindWindowByID(ctx->GetRef().ID);IM_CHECK(window!=nullptr);if(!window)return;
            ImGuiTable* table=nullptr;
            for(int i=0;i<GImGui->Tables.GetMapSize();++i)if(auto* t=GImGui->Tables.TryGetMapData(i);t && t->ID==ImHashStr("##jfm_control_parameters",0,window->ID))table=t;
            IM_CHECK(table!=nullptr);if(!table)return;IM_CHECK_EQ(table->ColumnsCount,6);
            ImGui::SetScrollFromPosY(window,table->OuterRect.Min.y-window->Pos.y,0);ctx->Yield(6);
            IM_CHECK_LE(GImGui->DebugDrawIdConflictsCount,1);
            ctx->CaptureReset();ctx->CaptureArgs->InCaptureRect=window->Rect();ImGuiCaptureImageBuf captured;
            ctx->CaptureArgs->InOutputImageBuf=&captured;const bool ok=ctx->CaptureScreenshot();ctx->CaptureArgs->InOutputImageBuf=nullptr;IM_CHECK(ok);
            const auto directory=std::getenv("SST_GUI_TEST_OUTPUT_DIR");IM_CHECK(directory!=nullptr);if(!directory)return;
            const auto file=std::filesystem::path(directory)/("fitclass1-class"+std::to_string(kind)+(light?"-light.png":"-dark.png"));
            IM_CHECK(captured.SaveFile(file.string().c_str()));
        }
    });
    add("JFM_16_MaximizeRestorePinAndLayoutFile",[f](ImGuiTestContext* ctx) {
        f->Show(ctx,"Raw Plot");auto windows=f->app.GetEditorLayer().GetWindows();
        Ref<EditorWindow> shared;
        for(auto& w:windows->Windows())if(w->ImGuiName()==Window("Raw Plot ")->Name)shared=w;
        IM_CHECK(shared!=nullptr);if(!shared)return;const auto before=shared->GetState();
        Chrome(ctx,shared->ImGuiName().c_str(),2);ctx->Yield(3);IM_CHECK_EQ(int(shared->GetState().mode),int(WindowMode::Maximized));
        Chrome(ctx,shared->ImGuiName().c_str(),2);ctx->Yield(3);IM_CHECK_EQ(int(shared->GetState().mode),int(before.mode));
        Chrome(ctx,shared->ImGuiName().c_str(),1);ctx->Yield(2);IM_CHECK_NE(shared->GetState().pinned,before.pinned);
        const auto saved=shared->GetState();const auto path=std::filesystem::current_path()/"workspace.ini";
        IM_CHECK(windows->SaveProjectSession(path,windows->CaptureProjectSession()).HasValue());
        (void)windows->Apply({WindowAction::Pin,shared->GetId()});IM_CHECK(windows->LoadProjectSession(path).HasValue());ctx->Yield(3);IM_CHECK_EQ(shared->GetState().pinned,saved.pinned);
    });
    add("JFM_17_PrefitStatusWithoutModal",[f](ImGuiTestContext* ctx) {
        f->Show(ctx,"Control Panel");Click(ctx,"Prefit");bool sawRunning=false,modalSeen=false;
        Wait(ctx,[&]{const auto p=f->store->GetPrefitState(f->RefId());sawRunning|=p && p->status=="running";modalSeen|=ImGui::GetTopMostPopupModal()!=nullptr;return p && p->status!="running" && p->status!="not_started";});
        IM_CHECK(sawRunning);IM_CHECK(!modalSeen);IM_CHECK(f->store->GetPrefitState(f->RefId())->status=="completed");
    });
    add("JFM_18_ImportOnlyOnRequest",[f](ImGuiTestContext* ctx) {
        IM_CHECK(Window("Import Data")==nullptr);
        GuiTests::SetFileDialogAnswers({Path::FromResolved(HzbDirectory()/"ivd_HZB25_T181_L0.dat")});ctx->MenuClick("//##MainMenuBar/File/Import/Files...");ctx->Yield(8);if(ctx->IsError())return;
        IM_CHECK(Window("Import Data")!=nullptr);Click(ctx,"Cancel");ctx->Yield(3);IM_CHECK(Window("Import Data")==nullptr);
    });
    add("JFM_19_ToolbarActionChangesPlotModel",[f](ImGuiTestContext* ctx) {
        f->Show(ctx,"Raw Plot");Click(ctx,"+ Empty Plot");const auto before=JFMPlotSessionTestAccess::Documents(*f->raw).size();Click(ctx,"Plot Selection");
        const auto after=JFMPlotSessionTestAccess::Documents(*f->raw);IM_CHECK_GT(after.size(),before);
        bool series=false;for(auto& doc:after)series|=!doc->Snapshot()->series.empty();IM_CHECK(series);
    });
    add("JFM_20_RangeChangeAutomaticallyRefits",[f](ImGuiTestContext* ctx) {
        f->Select(181);f->Prefit(ctx);if(ctx->IsError())return;f->Fit(ctx);if(ctx->IsError())return;
        const auto before=f->store->GetFitCurve(f->RefId());Click(ctx,"###Auto fit after range change");
        ctx->ItemInputValue(Item(ctx,"###Lower index"),20);ctx->Yield(3);
        Wait(ctx,[&]{auto curve=f->store->GetFitCurve(f->RefId());return curve && curve!=before;});
        IM_CHECK(f->store->GetFitState(f->RefId())->status=="completed");
    });
    add("RPT-01_ReportQuestionsPreviewSave",[f](ImGuiTestContext* ctx) {
        // A completed fit plus one runtime run of the same measurement: the report asks which one to use.
        const auto record=f->store->FindCharacteristic(f->RefId());IM_CHECK(record.has_value());if(!record)return;
        JFMFitState fit;fit.status="completed";fit.modelId="SD-RsRsh";fit.chiSquared=10;fit.reducedChiSquared=1.1;fit.converged=fit.accepted=true;
        fit.parameters["n"]={1.4,.02};fit.parameters["Rs"]={2.5,.1};
        JFMParameterDeterminability determined;determined.classification=JFMParameterClass::Determined;
        fit.determinability.parameters["n"]=determined;fit.determinability.parameters["Rs"]=determined;
        JFMPrefitState prefit;prefit.modelId="SD-RsRsh";prefit.status="completed";
        const auto prefitGeneration=f->store->BeginPrefit(f->RefId());
        IM_CHECK(f->store->ApplyPrefitResult(f->RefId(),prefitGeneration,prefit,{record->data.voltage,record->data.current}));
        const auto generation=f->store->BeginFit(f->RefId());
        IM_CHECK(f->store->ApplyFitResult(f->RefId(),generation,fit,{record->data.voltage,record->data.current}));
        JFMRuntimeModel model;model.id="rpt-model";
        JFMRuntimeRun run;run.id="rt-rpt";run.modelId=model.id;run.characteristicId=f->id;run.parameters={1.5};run.chiSquared=11;
        IM_CHECK(f->store->AppendRuntimeRun(f->project,model,run));
        ctx->MenuClick("//##MainMenuBar/File/Report...");ctx->Yield(6);
        f->Show(ctx,"Report");if(ctx->IsError())return;
        const auto question="###Several fits exist for "+record->info.name+". Which one should the report use?";
        Wait(ctx,[&]{return Item(ctx,question.c_str())!=0;},20);if(ctx->IsError())return;
        auto* window=ImGui::FindWindowByID(ctx->GetRef().ID);IM_CHECK(window!=nullptr);if(!window)return;
        ctx->CaptureReset();ImFormatString(ctx->CaptureArgs->InOutputFile,IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile),"RPT-01-questions.png");
        ctx->CaptureArgs->InCaptureRect=window->Rect();IM_CHECK(ctx->CaptureScreenshot());
        Click(ctx,question.c_str());if(ctx->IsError())return;
        Click(ctx,("SD-RsRsh · "+std::string(record->info.temperatureK?std::format("{:.1f} K",*record->info.temperatureK):"T not recorded")
            +" · JFM fit "+[&]{std::string id="jfm-fit";for(const auto& r:f->store->GetProjectSnapshot(f->project).fitRuns)if(r.name==record->info.name)id=r.id;return id;}()
            +" · date not recorded").c_str());
        if(ctx->IsError())return;
        // The preview renders the figure through the WYSIWYG raster as a host job.
        for(int frame=0;frame<120;++frame){ctx->Yield();std::this_thread::sleep_for(std::chrono::milliseconds(5));}
        ctx->CaptureReset();ImFormatString(ctx->CaptureArgs->InOutputFile,IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile),"RPT-01-preview.png");
        ctx->CaptureArgs->InCaptureRect=window->Rect();IM_CHECK(ctx->CaptureScreenshot());
        const auto directory=std::filesystem::temp_directory_path()/"sst-jfm-rpt-gui";std::filesystem::remove_all(directory);
        const auto md=directory/"report.md";
        ctx->ItemInputValue(Item(ctx,"###Save to"),md.string().c_str());ctx->Yield(3);
        Click(ctx,"Save .md");
        // Save runs as a host job: the file can exist half written, so wait for the fit section itself (gate flake kbvs2 run 6).
        const auto read=[&]{std::ifstream in(md,std::ios::binary);return std::string((std::istreambuf_iterator<char>(in)),std::istreambuf_iterator<char>());};
        Wait(ctx,[&]{return std::filesystem::exists(md) && std::filesystem::exists(directory/"report.report.json") && read().find("## Fit: SD-RsRsh")!=std::string::npos;},60);
        const std::string text=read();
        IM_CHECK(text.find("## Fit: SD-RsRsh")!=std::string::npos);
        IM_CHECK(std::filesystem::exists(directory/"report.report.json"));
        IM_CHECK(std::filesystem::exists(directory/"assets"/("jfm-"+std::to_string(f->id)+"-iv.png")));
        std::filesystem::remove_all(directory);
    });
    RegisterJFMModelTests(engine,app,f->settings);
}
}
int main(int argc,char** argv) {
    try {
        std::filesystem::path output;for(int i=1;i+1<argc;++i)if(std::string_view(argv[i])=="--output")output=std::filesystem::absolute(argv[i+1]);
        if(output.empty())return 2;std::filesystem::create_directories(output);
        JFMProject p;p.id="qa-startup";p.name="JFM startup fixture";JFMSeries series;series.id="startup-hzb";series.name="HZB";
        bool compatibilityOnly=false;
        for(int i=1;i+1<argc;++i)if(std::string_view(argv[i])=="--gui-tests")compatibilityOnly=std::string_view(argv[i+1])=="IMP-45";
        for(auto& c:compatibilityOnly?ImportFixtureCurves(CompatibilityDirectory()):Hzb()) {c.info.id=p.characteristics.size()+1;series.characteristicIds.push_back(c.info.id);p.characteristics.push_back(std::move(c.info));}p.series.push_back(std::move(series));
        const auto serialized=JFMProjectYamlSerializer::Serialize(p);if(!serialized)throw std::runtime_error(serialized.Error().userMessage);
        const auto path=output/"startup.jfm.yaml";{std::ofstream file(path);file<<serialized.Value();if(!file)throw std::runtime_error("Cannot write startup fixture");}
        std::string pathArg=path.string();char openArg[]="--open";std::vector<char*> args(argv,argv+argc);args.push_back(openArg);args.push_back(pathArg.data());
        return GuiTests::Run(int(args.size()),args.data(),SetupApplication,Register);
    } catch(const std::exception& e) {std::fprintf(stderr,"JFM GUI fixture: %s\n",e.what());return 2;}
}
