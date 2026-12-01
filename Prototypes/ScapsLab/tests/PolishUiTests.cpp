#include <gtest/gtest.h>
#include "Panel.hpp"
#include "Core/Presentation/TreeKeyboard.hpp"
#include "Core/Threading/ThreadAffinity.hpp"
#include "PlotUi.hpp"
#include <scaps_core/solver_core.hpp>
#include <imgui_internal.h>
#include <implot_internal.h>
#include <thread>
#include <fstream>
#include <filesystem>
#include <iomanip>
using namespace SST;
using namespace SST::ScapsLab;
namespace {
class PolishUi : public ::testing::Test {
protected:
    std::string logged;
    void SetUp() override {
        ImGui::CreateContext();ImPlot::CreateContext();auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize={1400,1000};io.DeltaTime=1.f/60;
        io.ConfigDebugHighlightIdConflicts=true;io.BackendFlags|=ImGuiBackendFlags_RendererHasTextures;io.Fonts->AddFontDefault();io.Fonts->Build();
    }
    void TearDown() override {ImPlot::DestroyContext();ImGui::DestroyContext();}
    void Frame(Panel& panel,float width,bool log=false) {
        ImGui::NewFrame();ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize({width,950});ImGui::Begin("Polish UI");if(log)ImGui::LogToBuffer();panel.RenderContent();if(log){logged=GImGui->LogBuffer.c_str();ImGui::LogFinish();}ImGui::End();ImGui::Render();
        EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);
    }
    void Small(Workflow& w) {
        w.lightResponse=true;auto d=CreateRef<ProjectDraft>(*DraftFromDocument(ReadProject(SCAPSLAB_PROJECT)));
        d->project.mesh.points_per_layer=21;d->project.voltage={0,.02,.01};w.Current().SetDraft(std::move(d));
    }
    void Finish(Workflow& w) {
        const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(30);
        while(w.Pending() && std::chrono::steady_clock::now()<end){w.OnUpdate(0);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        ASSERT_FALSE(w.Pending());
    }
    std::string Text(Panel& panel) {
        Frame(panel,1100,true);return logged;
    }
    bool Click(Panel& panel,const char* label,const char* scope="",const char* inner=nullptr) {
        Frame(panel,1100);Frame(panel,1100);const auto* window=ImGui::FindWindowByName("Polish UI");
        if(std::string_view(label)!="Cancel" && std::string_view(label)!="Clear simulations")for(const auto* child:GImGui->Windows)if(child->RootWindow==window && std::string_view(child->Name).find(label==std::string_view("Recalculate")?"Run toolbar":"controls")!=std::string_view::npos && child->Active){window=child;break;}
        auto seed=*scope?ImHashStr(scope,0,window->ID):window->ID;if(inner)seed=ImHashStr(inner,0,seed);const auto id=ImHashStr(label,0,seed);auto& io=ImGui::GetIO();
        for(float y=35;y<900;y+=4)for(float x=10;x<1000;x+=8){io.AddMousePosEvent(x,y);Frame(panel,1100);Frame(panel,1100);if(GImGui->HoveredId==id){io.AddMouseButtonEvent(0,true);Frame(panel,1100);io.AddMouseButtonEvent(0,false);Frame(panel,1100);return true;}}
        return false;
    }
};
}
TEST_F(PolishUi,TreeDeletionIsFocusedAndNeverRunsWhileTyping)
{
    auto& io=ImGui::GetIO();
    char buffer[64]="typed record";
    const auto frame=[&](bool text,bool other){ImGui::NewFrame();ImGui::Begin("Tree");ImGui::SetWindowFocus();if(text){ImGui::InputText("##edit",buffer,sizeof(buffer));ImGui::SetKeyboardFocusHere(-1);}ImGui::End();if(other){ImGui::Begin("Other");ImGui::SetWindowFocus();ImGui::End();}ImGui::Begin("Tree");const bool pressed=TreeDeletePressed();ImGui::End();ImGui::Render();return pressed;};
    frame(false,false);io.AddKeyEvent(ImGuiKey_Delete,true);EXPECT_TRUE(frame(false,false));io.AddKeyEvent(ImGuiKey_Delete,false);frame(false,false);
    io.AddKeyEvent(ImGuiKey_Backspace,true);EXPECT_FALSE(frame(false,true));io.AddKeyEvent(ImGuiKey_Backspace,false);frame(true,false);frame(true,false);
    io.AddKeyEvent(ImGuiKey_Delete,true);EXPECT_FALSE(frame(true,false));io.AddKeyEvent(ImGuiKey_Delete,false);frame(true,false);
}
TEST_F(PolishUi,ProjectTreeDeleteAndBackspaceUseTheLayerCommandAndUndo) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);auto draft=CreateRef<ProjectDraft>(*w.Current().draft);draft->project.interface_defects.clear();EditLayer(*draft,"add");w.Current().SetDraft(draft);
    const auto count=draft->layers.size();Panel panel(&w,0);Frame(panel,1100);Frame(panel,1100);
    ImGuiID id=ImHashStr("Polish UI");for(const auto* part:{"##project","##devices"})id=ImHashStr(part,0,id);id=ImHashStr(w.Current().id.c_str(),0,id);id=ImHashStr("##device",0,id);id=ImHashStr("##layers",0,id);int index=0;id=ImHashData(&index,sizeof(index),id);id=ImHashStr("##layer",0,id);
    auto& io=ImGui::GetIO();bool clicked=false;
    for(float y=50;y<850 && !clicked;y+=4){io.AddMousePosEvent(170,y);Frame(panel,1100);Frame(panel,1100);if(GImGui->HoveredId==id){io.AddMouseButtonEvent(0,true);Frame(panel,1100);io.AddMouseButtonEvent(0,false);Frame(panel,1100);clicked=true;}}
    ASSERT_TRUE(clicked);EXPECT_EQ(w.revealView,1);
    for(const auto key:{ImGuiKey_Delete,ImGuiKey_Backspace}){
        io.AddKeyEvent(key,true);Frame(panel,1100);io.AddKeyEvent(key,false);Frame(panel,1100);Finish(w);ASSERT_EQ(w.Current().draft->layers.size(),count-1);
        ASSERT_TRUE(w.Exec(Cmd::Undo::With()).value("ok",false));EXPECT_EQ(w.Current().draft->layers.size(),count);
    }
}
TEST_F(PolishUi,PreviewReleaseMatchesNormalSingleShotBitForBit)
{
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);auto plan=CreateRef<RunPlan>();plan->actions[0].include=plan->actions[0].onEdit=plan->actions[1].onEdit=true;plan->actions[1].range={SweepSampling::Points,false,0,.1,.01,11};
    ASSERT_TRUE(w.Exec(Cmd::SetRunPlan::Make(plan)).value("ok",false));w.livePreviewStride=4;w.dragging=w.interacting=true;
    auto edited=CreateRef<ProjectDraft>(*w.Current().draft);edited->project.temperature_K=310;ASSERT_TRUE(w.Exec(Cmd::EditDocument::Make(edited)).value("ok",false));
    for(int i=0;i<3;++i){w.OnUpdate(0);Finish(w);}EXPECT_FALSE(w.Current().previewV.empty());EXPECT_TRUE(w.Current().history.empty());
    w.dragging=w.interacting=false;w.Current().changedAt-=std::chrono::seconds(1);for(int i=0;i<3;++i){w.OnUpdate(0);Finish(w);}
    const auto releasedBand=w.Current().Band();const auto released=w.Current().Iv();ASSERT_EQ(released->points.size(),11u);
    Workflow normal(CreateRef<JobSystem>(nullptr,1));Small(normal);normal.Current().SetDraft(edited);ASSERT_TRUE(normal.Exec(Cmd::SingleShot::Make(plan)).value("ok",false));Finish(normal);
    const auto exact=normal.Current().Iv();ASSERT_EQ(exact->points.size(),released->points.size());
    const auto exactBand=normal.Current().Band();ASSERT_FALSE(exactBand->points.empty());ASSERT_FALSE(releasedBand->points.empty());
    for(const auto* key:{"Ec_eV","Ev_eV","EFn_eV","EFp_eV","n_m3","p_m3"})EXPECT_EQ(PointColumn(exactBand->points[0],key).get(),PointColumn(releasedBand->points[0],key).get());
    for(std::size_t i=0;i<exact->points.size();++i){const auto& a=exact->points[i];const auto& b=released->points[i];EXPECT_EQ(a.voltage_V,b.voltage_V);EXPECT_EQ(a.J_A_m2,b.J_A_m2);for(const auto* key:{"Ec_eV","Ev_eV","EFn_eV","EFp_eV","n_m3","p_m3"})EXPECT_EQ(PointColumn(a,key).get(),PointColumn(b,key).get());}
    EXPECT_TRUE(w.Current().previewV.empty());EXPECT_TRUE(w.Current().history.empty());
}
TEST_F(PolishUi,BiasNavigationKeepsNormalBandsAndLatestMissingBiasWins) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);
    ASSERT_TRUE(w.Exec(Cmd::SingleShot::Make()).value("ok",false));Finish(w);
    ASSERT_TRUE(w.Exec(Cmd::SelectRun::Make(w.Current().id,"")).value("ok",false));
    const auto revision=w.Current().revision;
    ASSERT_TRUE(w.Exec(Cmd::SelectBias::Make(1)).value("ok",false));
    EXPECT_FALSE(w.Current().changeIv);EXPECT_FALSE(w.Current().changeBand);EXPECT_FALSE(w.Current().Stale());
    w.Current().needsRecalculate=true;EXPECT_FALSE(w.Current().Stale());w.Current().needsRecalculate=false;
    Panel bands(&w,5);Frame(bands,1100);Frame(bands,1100);
    for(auto& plot:GImPlot->Plots.Buf)for(int j=0;j<plot.Items.GetLegendCount();++j) {
        const std::string label=plot.Items.GetLegendLabel(j);
        if(label=="Ec_eV" || label=="Ev_eV")EXPECT_EQ((plot.Items.GetLegendItem(j)->Color>>IM_COL32_A_SHIFT)&255u,255u);
    }
    w.Current().result.adopt(DropProfiles(*w.Current().Iv()));
    ASSERT_TRUE(w.Exec(Cmd::SelectBias::Make(0)).value("ok",false));w.lastBandLive={};w.OnUpdate(0);
    ASSERT_TRUE(w.Exec(Cmd::SelectBias::Make(2)).value("ok",false));
    for(int i=0;i<4;++i){w.lastBandLive={};w.OnUpdate(0);Finish(w);}
    ASSERT_FALSE(w.Current().Band()->points.empty());EXPECT_DOUBLE_EQ(w.Current().Band()->points[0].voltage_V,.02);
    EXPECT_EQ(w.Current().revision,revision);EXPECT_FALSE(w.Current().Stale());EXPECT_FALSE(w.Current().changeIv);
    EXPECT_EQ(w.Current().history.size(),1u);
    const auto run=w.Current().history.front().at("run_id").get<std::string>();
    auto runs=CreateRef<RunMap>(*w.Current().runs);(*runs)[run]=DropProfiles(*std::static_pointer_cast<const IvResult>(w.Current().RunResult(run)));w.Current().runs=std::move(runs);
    ASSERT_TRUE(w.Exec(Cmd::SelectRun::Make(w.Current().id,run)).value("ok",false));
    ASSERT_TRUE(w.Exec(Cmd::SelectBias::Make(1)).value("ok",false));
    for(int i=0;i<3;++i){w.lastBandLive={};w.OnUpdate(0);Finish(w);}
    ASSERT_TRUE(w.Current().storedBand);EXPECT_EQ(w.Current().detailRun,run);EXPECT_DOUBLE_EQ(w.Current().storedBand->points.front().voltage_V,.01);
    EXPECT_EQ(w.Current().history.size(),1u);
}
TEST_F(PolishUi,SingleShotsAppendUpdateInPlaceAndUndoTypedResults) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);
    EXPECT_FALSE(w.Exec(Cmd::UpdateSingleShot::With()).value("ok",true));
    for(int i=0;i<3;++i){ASSERT_TRUE(w.Exec(Cmd::SingleShot::Make()).value("ok",false));Finish(w);}
    auto& d=w.Current();ASSERT_EQ(d.history.size(),3u);const auto untouched=d.history.back().at("run_id");const auto first=d.RunResult(untouched);
    const auto id=d.selectedRun;const auto old=d.RunResult(id);const auto colour=d.history.back().at("colour");
    auto draft=CreateRef<ProjectDraft>(*d.draft);draft->project.temperature_K=325;
    ASSERT_TRUE(w.Exec(Cmd::EditDocument::Make(draft,"")).value("ok",false));
    ASSERT_TRUE(w.Exec(Cmd::SelectRun::Make(d.id,id)).value("ok",false));
    const auto depth=w.projectUndo.GetUndoDepth();
    ASSERT_TRUE(w.Dispatch({{"operation","update_current_single_shot"}}).value("ok",false));Finish(w);
    const auto updated=d.RunResult(id);EXPECT_NE(updated,old);EXPECT_DOUBLE_EQ(updated->snapshot->project.temperature_K,325);
    EXPECT_EQ(d.history.size(),3u);EXPECT_EQ(d.selectedRun,id);EXPECT_EQ(d.history.back().at("colour"),colour);EXPECT_EQ(w.projectUndo.GetUndoDepth(),depth+1);
    EXPECT_EQ(d.RunResult(untouched),first);
    ASSERT_TRUE(w.Exec(Cmd::Undo::With()).value("ok",false));EXPECT_EQ(d.RunResult(id),old);
    EXPECT_EQ(d.result.typed(),updated);EXPECT_FALSE(d.Stale());
    ASSERT_TRUE(w.Exec(Cmd::Redo::With()).value("ok",false));EXPECT_EQ(d.RunResult(id),updated);
    Panel iv(&w,10);Frame(iv,1100);Frame(iv,1100);
    int shots=0;for(auto& plot:GImPlot->Plots.Buf)for(int j=0;j<plot.Items.GetLegendCount();++j)if(std::string(plot.Items.GetLegendLabel(j)).find("Single shot")!=std::string::npos)++shots;
    EXPECT_EQ(shots,3);
}
TEST_F(PolishUi,TypedEditUsesDefaultCoarsePreviewBeforeExactRun) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);auto plan=CreateRef<RunPlan>();plan->actions[1].onEdit=true;
    ASSERT_TRUE(w.Exec(Cmd::SetRunPlan::Make(plan)).value("ok",false));
    auto draft=CreateRef<ProjectDraft>(*w.Current().draft);draft->project.voltage={-.1,.1,.01};draft->project.layers[0].Nd_m3*=1.1;
    ASSERT_TRUE(w.Exec(Cmd::EditDocument::Make(draft,"")).value("ok",false));w.lastFullMs=1;
    w.OnUpdate(0);ASSERT_TRUE(w.ActiveOp());EXPECT_TRUE(w.ActiveOp()->request.value("preview",false));EXPECT_EQ(w.ActiveOp()->request.value("stride",0),4);
    Finish(w);EXPECT_LT(w.Current().previewV.size(),21u);EXPECT_FALSE(w.Current().previewV.empty());
    w.Current().changedAt-=std::chrono::seconds(1);for(int i=0;i<3;++i){w.OnUpdate(0);Finish(w);}
    EXPECT_EQ(w.Current().Iv()->points.size(),21u);EXPECT_TRUE(w.Current().history.empty());EXPECT_TRUE(w.Current().previewV.empty());
}
TEST_F(PolishUi,HundredSingleShotsKeepCurvesAndBoundProfileRetention) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);std::size_t afterWarmup=0;
    for(int i=0;i<100;++i){ASSERT_TRUE(w.Exec(Cmd::SingleShot::Make()).value("ok",false));Finish(w);w.RestoreResultFocus();if(i==24)afterWarmup=PrivateBytes();}
    auto& d=w.Current();EXPECT_EQ(d.history.size(),100u);EXPECT_EQ(d.runs->size(),100u);
    std::set<std::array<double,4>> colours;for(const auto& run:d.history)colours.insert(run.at("colour").get<std::array<double,4>>());EXPECT_EQ(colours.size(),100u);
    int profiles=0;for(const auto& [id,result]:*d.runs){const auto iv=std::dynamic_pointer_cast<const IvResult>(result);ASSERT_TRUE(iv);EXPECT_EQ(iv->points.size(),3u);profiles+=HasProfiles(*iv);}
    EXPECT_LE(profiles,6);const auto bytes=PrivateBytes();EXPECT_LT(bytes,afterWarmup+(64u<<20));
    std::cout<<"sllive7 memory: 25 runs "<<afterWarmup<<", 100 runs "<<bytes<<", full profile runs "<<profiles<<"\n";
    const auto saved=w.Snapshot();EXPECT_EQ(saved.at("project").at("devices")[0].at("history").size(),100u);
    Workflow loaded(CreateRef<JobSystem>(nullptr,1));loaded.SetWorkspace(saved.at("project"));
    EXPECT_EQ(loaded.Current().history.size(),100u);EXPECT_EQ(loaded.Current().runs->size(),100u);
}
TEST_F(PolishUi,LogZeroReachesCurrentAxisFloorWithoutChangingDataOrFit) {
    const double x[]={-1,0,1},y[]={1,0,1};
    for(double floor:{1e-3,1e-6}) {
        ImGui::NewFrame();ImGui::SetNextWindowSize({900,700});ImGui::Begin("Log dip");
        ASSERT_TRUE(ImPlot::BeginPlot("I-V",{-1,500}));ImPlot::SetupAxes("V","|J|");
        ImPlot::SetupAxisScale(ImAxis_Y1,ImPlotScale_Log10);
        ImPlot::SetupAxesLimits(-1.1,1.1,floor,10.,ImPlotCond_Always);ImPlot::SetupFinish();
        auto* draw=ImPlot::GetPlotDrawList();const int before=draw->VtxBuffer.Size;
        DrawPlotLine("zero current",x,y,3);
        const auto bottom=ImPlot::PlotToPixels(0,floor);bool reached=false;
        for(int i=before;i<draw->VtxBuffer.Size;++i){const auto p=draw->VtxBuffer[i].pos;if(std::abs(p.x-bottom.x)<3 && std::abs(p.y-bottom.y)<3)reached=true;}
        EXPECT_TRUE(reached);EXPECT_EQ(y[1],0.);const auto fit=FitPlotBounds(x,y,false,true);ASSERT_TRUE(fit);EXPECT_EQ(fit->y.min,1.);
        ImPlot::EndPlot();ImGui::End();ImGui::Render();
    }
}
TEST_F(PolishUi,ClearConfirmationSurvivesFocusAndUsesOneUndoStep) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);
    ASSERT_TRUE(w.Exec(Cmd::SingleShot::Make()).value("ok",false));Finish(w);Panel panel(&w,18);
    w.clearSimulations=true;EXPECT_NE(Text(panel).find("Remove 1 stored simulation"),std::string::npos);
    ImGui::SetWindowFocus(nullptr);EXPECT_NE(Text(panel).find("Remove 1 stored simulation"),std::string::npos);
    ASSERT_TRUE(Click(panel,"Cancel",""));EXPECT_FALSE(w.clearSimulations);EXPECT_EQ(w.StoredSimulationCount(),1u);
    const auto depth=w.projectUndo.GetUndoDepth();w.clearSimulations=true;ASSERT_TRUE(Click(panel,"Clear simulations",""));
    EXPECT_FALSE(w.clearSimulations);EXPECT_EQ(w.StoredSimulationCount(),0u);EXPECT_EQ(w.projectUndo.GetUndoDepth(),depth+1);
    ASSERT_TRUE(w.Exec(Cmd::Undo::With()).value("ok",false));EXPECT_EQ(w.StoredSimulationCount(),1u);
}
TEST_F(PolishUi,SingleShotTemperatureDragReleaseShowsExactLive) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);auto plan=CreateRef<RunPlan>();plan->actions[0].onEdit=plan->actions[1].onEdit=true;
    ASSERT_TRUE(w.Exec(Cmd::SetRunPlan::Make(plan)).value("ok",false));ASSERT_TRUE(w.Exec(Cmd::SingleShot::Make(plan)).value("ok",false));Finish(w);
    const auto run=w.Current().selectedRun;const auto stored=w.Current().RunResult(run);ASSERT_FALSE(run.empty());
    w.dragging=w.interacting=true;auto next=CreateRef<ProjectDraft>(*w.Current().draft);next->project.temperature_K=320;
    ASSERT_TRUE(w.Exec(Cmd::EditDocument::Make(next,"temperature-drag")).value("ok",false));Finish(w);w.lastFullMs=200;
    for(int i=0;i<4;++i){w.lastLive=w.lastBandLive={};w.OnUpdate(0);Finish(w);}
    EXPECT_GT(w.previewsStarted,0u);EXPECT_FALSE(w.Current().previewV.empty());
    w.dragging=w.interacting=false;w.Current().changedAt-=std::chrono::seconds(1);
    for(int i=0;i<4;++i){w.OnUpdate(0);Finish(w);}
    EXPECT_EQ(w.Current().resultRevision,w.Current().revision);EXPECT_TRUE(w.Current().previewV.empty());EXPECT_TRUE(w.Current().selectedRun.empty());
    ASSERT_FALSE(w.Current().Iv()->points.empty())<<w.status;ASSERT_TRUE(w.Current().Iv()->snapshot)<<w.status;
    EXPECT_DOUBLE_EQ(w.Current().Iv()->snapshot->project.temperature_K,320);EXPECT_EQ(w.Current().RunResult(run),stored);EXPECT_EQ(w.Current().history.size(),1u);
    Panel band(&w,5);EXPECT_TRUE(w.Current().selectedRun.empty());EXPECT_EQ(Text(band).find("STORED result"),std::string::npos);
}
TEST_F(PolishUi,OnEditLoadNewAndDeviceEditRecalculateWithoutStoring) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);auto plan=CreateRef<RunPlan>();plan->actions[0].onEdit=plan->actions[1].onEdit=true;
    ASSERT_TRUE(w.Exec(Cmd::SetRunPlan::Make(plan)).value("ok",false));const auto workspace=w.Workspace();
    Workflow loaded(CreateRef<JobSystem>(nullptr,1));loaded.lightResponse=true;loaded.SetWorkspace(workspace);
    loaded.Current().changedAt-=std::chrono::seconds(1);for(int i=0;i<5;++i){loaded.OnUpdate(0);Finish(loaded);}
    EXPECT_FALSE(loaded.Current().Iv()->points.empty());EXPECT_FALSE(loaded.Current().Band()->points.empty());EXPECT_TRUE(loaded.Current().history.empty());
    auto edited=CreateRef<ProjectDraft>(*loaded.Current().draft);edited->project.layers.front().Nd_m3*=2;
    ASSERT_TRUE(loaded.Exec(Cmd::EditDocument::Make(edited)).value("ok",false));Finish(loaded);loaded.Current().changedAt-=std::chrono::seconds(1);
    for(int i=0;i<5;++i){loaded.OnUpdate(0);Finish(loaded);}
    ASSERT_TRUE(loaded.Current().Iv()->snapshot);EXPECT_DOUBLE_EQ(loaded.Current().Iv()->snapshot->project.layers.front().Nd_m3,edited->project.layers.front().Nd_m3);
    ASSERT_TRUE(loaded.Dispatch({{"operation","device_add"}}).value("ok",false));
    EXPECT_TRUE(loaded.Current().runPlan->actions[0].onEdit);EXPECT_TRUE(loaded.Current().runPlan->actions[1].onEdit);
    loaded.Current().changedAt-=std::chrono::seconds(1);for(int i=0;i<5;++i){loaded.OnUpdate(0);Finish(loaded);}
    EXPECT_FALSE(loaded.Current().Iv()->points.empty());EXPECT_TRUE(loaded.Current().history.empty());
}
TEST_F(PolishUi,BiasSelectionUpdatesLiveAndStoredProfilesWithoutStoring) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);ASSERT_TRUE(w.Exec(Cmd::SingleShot::Make()).value("ok",false));Finish(w);
    const auto run=w.Current().selectedRun;const auto stored=w.Current().RunResult(run);const auto count=w.Current().history.size();
    w.interacting=true;Panel band(&w,5),gr(&w,22);
    for(bool live:{false,true}) {
        if(live)ASSERT_TRUE(w.Exec(Cmd::SelectRun::Make(w.Current().id,"")).value("ok",false));
        for(int index:{2,1,0,2,0}) {
            ASSERT_TRUE(w.Dispatch({{"operation","select_bias"},{"index",index}}).value("ok",false));
            const auto& point=PointAtBias(*w.Current().ProfileSweep(),*w.Current().ProfileBand(),index);
            EXPECT_TRUE(point.details);EXPECT_DOUBLE_EQ(point.voltage_V,.01*index);w.OnUpdate(0);
            EXPECT_FALSE(w.Pending());EXPECT_FALSE(w.Current().needsBiasDetails);
            EXPECT_EQ(Text(band).find("Loading details"),std::string::npos);EXPECT_EQ(Text(gr).find("Loading details"),std::string::npos);
        }
    }
    EXPECT_EQ(w.Current().RunResult(run),stored);EXPECT_EQ(w.Current().history.size(),count);
    EXPECT_EQ(w.liveBandsStarted,0u);EXPECT_FALSE(w.Dispatch({{"operation","select_bias"},{"index",99}}).value("ok",true));
    EXPECT_EQ(w.Current().selectedBias,0);
}
TEST_F(PolishUi,ControlPanelRecalculatesLiveWithoutStoring) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);
    auto plan=CreateRef<RunPlan>();plan->actions[1].range=SweepRange{SweepSampling::Points,false,0,.01,.01,2};
    ASSERT_TRUE(w.Exec(Cmd::SetRunPlan::Make(plan)).value("ok",false));Panel panel(&w,4);
    ASSERT_TRUE(Click(panel,"Recalculate"));Finish(w);
    EXPECT_TRUE(w.response.value("ok",false))<<w.status;EXPECT_TRUE(w.Current().history.empty());EXPECT_TRUE(w.Current().selectedRun.empty());EXPECT_FALSE(w.Current().Iv()->points.empty());
}
TEST_F(PolishUi,ControlPanelToolbarScrollsInNarrowDock) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);Panel panel(&w,4);Frame(panel,190);Frame(panel,190);
    ImGuiWindow* toolbar=nullptr;for(auto* child:GImGui->Windows)if(std::string_view(child->Name).find("Run toolbar")!=std::string_view::npos)toolbar=child;
    ASSERT_NE(toolbar,nullptr);EXPECT_GT(toolbar->ScrollMax.x,0);EXPECT_TRUE(toolbar->ScrollbarX);EXPECT_LT(toolbar->Size.y,3*ImGui::GetFrameHeightWithSpacing());
    toolbar->Scroll.x=toolbar->ScrollMax.x;Frame(panel,190);EXPECT_GT(toolbar->Scroll.x,0);
}
TEST_F(PolishUi,PlotCtrlPCapturesLiveWithoutAddingComputeButtons) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);ASSERT_TRUE(w.Exec(Cmd::RecalculateLive::Make(ActionKind::Iv)).value("ok",false));Finish(w);
    Panel panel(&w,10);Frame(panel,1100);Frame(panel,1100);ImGui::SetWindowFocus("Polish UI");
    auto& io=ImGui::GetIO();io.AddKeyEvent(ImGuiMod_Ctrl,true);io.AddKeyEvent(ImGuiKey_P,true);Frame(panel,1100);
    io.AddKeyEvent(ImGuiKey_P,false);io.AddKeyEvent(ImGuiMod_Ctrl,false);Frame(panel,1100);Finish(w);
    EXPECT_EQ(w.Current().history.size(),1u);
}
TEST_F(PolishUi,EditingTagsWhileBandIsVisibleKeepsDocumentReferencesValid) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);w.autoRecalculate=w.autoRecalculateBand=false;
    ASSERT_TRUE(w.Exec(Cmd::RecalculateLive::Make(ActionKind::Band)).value("ok",false));Finish(w);Panel panel(&w,5);
    ASSERT_TRUE(Click(panel,"##device-properties-header"));Frame(panel,1100);
    ImGuiWindow* popup=nullptr;for(auto* window:GImGui->Windows)if(window->Active && (window->Flags&ImGuiWindowFlags_Popup))popup=window;
    ASSERT_NE(popup,nullptr);EXPECT_GE(popup->Size.x,420.f);auto& io=ImGui::GetIO();const auto id=ImHashStr("##tags",0,ImHashStr("Tags",0,popup->ID));bool found=false;
    for(float y=popup->Pos.y;y<popup->Pos.y+popup->Size.y && !found;y+=4)for(float x=popup->Pos.x;x<popup->Pos.x+popup->Size.x && !found;x+=8){io.AddMousePosEvent(x,y);Frame(panel,1100);Frame(panel,1100);found=GImGui->HoveredId==id;}
    ASSERT_TRUE(found);io.AddMouseButtonEvent(0,true);Frame(panel,1100);io.AddMouseButtonEvent(0,false);Frame(panel,1100);
    io.AddInputCharactersUTF8("validation");Frame(panel,1100);io.AddKeyEvent(ImGuiKey_Enter,true);EXPECT_NO_THROW(Frame(panel,1100));io.AddKeyEvent(ImGuiKey_Enter,false);Frame(panel,1100);
    EXPECT_EQ(w.Current().draft->classification.tags,(std::vector<std::string>{"validation"}));
    ASSERT_TRUE(w.Exec(Cmd::Undo::With()).value("ok",false));EXPECT_TRUE(w.Current().draft->classification.tags.empty());
}
TEST_F(PolishUi,BatchKeepsReadableNumericColumnsInNarrowDock) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);Panel panel(&w,16);
    for(float width:{405.f,1100.f}) {
        for(int f=0;f<3;++f)Frame(panel,width);
        const auto* window=ImGui::FindWindowByName("Polish UI");ASSERT_NE(window,nullptr);
        const auto* table=GImGui->Tables.GetByKey(ImHashStr("Batch parameter table",0,window->ID));ASSERT_NE(table,nullptr);
        EXPECT_LE(table->RowPosY2-table->RowPosY1,ImGui::GetFrameHeight()+2*ImGui::GetStyle().CellPadding.y+1);
        for(int col:{2,3})EXPECT_GE(table->Columns[col].WidthGiven,150.f);
        EXPECT_GE(table->Columns[4].WidthGiven,60.f);EXPECT_TRUE(table->Flags&ImGuiTableFlags_ScrollX);
    }
}
TEST_F(PolishUi,RunRangeKeepsReadableColumnsAtSavedDefaultAndWideWidths) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));w.autoRecalculate=w.autoRecalculateBand=false;w.Current().SetDocument(ReadProject(SCAPSLAB_PROJECT));Panel panel(&w,4);
    for(float width:{405.f,620.f,1100.f}) {
        for(int f=0;f<3;++f)Frame(panel,width);
        const auto* window=ImGui::FindWindowByName("Polish UI");ASSERT_NE(window,nullptr);
        const auto* range=GImGui->Tables.GetByKey(ImHashStr("Run Actions",0,window->ID));ASSERT_NE(range,nullptr);
        EXPECT_EQ(range->ColumnsCount,9);EXPECT_EQ(range->CurrentRow,int(std::count_if(w.Current().runPlan->actions.begin(),w.Current().runPlan->actions.end(),[](const auto& a){return !IsDlts(a.kind);})));
        const auto* transients=GImGui->Tables.GetByKey(ImHashStr("Transient Actions",0,window->ID));ASSERT_NE(transients,nullptr);EXPECT_EQ(transients->ColumnsCount,3);EXPECT_EQ(transients->CurrentRow+1,kActionCount-6);
        for(int col:{3,4,5,7})EXPECT_GE(range->Columns[col].WidthGiven,110.f);
        EXPECT_LT(range->Columns[6].WidthGiven,range->Columns[3].WidthGiven);
        if(width<1000)EXPECT_TRUE(range->Flags&ImGuiTableFlags_ScrollX);
    }
}
TEST_F(PolishUi,IvRunningAndPreviewStatusStaysAboveEveryLegendPosition) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));w.autoRecalculate=w.autoRecalculateBand=false;Panel panel(&w,10);
    auto& d=w.Current();auto iv=CreateRef<IvResult>();for(int i=0;i<2;++i){IvPoint point;point.voltage_V=i*.1;point.J_A_m2=1.+i;point.valid=true;iv->points.push_back(std::move(point));}d.result.adopt(iv);d.liveRunning=true;d.liveV={0,.1};d.liveJ={1.,2.};
    for(int mode:{0,1,2})for(int corner:{ImPlotLocation_NorthWest,ImPlotLocation_NorthEast,ImPlotLocation_SouthEast})for(float width:{405.f,620.f}) {
        d.liveRunning=mode==0;d.previewV={0,.1};d.previewJ={1.,2.};d.previewCoarse=mode==1;
        w.plotSession.settings.plots["I-V compare"].legendLocation=corner;
        for(int f=0;f<3;++f)Frame(panel,width);
        const auto* window=ImGui::FindWindowByName("Polish UI");const ImPlotPlot* plot=nullptr;
        for(int i=0;i<GImPlot->Plots.GetBufSize();++i){const auto* p=GImPlot->Plots.GetByIndex(i);if(p->HasTitle() && std::string(p->GetTitle())=="I-V compare")plot=p;}
        ASSERT_NE(plot,nullptr);ASSERT_GT(plot->Items.GetLegendCount(),0);
        int header=0;
        const auto orange=ImGui::ColorConvertFloat4ToU32(LiveCurveColour);
        for(const auto* child:GImGui->Windows)if(child->RootWindow==window)for(const auto& v:child->DrawList->VtxBuffer) {
            if(v.col==orange && v.pos.y<plot->FrameRect.Min.y){++header;EXPECT_FALSE(plot->Items.Legend.Rect.Contains(v.pos));}
            EXPECT_NE(v.col,IM_COL32(255,140,25,230));
        }
        EXPECT_GT(header,0);
    }
}
TEST_F(PolishUi,LogYAutoFitIgnoresZerosDenormalsHiddenNoiseAndEmptySeries) {
    PlotSession session;
    for(bool empty:{false,true})for(int frame=0;frame<3;++frame) {
        ImGui::NewFrame();ImGui::SetNextWindowSize({900,700});ImGui::Begin("Log fit");
        ASSERT_TRUE(BeginSavedPlot(session,"All log Y",{-1,500}));ImPlot::SetupAxes("x","rate");ImPlot::SetupAxisScale(ImAxis_Y1,ImPlotScale_Log10);
        ImPlot::SetupAxis(ImAxis_Y2,"sheet",ImPlotAxisFlags_AuxDefault);ImPlot::SetupAxisScale(ImAxis_Y2,ImPlotScale_Log10);SetupSavedPlot(session,"All log Y");
        const double x[]={0,1,2,3,4,5,6},y[]={0,-1,std::numeric_limits<double>::denorm_min(),1e-198,1e6,1e8,NAN};
        const double zeros[]={0,0,0,0,0,0,0},hidden[]={1e30,1e30};
        auto* plot=ImPlot::GetCurrentPlot();
        for(auto axis:{ImAxis_Y1,ImAxis_Y2}) {
            ImPlot::SetAxes(ImAxis_X1,axis);const auto name=axis==ImAxis_Y1?"bulk":"sheet";
            ImPlot::PlotLine(name,x,empty?zeros:y,7);
            const auto hiddenName=std::string(name)+" hidden";ImPlot::HideNextItem(true,ImPlotCond_Always);session.settings.plots["All log Y"].hidden.insert(ImGui::GetID(hiddenName.c_str()));
            ImPlot::PlotLine(hiddenName.c_str(),x,hidden,2);
        }
        EndSavedPlot(session,"All log Y");
        for(auto axis:{ImAxis_Y1,ImAxis_Y2}) {
            const auto& range=plot->Axes[axis].Range;
            EXPECT_GT(range.Min,0);
            if(!empty){EXPECT_LE(range.Min,1e-198);EXPECT_GT(range.Max,1e8);EXPECT_LT(range.Max,1e12);}
        }
        ImGui::End();ImGui::Render();
    }
    EXPECT_FALSE(session.settings.plots["All log Y"].manual);EXPECT_EQ(session.revision,0u);
}
TEST_F(PolishUi,PinnedStoredViewSurvivesEditsAndOffersBackToLive) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);
    ASSERT_TRUE(w.Exec(Cmd::SingleShot::Make()).value("ok",false));Finish(w);
    const auto run=w.Current().selectedRun;const auto stored=w.Current().RunResult(run);w.Current().pinStoredView=true;
    auto next=CreateRef<ProjectDraft>(*w.Current().draft);next->project.temperature_K=320;
    ASSERT_TRUE(w.Exec(Cmd::EditDocument::Make(next)).value("ok",false));Finish(w);
    EXPECT_EQ(w.Current().selectedRun,run);Panel panel(&w,5);
    EXPECT_FALSE(w.Current().selectedRun.empty());
    ASSERT_TRUE(Click(panel,"###back-to-live","plot-toolbar","band"));EXPECT_TRUE(w.Current().selectedRun.empty());EXPECT_FALSE(w.Current().pinStoredView);
    EXPECT_EQ(w.Current().RunResult(run),stored);
}
TEST_F(PolishUi,BandOnlyOnEditLoadsAndTracksDeviceEdits) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);auto plan=CreateRef<RunPlan>();plan->actions[0].onEdit=true;
    ASSERT_TRUE(w.Exec(Cmd::SetRunPlan::Make(plan)).value("ok",false));
    w.Current().changedAt-=std::chrono::seconds(1);for(int i=0;i<3;++i){w.OnUpdate(0);Finish(w);}
    EXPECT_TRUE(w.Current().Iv()->points.empty());ASSERT_FALSE(w.Current().Band()->points.empty());
    auto next=CreateRef<ProjectDraft>(*w.Current().draft);next->project.temperature_K=310;
    ASSERT_TRUE(w.Exec(Cmd::EditDocument::Make(next)).value("ok",false));Finish(w);w.Current().changedAt-=std::chrono::seconds(1);w.lastBandLive={};
    for(int i=0;i<3;++i){w.OnUpdate(0);Finish(w);}
    ASSERT_TRUE(w.Current().Band()->snapshot);EXPECT_DOUBLE_EQ(w.Current().Band()->snapshot->project.temperature_K,310);
    EXPECT_TRUE(w.Current().BandFresh());EXPECT_TRUE(w.Current().history.empty());
}
TEST_F(PolishUi,StoredIvClickSelectsBiasEvenWhenLiveCurveIsArchived) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);
    ASSERT_TRUE(w.Exec(Cmd::SingleShot::Make()).value("ok",false));Finish(w);Panel panel(&w,10);
    Frame(panel,1100);Frame(panel,1100);
    const ImPlotPlot* plot=nullptr;for(int i=0;i<GImPlot->Plots.GetBufSize();++i){const auto* p=GImPlot->Plots.GetByIndex(i);if(p->HasTitle() && std::string(p->GetTitle())=="I-V compare")plot=p;}
    ASSERT_NE(plot,nullptr);
    const auto& axis=plot->Axes[ImAxis_X1];const double value=w.Current().Iv()->points.at(2).voltage_V;
    auto& io=ImGui::GetIO();io.AddMousePosEvent(float(axis.PlotToPixels(value)),plot->PlotRect.GetCenter().y);Frame(panel,1100);Frame(panel,1100);
    io.AddMouseButtonEvent(0,true);Frame(panel,1100);io.AddMouseButtonEvent(0,false);Frame(panel,1100);
    EXPECT_EQ(w.Current().selectedBias,2);EXPECT_DOUBLE_EQ(w.Current().biasVoltage_V,.02);EXPECT_EQ(w.Current().history.size(),1u);
}
TEST_F(PolishUi,TemperatureMouseDragAfterSingleShotReturnsExactLive) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);auto plan=CreateRef<RunPlan>();plan->actions[0].onEdit=plan->actions[1].onEdit=true;
    ASSERT_TRUE(w.Exec(Cmd::SetRunPlan::Make(plan)).value("ok",false));ASSERT_TRUE(w.Exec(Cmd::SingleShot::Make(plan)).value("ok",false));Finish(w);
    const auto run=w.Current().selectedRun;const auto stored=w.Current().RunResult(run);
    Panel panel(&w,4);Frame(panel,1100);Frame(panel,1100);
    const auto* window=ImGui::FindWindowByName("Polish UI");const auto scope=ImHashStr("Temperature [K]",0,window->ID);
    const auto* row=GImGui->Tables.GetByKey(ImHashStr("Temperature [K]",0,scope));ASSERT_NE(row,nullptr);
    const float x=row->Columns[1].MinX+row->Columns[1].WidthGiven*.4f,y=row->OuterRect.GetCenter().y;
    auto& io=ImGui::GetIO();io.AddMousePosEvent(x,y);Frame(panel,1100);Frame(panel,1100);
    w.dragging=w.interacting=true;io.AddMouseButtonEvent(0,true);Frame(panel,1100);io.AddMousePosEvent(x+80,y);Frame(panel,1100);Finish(w);
    EXPECT_TRUE(w.dragSeen);const double temperature=w.Current().draft->project.temperature_K;EXPECT_NE(temperature,300.);
    w.lastFullMs=200;for(int i=0;i<4;++i){w.lastLive=w.lastBandLive={};w.OnUpdate(0);Finish(w);}
    EXPECT_FALSE(w.Current().previewV.empty());EXPECT_GT(w.previewsStarted,0u);
    io.AddMouseButtonEvent(0,false);Frame(panel,1100);Finish(w);w.dragging=w.interacting=false;w.Current().changedAt-=std::chrono::seconds(1);
    for(int i=0;i<4;++i){w.OnUpdate(0);Finish(w);}
    ASSERT_TRUE(w.Current().Iv()->snapshot);EXPECT_DOUBLE_EQ(w.Current().Iv()->snapshot->project.temperature_K,temperature);
    EXPECT_EQ(w.Current().resultRevision,w.Current().revision);EXPECT_TRUE(w.Current().selectedRun.empty());EXPECT_TRUE(w.Current().previewV.empty());
    EXPECT_EQ(w.Current().RunResult(run),stored);EXPECT_EQ(w.Current().history.size(),1u);Panel band(&w,5);EXPECT_TRUE(w.Current().selectedRun.empty());
}
TEST_F(PolishUi,MissingStoredBiasUsesEffectiveSnapshotAfterLiveModelEdit) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);auto plan=CreateRef<RunPlan>();plan->actions[1].temperature_K=315;
    ASSERT_TRUE(w.Exec(Cmd::SingleShot::Make(plan)).value("ok",false));Finish(w);
    const auto run=w.Current().selectedRun;const auto stored=w.Current().RunResult(run);ASSERT_TRUE(stored->snapshot);EXPECT_DOUBLE_EQ(stored->snapshot->project.temperature_K,315);
    auto next=CreateRef<ProjectDraft>(*w.Current().draft);next->project.temperature_K=330;
    ASSERT_TRUE(w.Exec(Cmd::EditDocument::Make(next)).value("ok",false));Finish(w);
    ASSERT_TRUE(w.Exec(Cmd::SelectRun::Make(w.Current().id,run)).value("ok",false));
    ASSERT_TRUE(w.Exec(Cmd::SelectBias::Make(2)).value("ok",false));
    ASSERT_TRUE(w.Exec(Cmd::RecalculateStoredBias::With()).value("ok",false));Finish(w);
    ASSERT_TRUE(w.Current().storedBand);EXPECT_DOUBLE_EQ(w.Current().storedBand->snapshot->project.temperature_K,315);
    EXPECT_DOUBLE_EQ(w.Current().storedBand->points.front().voltage_V,.02);EXPECT_DOUBLE_EQ(w.Current().draft->project.temperature_K,330);
    EXPECT_EQ(w.Current().RunResult(run),stored);EXPECT_EQ(w.Current().selectedRun,run);EXPECT_EQ(w.Current().history.size(),1u);
}
TEST_F(PolishUi,DarkDeviceGenerationRecombinationUsesMeaningfulLogRange) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));w.lightResponse=true;w.autoRecalculate=w.autoRecalculateBand=false;
    auto draft=CreateRef<ProjectDraft>(*DraftFromDocument(ReadProject(SCAPSLAB_PROJECT)));
    draft->project.mesh.points_per_layer=11;draft->project.voltage={0,0,.01};draft->project.illumination.enabled=false;w.Current().SetDraft(std::move(draft));
    ASSERT_TRUE(w.Dispatch({{"operation","run"}}).value("ok",false));
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(20);
    while(w.Pending() && std::chrono::steady_clock::now()<deadline){w.OnUpdate(0);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    ASSERT_FALSE(w.Pending());ASSERT_TRUE(w.response.value("ok",false));Panel panel(&w,22);
    for(int frame=0;frame<3;++frame)Frame(panel,900);
    const ImPlotPlot* plot=nullptr;
    for(int i=0;i<GImPlot->Plots.GetBufSize();++i){const auto* p=GImPlot->Plots.GetByIndex(i);if(p->HasTitle() && std::string(p->GetTitle())=="G(x), R(x)")plot=p;}
    ASSERT_NE(plot,nullptr);const auto& range=plot->Axes[ImAxis_Y1].Range;
    EXPECT_GT(range.Min,0);EXPECT_TRUE(std::isfinite(range.Max));EXPECT_LT(std::log10(range.Max)-std::log10(range.Min),14.);
}
TEST_F(PolishUi,FlatBandSliderTakeoverIsOneUndoGesture) {
    for(const auto* side:{"left","right"}) {
        Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);w.autoRecalculate=w.autoRecalculateBand=false;
        auto draft=CreateRef<ProjectDraft>(*w.Current().draft);draft->project.left_contact.flat_band=draft->project.right_contact.flat_band=true;draft->project.left_contact.phi_m_eV=draft->project.right_contact.phi_m_eV=7.75;w.Current().SetDraft(draft);
        const auto device=scaps_core::make_device_from_project(draft->project);const auto mesh=scaps_core::build_mesh(device,draft->project.mesh);const auto pc=scaps_core::physical_constants(draft->project.constants_mode);
        const auto node=std::string_view(side)=="left"?std::size_t(0):mesh.size()-1;std::vector<scaps_core::DefectLevel> scratch;const auto& defects=scaps_core::node_defects(device,mesh,node,scratch,draft->project.temperature_K,pc);
        const double derived=-scaps_core::equilibrium_contact_bc(device.contact_left,mesh.nodes[node],draft->project.temperature_K,pc,defects).psi_V;
        Panel panel(&w,2);Frame(panel,1100);Frame(panel,1100);
        const auto depth=w.Current().undo.GetUndoDepth();const auto* window=ImGui::FindWindowByName("Polish UI");
        ImGuiID seed=0;for(const auto* child:GImGui->Windows)if(child->ParentWindow==window && std::string_view(child->Name).find("controls")!=std::string_view::npos)seed=child->ID;ASSERT_NE(seed,0u);
        const auto table=ImHashStr("Contact work function",0,ImHashStr(side,0,seed));const auto id=ImHashStr("##value",0,ImHashStr("##phi_m",0,table));
        auto& io=ImGui::GetIO();ImVec2 at;bool found=false;
        for(float y=60;y<800 && !found;y+=6){io.AddMousePosEvent(700,y);Frame(panel,1100);Frame(panel,1100);if(GImGui->HoveredId==id){at={700,y};found=true;}}
        ASSERT_TRUE(found)<<side;io.AddKeyEvent(ImGuiMod_Shift,true);Frame(panel,1100);io.AddMouseButtonEvent(0,true);Frame(panel,1100);
        for(int step=1;step<=10;++step){io.AddMousePosEvent(at.x+step,at.y);Frame(panel,1100);}
        io.AddMouseButtonEvent(0,false);Frame(panel,1100);
        const auto& contact=std::string_view(side)=="left"?w.Current().draft->project.left_contact:w.Current().draft->project.right_contact;
        EXPECT_NEAR(contact.phi_m_eV,derived,.05);EXPECT_GT(std::abs(contact.phi_m_eV-7.75),.1);
        io.AddKeyEvent(ImGuiMod_Shift,false);Frame(panel,1100);
        EXPECT_FALSE(contact.flat_band.value());EXPECT_EQ(w.Current().undo.GetUndoDepth(),depth+1);EXPECT_NE(w.status.find("took over flat band"),std::string::npos);
        io.AddMousePosEvent(at.x,at.y);io.AddMouseButtonEvent(1,true);Frame(panel,1100);io.AddMouseButtonEvent(1,false);Frame(panel,1100);Frame(panel,1100,true);
        EXPECT_NE(logged.find("Quick batch:"),std::string::npos)<<side;
        io.AddKeyEvent(ImGuiKey_Escape,true);Frame(panel,1100);io.AddKeyEvent(ImGuiKey_Escape,false);Frame(panel,1100);
        ASSERT_TRUE(w.Exec(Cmd::Undo::With()).value("ok",false));const auto& restored=std::string_view(side)=="left"?w.Current().draft->project.left_contact:w.Current().draft->project.right_contact;
        EXPECT_TRUE(restored.flat_band.value());EXPECT_EQ(restored.phi_m_eV,std::string_view(side)=="left"?draft->project.left_contact.phi_m_eV:draft->project.right_contact.phi_m_eV);
        io.AddMousePosEvent(at.x,at.y);io.AddMouseButtonEvent(0,true);Frame(panel,1100);io.AddMousePosEvent(at.x+20,at.y);Frame(panel,1100);
        io.AddKeyEvent(ImGuiKey_Escape,true);Frame(panel,1100);io.AddKeyEvent(ImGuiKey_Escape,false);io.AddMouseButtonEvent(0,false);Frame(panel,1100);
        const auto& cancelled=std::string_view(side)=="left"?w.Current().draft->project.left_contact:w.Current().draft->project.right_contact;
        EXPECT_TRUE(cancelled.flat_band.value());EXPECT_EQ(cancelled.phi_m_eV,std::string_view(side)=="left"?draft->project.left_contact.phi_m_eV:draft->project.right_contact.phi_m_eV);EXPECT_EQ(w.Current().undo.GetUndoDepth(),depth);
    }
}
TEST_F(PolishUi,DrawnContactAndDopingFramesKeepGestureMeshAndSampling) {
    const char* evidence=std::getenv("SCAPSLAB_LIVE_EVIDENCE");std::ofstream output;if(evidence)output.open(evidence);
    if(output)output<<std::setprecision(17)<<"gesture,frame,parameter,render_ms,frame_period_ms,band_revision,x_um,Ec_eV,raw_Ec_eV,source_Ec_eV,from_Ec_eV,morph_elapsed,plot_gen\n";
    for(int parameter=0;parameter<3;++parameter) {
        Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);w.autoRecalculate=false;w.autoRecalculateBand=true;
        auto draft=CreateRef<ProjectDraft>(*w.Current().draft);draft->project.left_contact.flat_band=draft->project.right_contact.flat_band=false;draft->project.left_contact.phi_m_eV=4.3;draft->project.right_contact.phi_m_eV=4.7;w.Current().SetDraft(draft);
        ASSERT_TRUE(w.Exec(Cmd::RecalculateLive::Make(ActionKind::Band)).value("ok",false));Finish(w);ASSERT_TRUE(w.Current().warmBand);
        const auto grid=w.Current().warmBand->x_m;Panel panel(&w,5);Frame(panel,1100);Frame(panel,1100);
        w.dragging=w.interacting=true;w.lastFullMs=200;w.OnUpdate(0);const auto samples=w.Current().liveBiases;
        const auto start=std::chrono::steady_clock::now();auto lastFrame=start;std::vector<double> previous;double maxDelta=0;int drawn=0;
        for(int frame=0;frame<120;++frame) {
            const auto frameStart=std::chrono::steady_clock::now();const double period=frame==0?1000./60:std::chrono::duration<double,std::milli>(frameStart-lastFrame).count();lastFrame=frameStart;ImGui::GetIO().DeltaTime=float(period/1000.);
            double value=parameter==2?1.+.001*frame:(parameter==0?4.3:4.7)+.0001*frame;
            auto next=CreateRef<ProjectDraft>(*w.Current().draft);if(parameter==0)next->project.left_contact.phi_m_eV=value;else if(parameter==1)next->project.right_contact.phi_m_eV=value;else {auto& layer=next->project.layers.front();const auto& base=draft->project.layers.front();if(base.Nd_m3>=base.Na_m3)layer.Nd_m3=base.Nd_m3*value;else layer.Na_m3=base.Na_m3*value;}
            ASSERT_TRUE(w.Exec(Cmd::EditDocument::Make(next,"recorded-drag")).value("ok",false));w.lastFullMs=frame%2?50:500;w.OnUpdate(0);
            const auto t=std::chrono::steady_clock::now();Frame(panel,1100);const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t).count();
            EXPECT_EQ(w.Current().liveStride,4);EXPECT_EQ(w.Current().liveBiases,samples);ASSERT_TRUE(w.Current().liveMesh);EXPECT_EQ(*w.Current().liveMesh,grid);
            EXPECT_EQ(w.Current().Band()->mesh_x_m.get(),grid);EXPECT_EQ(w.Current().warmBand->x_m,grid);
            for(const auto& [id,c]:w.plotSession.curves)if(id.ends_with("/Ec_eV")){
                if(previous.size()==c.y.size())for(std::size_t i=0;i<c.y.size();++i)maxDelta=std::max(maxDelta,std::abs(c.y[i]-previous[i]));previous=c.y;++drawn;
                if(output)for(std::size_t i=0;i<c.x.size();++i)output<<parameter<<','<<frame<<','<<value<<','<<ms<<','<<period<<','<<w.Current().bandRevision<<','<<c.x[i]<<','<<c.y[i]<<','<<(w.Current().Band()->points.empty() || i>=w.Current().Band()->points[0].Ec_eV.size()?NAN:w.Current().Band()->points[0].Ec_eV.get()[i])<<','<<c.sourceY[i]<<','<<c.from[i]<<','<<c.elapsed<<','<<w.plotGen<<'\n';
            }
            std::this_thread::sleep_until(frameStart+std::chrono::milliseconds(15));
        }
        EXPECT_GT(drawn,100);EXPECT_GT(maxDelta,1e-7);EXPECT_LT(maxDelta,.002);EXPECT_GT(w.liveBandsStarted,2u);
        const double seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();std::cout<<"drawn gesture "<<parameter<<": max Ec frame delta "<<maxDelta<<" eV, "<<w.liveBandsStarted/seconds<<" solves/s, "<<120/seconds<<" frames/s\n";
        w.dragging=w.interacting=false;w.autoRecalculateBand=false;Finish(w);w.OnUpdate(0);EXPECT_FALSE(w.Current().liveGesture);EXPECT_FALSE(w.Current().liveMesh);
    }
}

TEST_F(PolishUi,SpatialLegendsShowOnlyPrimaryQuantitiesAndLiveIsGhost) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);w.autoRecalculate=w.autoRecalculateBand=false;
    w.plotSession.settings.grFollow=false;
    const auto band=[&]{EXPECT_TRUE(w.Dispatch({{"operation","band"},{"live",true},{"voltage_V",0.}}).value("ok",false));Finish(w);};band();
    for(int view:{5,22}){Panel panel(&w,view);Frame(panel,1100);Frame(panel,1100);}
    std::map<ImGuiID,std::set<std::string>> primaryLabels;
    for(int i=0;i<GImPlot->Plots.GetBufSize();++i){auto* plot=GImPlot->Plots.GetByIndex(i);for(int j=0;j<plot->Items.GetLegendCount();++j)primaryLabels[plot->ID].insert(plot->Items.GetLegendLabel(j));}
    auto next=CreateRef<ProjectDraft>(*w.Current().draft);next->project.temperature_K=301;AddDraftDefect(*next,0,false);ASSERT_TRUE(w.Exec(Cmd::EditDocument::Make(next)).value("ok",false));band();
    for(int view:{5,22}){Panel panel(&w,view);Frame(panel,1100);Frame(panel,1100);if(view==5)EXPECT_EQ(w.plotSession.morphFrame,ImGui::GetFrameCount());}
    int blue=0,red=0,references=0,ghosts=0;
    for(int i=0;i<GImPlot->Plots.GetBufSize();++i){auto* plot=GImPlot->Plots.GetByIndex(i);for(int j=0;j<plot->Items.GetLegendCount();++j){
        const std::string label=plot->Items.GetLegendLabel(j);const auto colour=plot->Items.GetLegendItem(j)->Color;const auto alpha=(colour>>IM_COL32_A_SHIFT)&255u;
        EXPECT_TRUE(primaryLabels[plot->ID].contains(label))<<label;
        EXPECT_EQ(alpha,255u);
        if(label=="Reference (40%)"){++references;}
        else if(label=="Ec_eV" || label=="n"){EXPECT_EQ(colour,ImGui::ColorConvertFloat4ToU32(XColour("Ec_eV")));++blue;}
        else if(label=="Ev_eV" || label=="p"){EXPECT_EQ(colour,ImGui::ColorConvertFloat4ToU32(XColour("Ev_eV")));++red;}
    }for(int j=0;j<plot->Items.ItemPool.GetBufSize();++j)if(((plot->Items.ItemPool.GetByIndex(j)->Color>>IM_COL32_A_SHIFT)&255u)==128u)++ghosts;}EXPECT_EQ(blue,2);EXPECT_EQ(red,2);EXPECT_EQ(references,0);EXPECT_GE(ghosts,7);
}

TEST_F(PolishUi,InactiveDeviceWithRetainedPreviewKeepsItsComparisonCurve) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));w.autoRecalculate=w.autoRecalculateBand=false;w.lightResponse=true;
    const auto first=w.Current().id;ASSERT_TRUE(w.Dispatch({{"operation","device_add"}}).value("ok",false));
    for(const auto& d:w.project.devices){auto iv=CreateRef<IvResult>();for(int i=0;i<2;++i){IvPoint p;p.voltage_V=.1*i;p.J_A_m2=1+i;p.valid=true;iv->points.push_back(p);}d->result.adopt(iv);w.project.compare_set.insert(d->id);}
    auto& inactive=w.Device(first);ASSERT_NE(first,w.Current().id);inactive.previewV={0,.1};inactive.previewJ={2,3};Panel panel(&w,10);Frame(panel,1100);Frame(panel,1100);
    int curves=0;for(int i=0;i<GImPlot->Plots.GetBufSize();++i){auto* plot=GImPlot->Plots.GetByIndex(i);for(int j=0;j<plot->Items.GetLegendCount();++j)if(plot->Items.GetLegendItem(j)->Color==ImGui::ColorConvertFloat4ToU32(SingleShotColour))++curves;}
    EXPECT_EQ(curves,2);
}


TEST_F(PolishUi,ContactSweepReportsCarrierDataAndSettlesAfterRelease) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);w.autoRecalculate=false;w.autoRecalculateBand=true;
    auto draft=CreateRef<ProjectDraft>(*w.Current().draft);draft->project.left_contact.flat_band=draft->project.right_contact.flat_band=false;draft->project.left_contact.phi_m_eV=4.3;draft->project.right_contact.phi_m_eV=4.7;w.Current().SetDraft(draft);
    Panel panel(&w,5);
    for(double phi:{4.3,4.4,4.7,5.,5.5,6.,2.4,4.7}) {
        auto next=CreateRef<ProjectDraft>(*w.Current().draft);next->project.left_contact.phi_m_eV=phi;
        ASSERT_TRUE(w.Exec(Cmd::EditDocument::Make(next,"carrier-sweep")).value("ok",false));
        ASSERT_TRUE(w.Exec(Cmd::RecalculateLive::Make(ActionKind::Band)).value("ok",false));Finish(w);
        for(int f=0;f<30;++f)Frame(panel,1100);
        const auto& band=*w.Current().Band();ASSERT_FALSE(band.points.empty());const auto& p=band.points.front();double maximum=0;
        for(const auto* values:{&p.n_m3,&p.p_m3})for(double value:values->get())if(std::isfinite(value))maximum=std::max(maximum,value*1e-6);
        const auto& runtime=w.plotSession.runtime["Carriers"];
        std::cout<<"carrier phi="<<phi<<" status="<<p.status<<" valid="<<p.valid<<" max_cm3="<<maximum<<" n0_cm3="<<p.n_m3.get().front()*1e-6<<" n1_cm3="<<p.n_m3.get()[1]*1e-6<<" nmid_cm3="<<p.n_m3.get()[p.n_m3.size()/2]*1e-6<<" range="<<runtime.axes[ImAxis_Y1].current.min<<","<<runtime.axes[ImAxis_Y1].current.max<<" hold="<<w.plotSession.holdFit<<"\n";
        EXPECT_FALSE(w.plotSession.holdFit);EXPECT_EQ(runtime.axes[ImAxis_Y1].current,runtime.axes[ImAxis_Y1].target);if(phi==4.7)EXPECT_LT(runtime.axes[ImAxis_Y1].current.max,1e25);
    }
}

TEST_F(PolishUi,ReferenceOnlySheetChannelKeepsAxisAndLegend) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));w.lightResponse=true;w.autoRecalculate=w.autoRecalculateBand=false;w.plotSession.settings.grFollow=false;
    auto draft=CreateRef<ProjectDraft>(*DraftFromDocument(ReadProject((ExamplesDirectory()/"08-pn-illumination.yaml").string())));draft->project.mesh.points_per_layer=11;draft->project.voltage={0,.02,.01};AddDraftDefect(*draft,0,true);w.Current().SetDraft(draft);
    const auto solve=[&]{EXPECT_TRUE(w.Exec(Cmd::RecalculateLive::Make(ActionKind::Band)).value("ok",false));Finish(w);};
    const auto positiveSheet=[](const IvPoint& p){if(p.details)for(const auto& c:p.details->generation_recombination.channels)if(c.valid)for(double value:c.R_sheet_m2_s.get())if(std::isfinite(value) && value>0)return true;return false;};
    solve();ASSERT_FALSE(w.Current().Band()->points.empty());ASSERT_TRUE(positiveSheet(w.Current().Band()->points.front()));
    Panel panel(&w,22);Frame(panel,1100);Frame(panel,1100);ImPlotPlot* plot=nullptr;
    for(int i=0;i<GImPlot->Plots.GetBufSize();++i){auto* candidate=GImPlot->Plots.GetByIndex(i);if(candidate->HasTitle() && std::string(candidate->GetTitle())=="G(x), R(x)")plot=candidate;}
    ASSERT_NE(plot,nullptr);ASSERT_TRUE(plot->Axes[ImAxis_Y2].Enabled);std::map<std::string,ImU32> before;
    for(int i=0;i<plot->Items.GetLegendCount();++i)before[plot->Items.GetLegendLabel(i)]=plot->Items.GetLegendItem(i)->Color;
    auto next=CreateRef<ProjectDraft>(*w.Current().draft);next->project.interface_defects.clear();ASSERT_TRUE(w.Exec(Cmd::EditDocument::Make(next)).value("ok",false));solve();
    ASSERT_FALSE(w.Current().Band()->points.empty());EXPECT_FALSE(positiveSheet(w.Current().Band()->points.front()));ASSERT_NE(w.Current().ChangePoint(),nullptr);EXPECT_TRUE(positiveSheet(*w.Current().ChangePoint()));
    Frame(panel,1100);Frame(panel,1100);EXPECT_TRUE(plot->Axes[ImAxis_Y2].Enabled);std::map<std::string,ImU32> after;
    for(int i=0;i<plot->Items.GetLegendCount();++i)after[plot->Items.GetLegendLabel(i)]=plot->Items.GetLegendItem(i)->Color;EXPECT_EQ(after,before);
    EXPECT_TRUE(w.plotSession.runtime["G(x), R(x)"].hasData);
    const RecombinationChannel* sheet=nullptr;
    for(const auto& c:w.Current().ChangePoint()->details->generation_recombination.channels)if(c.valid && !c.R_sheet_m2_s.empty() && std::isfinite(c.integrated_current_A_m2) && c.integrated_current_A_m2!=0){sheet=&c;break;}
    ASSERT_NE(sheet,nullptr);const auto name=sheet->mechanism+" / "+sheet->id;
    w.plotSession.settings.grTab=1;Panel budget(&w,22);Frame(budget,1100);Frame(budget,1100);ImPlotPlot* bars=nullptr;
    for(int i=0;i<GImPlot->Plots.GetBufSize();++i){auto* candidate=GImPlot->Plots.GetByIndex(i);if(candidate->HasTitle() && std::string(candidate->GetTitle())=="Integrated loss breakdown")bars=candidate;}
    ASSERT_NE(bars,nullptr);ImGuiID sheetId=0;
    for(int i=0;i<bars->Items.GetLegendCount();++i)if(name==bars->Items.GetLegendLabel(i)){const auto* item=bars->Items.GetLegendItem(i);sheetId=item->ID;EXPECT_EQ(item->Color,ImGui::ColorConvertFloat4ToU32(XColour(sheet->mechanism)));}
    ASSERT_NE(sheetId,0u);
    for(int i=0;i<bars->Items.ItemPool.GetBufSize();++i){auto* item=bars->Items.ItemPool.GetByIndex(i);item->Show=item->ID==sheetId;}
    for(int i=0;i<30;++i)Frame(budget,1100);
    const double lo=std::min(0.,sheet->integrated_current_A_m2),hi=std::max(0.,sheet->integrated_current_A_m2),margin=(hi-lo)*w.plotSession.settings.margin*.01,tolerance=std::abs(sheet->integrated_current_A_m2)*1e-8+1e-20;
    EXPECT_NEAR(bars->Axes[ImAxis_Y1].Range.Min,lo-margin,tolerance);EXPECT_NEAR(bars->Axes[ImAxis_Y1].Range.Max,hi+margin,tolerance);
}

TEST_F(PolishUi,LegacyBatchAxesRenderWhileSolverIsBusy) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);
    auto batch=CreateRef<BatchDraft>(*w.Current().batch);
    batch->axes.resize(8,batch->axes.front());w.Current().batch=batch;
    ASSERT_TRUE(w.Exec(Cmd::Run::Make()).value("ok",false));
    ASSERT_TRUE(w.Busy());Panel panel(&w,16);
    EXPECT_NO_THROW(Frame(panel,1100));Finish(w);
    EXPECT_NO_THROW(Frame(panel,1100));
}
TEST_F(PolishUi,FlatBandToggleSchedulesLiveWithoutDebounceOrHistory) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);w.autoRecalculateBand=true;
    auto draft=CreateRef<ProjectDraft>(*w.Current().draft);
    draft->project.left_contact.flat_band=!draft->project.left_contact.flat_band.value_or(false);
    ASSERT_TRUE(w.Exec(Cmd::EditDocument::Make(draft)).value("ok",false));
    w.OnUpdate(0);EXPECT_TRUE(w.Pending());Finish(w);
    EXPECT_EQ(w.Current().bandRevision,w.Current().revision);
    EXPECT_TRUE(w.Current().history.empty());
}
TEST_F(PolishUi,PlotStackResizesBothOrientationsAndPersists) {
    PlotSettings settings;bool dirty=false;ImGuiID splitId=0;
    const auto frame=[&]{
        ImGui::NewFrame();ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize({800,700});ImGui::Begin("Stack test");
        splitId=ImHashStr("split",0,ImHashData("\0\0\0\0",sizeof(int),ImHashStr("stack",0,ImGui::GetCurrentWindow()->ID)));
        {PlotStack stack(settings,"stack",2,dirty);ImGui::TextUnformatted("First");stack.Next();ImGui::TextUnformatted("Second");}
        ImGui::End();ImGui::Render();EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);
    };
    auto& io=ImGui::GetIO();
    for(bool horizontal:{false,true}) {
        settings.stacks["stack"].horizontal=horizontal;frame();frame();bool found=false;
        for(float coordinate=50;coordinate<700;coordinate+=3) {
            io.AddMousePosEvent(horizontal?coordinate:100,horizontal?100:coordinate);frame();frame();
            if(GImGui->HoveredId==splitId){found=true;break;}
        }
        ASSERT_TRUE(found);const auto before=settings.stacks["stack"].weights;
        const auto position=io.MousePos;io.AddMousePosEvent(5,5);frame();io.AddMousePosEvent(position.x,position.y);io.AddMouseButtonEvent(0,true);frame();EXPECT_EQ(before,settings.stacks["stack"].weights);io.AddMousePosEvent(io.MousePos.x+(horizontal?25:0),io.MousePos.y+(horizontal?0:25));frame();io.AddMouseButtonEvent(0,false);frame();
        EXPECT_NE(before,settings.stacks["stack"].weights);EXPECT_TRUE(dirty);
        PlotSettings restored;restored.Read(settings.Write());EXPECT_EQ(restored.stacks,settings.stacks);
    }
    settings.stacks["stack"].weights={1e38f,1e38f};frame();
    for(float weight:settings.stacks["stack"].weights)EXPECT_TRUE(std::isfinite(weight));
}
TEST_F(PolishUi,DefaultControlsFitContentAndPlotIsSquare) {
    PlotSettings settings;bool dirty=false;ImVec2 controls,plot;float textHeight=0;
    const auto frame=[&] {
        ImGui::NewFrame();ImGui::SetNextWindowSize({500,900});ImGui::Begin("Square defaults");
        {PlotStack stack(settings,"square",1,dirty,.5f,true);
         ImGui::TextUnformatted("Controls");textHeight=ImGui::GetTextLineHeight();controls=ImGui::GetWindowSize();
         stack.Next();plot=ImGui::GetContentRegionAvail();}
        ImGui::End();ImGui::Render();
    };
    frame();frame();frame();
    EXPECT_LE(controls.y,textHeight+2*ImGui::GetStyle().WindowPadding.y+1);
    EXPECT_NEAR(plot.x,plot.y,2);
    settings.stacks["square"].controlsHeight=160;
    settings.stacks["square"].square=false;frame();
    EXPECT_NEAR(controls.y,160,1);EXPECT_GT(plot.y,plot.x);
    PlotSettings restored;restored.Read(settings.Write());EXPECT_EQ(restored.stacks,settings.stacks);
}
TEST_F(PolishUi,StructureContextAddsToTheClickedDeviceAndUndoes) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);const auto first=w.Current().id;
    ASSERT_TRUE(w.Exec(Cmd::DuplicateDevice::With()).value("ok",false));const auto second=w.Current().id;
    ASSERT_NE(first,second);w.SelectDevice(first);Panel panel(&w,0);Frame(panel,1100);
    auto* window=ImGui::FindWindowByName("Polish UI");const auto devices=ImHashStr("##devices",0,ImHashStr("##project",0,window->ID));
    const auto device=[&](const std::string& id){return ImHashStr("##device",0,ImHashStr(id.c_str(),0,devices));};
    window->StateStorage.SetInt(device(first),0);window->StateStorage.SetInt(device(second),1);Frame(panel,1100);
    const auto structure=ImHashStr("##layers",0,device(second));auto& io=ImGui::GetIO();bool found=false;
    for(float y=150;y<700;y+=3){io.AddMousePosEvent(170,y);Frame(panel,1100);Frame(panel,1100);if(GImGui->HoveredId==structure){found=true;break;}}
    ASSERT_TRUE(found);io.AddMouseButtonEvent(1,true);Frame(panel,1100);io.AddMouseButtonEvent(1,false);Frame(panel,1100);Frame(panel,1100);
    ASSERT_EQ(w.Current().id,second);ASSERT_FALSE(GImGui->OpenPopupStack.empty());
    const auto* popup=GImGui->OpenPopupStack.back().Window;ASSERT_NE(popup,nullptr);const auto add=ImHashStr("Add layer",0,popup->ID);
    found=false;
    for(float y=popup->Pos.y;y<popup->Pos.y+popup->Size.y;y+=2){io.AddMousePosEvent(popup->Pos.x+60,y);Frame(panel,1100);Frame(panel,1100);if(GImGui->HoveredId==add){found=true;break;}}
    ASSERT_TRUE(found);const auto before=w.Current().draft->layers.size();const auto other=w.Device(first).draft->layers.size();
    io.AddMouseButtonEvent(0,true);Frame(panel,1100);io.AddMouseButtonEvent(0,false);Frame(panel,1100);Finish(w);
    EXPECT_EQ(w.Current().draft->layers.size(),before+1);EXPECT_EQ(w.Device(first).draft->layers.size(),other);
    ASSERT_TRUE(w.Exec(Cmd::Undo::With()).value("ok",false));EXPECT_EQ(w.Current().draft->layers.size(),before);
}
TEST_F(PolishUi,ContactsKeepShortControlsOnOneRowInNarrowDock) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);Panel panel(&w,2);
    Frame(panel,275);Frame(panel,275);
    const auto* window=ImGui::FindWindowByName("Polish UI");
    for(const auto* side:{"left","right"}) {
        ImGuiID seed=0;for(const auto* child:GImGui->Windows)if(child->ParentWindow==window && std::string_view(child->Name).find("controls")!=std::string_view::npos)seed=child->ID;ASSERT_NE(seed,0u);
        const auto id=ImHashStr("Contact work function",0,ImHashStr(side,0,seed));
        const auto* table=GImGui->Tables.GetByKey(id);ASSERT_NE(table,nullptr);
        EXPECT_LE(table->OuterRect.GetHeight(),2*ImGui::GetFrameHeightWithSpacing());
    }
}

TEST_F(PolishUi,ControlsDividerDragsAndPersists) {
    PlotSettings settings;bool dirty=false;ImVec2 divider;
    const auto frame=[&] {
        ImGui::NewFrame();ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize({900,800});ImGui::Begin("Controls stack");
        {PlotStack stack(settings,"controls-test",2,dirty,.5f,true);ImGui::TextUnformatted("Controls");
         stack.Next();divider=ImGui::GetCurrentWindow()->Pos;ImGui::TextUnformatted("Plot A");stack.Next();ImGui::TextUnformatted("Plot B");}
        ImGui::End();ImGui::Render();EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);
    };
    frame();frame();const float before=settings.stacks["controls-test"].controlsHeight;
    // First plot child starts immediately below the eight-pixel divider.
    auto& io=ImGui::GetIO();io.AddMousePosEvent(divider.x+100,divider.y-8);frame();frame();
    io.AddMouseButtonEvent(0,true);frame();io.AddMousePosEvent(io.MousePos.x,io.MousePos.y+40);frame();io.AddMouseButtonEvent(0,false);frame();
    EXPECT_GT(settings.stacks["controls-test"].controlsHeight,before);EXPECT_TRUE(dirty);
    PlotSettings restored;restored.Read(settings.Write());EXPECT_EQ(restored.stacks,settings.stacks);
}
TEST_F(PolishUi,RecalculateAndNewShotKeepStoredSelection) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);w.autoRecalculate=w.autoRecalculateBand=false;
    ASSERT_TRUE(w.Exec(Cmd::SingleShot::Make()).value("ok",false));Finish(w);
    const auto run=w.Current().selectedRun;ASSERT_FALSE(run.empty());w.project.ui["results_action"]="iv";
    w.Current().selectedAttempt=1;w.Current().selectedMember=0;
    ASSERT_TRUE(w.Exec(Cmd::RecalculateLive::Make(ActionKind::Iv)).value("ok",false));
    EXPECT_EQ(w.Current().selectedRun,run);Finish(w);EXPECT_EQ(w.Current().selectedRun,run);
    ASSERT_TRUE(w.Exec(Cmd::SingleShot::Make()).value("ok",false));Finish(w);
    EXPECT_EQ(w.Current().selectedRun,run);EXPECT_EQ(w.Current().selectedAttempt,1);EXPECT_EQ(w.Current().selectedMember,0);EXPECT_EQ(w.project.ui.at("results_action"),"iv");
    ASSERT_TRUE(w.Exec(Cmd::CaptureLive::Make(ActionKind::Iv)).value("ok",false));EXPECT_EQ(w.Current().selectedRun,run);EXPECT_EQ(w.Current().selectedAttempt,1);
}

TEST_F(PolishUi,PureLiveBandRevisionKeepsTreeLayoutAndState) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));Small(w);w.autoRecalculate=w.autoRecalculateBand=false;Panel tree(&w,0);
    Frame(tree,1100);Frame(tree,1100);const auto* window=ImGui::FindWindowByName("Polish UI");
    const auto height=window->ContentSize.y;const auto nodes=window->StateStorage.Data.Size;const auto draft=w.Current().draft;
    ASSERT_TRUE(w.Exec(Cmd::RecalculateLive::Make(ActionKind::Band)).value("ok",false));Frame(tree,1100);
    EXPECT_EQ(window->ContentSize.y,height);EXPECT_EQ(window->StateStorage.Data.Size,nodes);
    Finish(w);Frame(tree,1100);EXPECT_EQ(window->ContentSize.y,height);EXPECT_EQ(window->StateStorage.Data.Size,nodes);EXPECT_EQ(w.Current().draft,draft);
}
TEST(PlotStackSites,EveryOwnerPlotUsesSharedStack) {
    const auto source=std::filesystem::path(__FILE__).parent_path().parent_path()/"src";
    const auto read=[](const auto& file){std::ifstream input(file);return std::string(std::istreambuf_iterator<char>(input),{});};
    const auto panel=read(source/"Panel.cpp");const auto library=read(source/"Library"/"LibraryUi.cpp");ASSERT_FALSE(panel.empty());ASSERT_FALSE(library.empty());
    for(const char* site:{"Contacts/","Illumination/","Absorption/","DefectPreview/","Results/","DltsControls/","DLTS controls/","DLCP/","Compare/","Recorder/","ResultsBrowser/","BatchPlots/","GenerationRecombination/"})EXPECT_NE(panel.find(site),std::string::npos)<<site;
    EXPECT_NE(library.find("PlotStack stack"),std::string::npos);
    for(const char* title:{"Contact work functions","Light I-V","QE history","Absorption preview","Nt(E) and occupancy","DLTS protocol preview","DLCP density","DLCP capacitance fit","I-V compare","Recorder vs parameter","Stored Actions","Stored scalars","Stored profiles","Batch I-V running","Batch I-V overlay","G(x), R(x)","Integrated loss breakdown"}) {
        const auto plot=panel.find(std::string("BeginSavedPlot(*w,\"")+title+"\"");ASSERT_NE(plot,std::string::npos)<<title;
        const auto method=panel.rfind("Panel::",plot);const auto block=panel.substr(method==std::string::npos?0:method,plot-(method==std::string::npos?0:method));
        EXPECT_NE(block.find("stack.Next()"),std::string::npos)<<title;
    }
}

TEST_F(PolishUi,ControlsWithoutPlotUseAvailableHeight) {
    PlotSettings settings;bool dirty=false;
    ImGui::NewFrame();ImGui::SetNextWindowSize({900,800});ImGui::Begin("Controls only");
    {PlotStack stack(settings,"empty-recorder",0,dirty,.5f,true);EXPECT_GT(ImGui::GetCurrentWindow()->Size.y,600);ImGui::TextUnformatted("Full configuration");}
    ImGui::End();ImGui::Render();EXPECT_FALSE(dirty);
}

#include "ToolWindows.hpp"
#include "sst/plotlab/host/PlotClipboard.hpp"
namespace {
std::filesystem::path PlotEvidencePath() {
    const auto* root=std::getenv("SST_PLOT_EXPORT_TEST_RUN");
    const auto path=(root?std::filesystem::path(root):std::filesystem::temp_directory_path())/"scapslab-plots";
    std::filesystem::create_directories(path);return path;
}
}

#include "sst/plotlab/host/PlotTransferUi.hpp"
#include "sst/plotlab/host/EditablePlotWindow.hpp"
#include "Core/Presentation/Panels/WindowWorkspace.hpp"
TEST(PlotClipboard,IndependentViewsKeepTransferRequestsShared) {
    PlotSession shared,own;shared.activePlot="Band";shared.activePlotPanel=42;shared.transferPanel=42;shared.transferTargets.insert("Band");shared.plotOwners["Band"]={42,7};own.settings.margin=20;
    shared.SwapView(own);EXPECT_EQ(shared.settings.margin,20);EXPECT_EQ(shared.activePlot,"Band");EXPECT_EQ(shared.activePlotPanel,42u);EXPECT_EQ(shared.transferPanel,42u);EXPECT_TRUE(shared.transferTargets.contains("Band"));EXPECT_EQ(shared.plotOwners.at("Band").panel,42u);
    shared.SwapView(own);EXPECT_NE(shared.settings.margin,20);EXPECT_TRUE(shared.transferTargets.contains("Band"));
}
TEST(PlotClipboard,DialogRestoresLastUsedDefaultsAndNamedThemesWithNoShortcutConflicts) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));auto keys=CreateRef<KeymapResolver>();PanelRegistry panels;auto workspace=CreateRef<WindowWorkspace>(panels);ASSERT_TRUE(workspace->Bind(w.commands,keys));
    PlotClipboard::Settings last;last.widthMm=810;last.dpi=144;last.transparent=true;last.format="svg";
    PlotClipboard::Settings defaults;defaults.widthMm=900;
    Json stored={{"last_used",PlotClipboard::WriteSettings(last)},{"default",PlotClipboard::WriteSettings(defaults)},{"presets",{{"Paper",PlotClipboard::WriteSettings(defaults)}}}};
    const auto path=(PlotEvidencePath()/"copy-settings.json");{std::ofstream file(path);file<<stored;}
    Json loaded;{std::ifstream file(path);file>>loaded;}
    PlotTransferUi ui(*w.jobs,*w.commands,loaded,{});ui.Register(*keys);
    Json empty;{PlotTransferUi firstRun(*w.jobs,*w.commands,empty,{});EXPECT_TRUE(empty.is_object());EXPECT_EQ(firstRun.CurrentSettings().format,"png");}
    EXPECT_EQ(ui.CurrentSettings().widthMm,810);EXPECT_EQ(ui.CurrentSettings().format,"svg");EXPECT_TRUE(ui.CurrentSettings().transparent);
    ui.LoadTheme("<Default>");EXPECT_EQ(ui.CurrentSettings().widthMm,900);
    ui.LoadTheme("<Last used>");EXPECT_EQ(ui.CurrentSettings().dpi,144);
    ui.LoadTheme("Paper");EXPECT_EQ(ui.CurrentSettings().widthMm,900);
    ContextManager contexts;EXPECT_TRUE(keys->GetConflicts().empty());
    EXPECT_EQ(keys->Resolve(*ParseKeyChord("Ctrl+J"),contexts)->commandId,CommandID{"plot.copy_page"});
    EXPECT_EQ(keys->Resolve(*ParseKeyChord("Ctrl+Alt+J"),contexts)->commandId,CommandID{"plot.copy_image"});
    EXPECT_EQ(keys->Resolve(*ParseKeyChord("Ctrl+Shift+J"),contexts)->commandId,CommandID{"window.zone.bottom"});
}
TEST(PlotClipboard,SettingsAndSnapshotRoundTrip) {
    using namespace SST::PlotClipboard;
    Settings settings;settings.transparent=true;settings.widthMm=830;settings.quality=82;
    const auto restored=ReadSettings(WriteSettings(settings));EXPECT_EQ(restored.widthMm,830);EXPECT_EQ(restored.quality,82);EXPECT_TRUE(restored.transparent);
    Snapshot snapshot;snapshot.ranges={0,1,0,1};snapshot.spec.x.label="Voltage [V]";
    auto& line=snapshot.series.emplace_back();line.label="Device <A>";line.kind=sst::ui::plot::SeriesKind::Line;line.x={0,1};line.y={.2,.8};
    const auto copy=Decode(Encode(snapshot));EXPECT_EQ(copy->series[0].y,line.y);EXPECT_EQ(copy->spec.x.label,snapshot.spec.x.label);
    settings.format="svg";const auto svgOnly=Render(snapshot,settings,RenderPurpose::File);EXPECT_FALSE(svgOnly.svg.empty());EXPECT_TRUE(svgOnly.png.empty());EXPECT_TRUE(svgOnly.emf.empty());EXPECT_TRUE(svgOnly.dibV5.empty());
    line.y[0]=std::numeric_limits<double>::quiet_NaN();EXPECT_TRUE(std::isnan(Decode(Encode(snapshot))->series[0].y[0]));
    auto bad=Encode(snapshot);bad["capture"]["series_axes"]={{99,3}};EXPECT_THROW(Decode(bad),std::invalid_argument);
    bad=Encode(snapshot);bad["series"][0]["label"]=std::string("bad")+char(0);EXPECT_THROW(Decode(bad),std::invalid_argument);
    bad=Encode(snapshot);bad["series"][0]["x"]={{"not-an-array",1}};EXPECT_THROW(Decode(bad),std::invalid_argument);
    settings.dpi=0;EXPECT_THROW(Validate(settings),std::invalid_argument);
}
TEST(PlotPalette,SharedCommandKeepsValidationAndProjectUndo) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));
    w.plotSession.settings.palettes["Band"]={{0,0,1,1}};
    const auto before=w.plotSession.settings.palettes;
    CommandContext context;context.Set("args",PaletteRequest{"*",{{1,0,0,1}}});
    ASSERT_TRUE(w.commands->Execute(CommandID{"scapslab.palette.apply"},std::move(context)));
    EXPECT_EQ(w.plotSession.settings.palettes.size(),1u);EXPECT_TRUE(w.preferProjectUndo);
    ASSERT_TRUE(w.projectUndo.Undo());EXPECT_EQ(w.plotSession.settings.palettes,before);
    ASSERT_TRUE(w.projectUndo.Redo());EXPECT_TRUE(w.plotSession.settings.palettes.contains("*"));
    const auto after=w.plotSession.settings.palettes;
    CommandContext invalid;invalid.Set("args",PaletteRequest{"*",{{NAN,0,0,1}}});
    EXPECT_FALSE(w.commands->Execute(CommandID{"scapslab.palette.apply"},std::move(invalid)));
    EXPECT_EQ(w.plotSession.settings.palettes,after);
}
TEST_F(PolishUi,CopyCapturesScreenGeometrySecondaryAxesAndBarsAndReopensEditable) {
    PlotSession session;session.activePlot="Geometry";
    const double x[]={0,1,2},y[]={1,2,1},secondary[]={10,30,20};
    for(int frame=0;frame<2;++frame){if(frame==1){session.transferTargets.insert("Geometry");session.transferCapturing=true;}
        ImGui::NewFrame();ImGui::SetNextWindowSize({900,700});ImGui::Begin("Geometry source");
        if(BeginSavedPlot(session,"Geometry",{-1,-1})){ImPlot::SetupAxes("Voltage [V]","Energy [eV]");ImPlot::SetupAxis(ImAxis_Y2,"Current [A]",ImPlotAxisFlags_Opposite);SetupSavedPlot(session,"Geometry");
            DrawPlotLine("Band",x,y,0);CaptureDashedPlotLine("Band",x,y,3);ImPlot::SetAxes(ImAxis_X1,ImAxis_Y2);ImPlotSpec style;style.Marker=ImPlotMarker_Square;style.LineWeight=3;style.MarkerFillColor={0,0,1,1};DrawPlotLine("Current",x,secondary,3,style);ImPlot::SetAxes(ImAxis_X1,ImAxis_Y1);DrawPlotBars("Bars",x,y,3,.2);EndSavedPlot(session,"Geometry");}
        ImGui::End();ImGui::Render();}
    ASSERT_TRUE(session.transferSnapshots.contains("Geometry"));const auto snapshot=session.transferSnapshots.at("Geometry");
    ASSERT_EQ(snapshot->series.size(),2u);EXPECT_EQ(snapshot->series[1].style.marker,sst::ui::plot::Marker::Square);EXPECT_EQ(snapshot->series[1].style.markerFill,(PlotColour{0,0,1,1}));EXPECT_FLOAT_EQ(snapshot->series[1].style.lineWidthPt,2.25f);EXPECT_TRUE(snapshot->seriesDashed[0]);EXPECT_EQ(snapshot->bars.size(),3u);EXPECT_TRUE(snapshot->axes[ImAxis_Y2].enabled);EXPECT_EQ(snapshot->seriesAxes[1][1],ImAxis_Y2);EXPECT_GT(snapshot->plotRect[2],snapshot->plotRect[0]);
    const auto restored=PlotClipboard::Decode(PlotClipboard::Encode(*snapshot));EXPECT_EQ(restored->bars.size(),3u);EXPECT_EQ(restored->axes[ImAxis_Y2].label,"Current [A]");
    EditablePlotWindow editable(restored);bool active=false;editable.onActivated=[&]{active=true;};
    ImGui::NewFrame();ImGui::SetNextWindowSize({900,700});ImGui::Begin("Reopened snapshot");editable.Render();ImGui::End();ImGui::Render();
    const auto result=editable.Capture();EXPECT_EQ(result->series.size(),2u);EXPECT_EQ(result->bars.size(),3u);
    PlotClipboard::Settings options;options.dpi=96;const auto image=PlotClipboard::Render(*snapshot,options);EXPECT_FALSE(image.emf.empty());EXPECT_NE(image.svg.find("Current [A]"),std::string::npos);
    const auto folder=PlotEvidencePath();
    PlotClipboard::Save(image,folder/"geometry.png","png");PlotClipboard::Save(image,folder/"geometry.svg","svg");
    EXPECT_EQ(PlotClipboard::FromFile(folder/"geometry.png")->bars.size(),3u);EXPECT_EQ(PlotClipboard::FromFile(folder/"geometry.svg")->seriesAxes[1][1],ImAxis_Y2);
    EXPECT_EQ(GImGui->DebugDrawIdConflictsId,0u);
}
TEST_F(PolishUi,ImportedHiddenSeriesHaveUniqueIdsAndLabelsAreNotTruncated) {
    auto snapshot=std::make_shared<PlotClipboard::Snapshot>();snapshot->ranges={0,1,0,1};snapshot->spec.x.label=std::string(400,'x');
    for(int i=0;i<2;++i){auto& line=snapshot->series.emplace_back();line.kind=sst::ui::plot::SeriesKind::Line;line.style.legend=false;line.x={0,1};line.y={double(i),1};}
    EditablePlotWindow editable(snapshot);
    for(int i=0;i<2;++i){ImGui::NewFrame();ImGui::SetNextWindowSize({900,700});editable.Render();ImGui::Render();}
    auto& plots=ImPlot::GetCurrentContext()->Plots;ASSERT_EQ(plots.GetBufSize(),1);
    const auto captured=editable.Capture();ASSERT_EQ(captured->series.size(),2u);
    EXPECT_FALSE(captured->series[0].style.legend);EXPECT_FALSE(captured->series[1].style.legend);
    EXPECT_GT(ImGui::GetDrawData()->TotalVtxCount,100);
    EXPECT_EQ(editable.Capture()->spec.x.label,snapshot->spec.x.label);EXPECT_EQ(GImGui->DebugDrawIdConflictsId,0u);
}
TEST(PlotClipboard,WindowsClipboardPublishesAllFormats) {
    using namespace SST::PlotClipboard;
    Snapshot snapshot;snapshot.ranges={0,1,0,1};snapshot.xTicks={{0,"0",true},{1,"1",true}};snapshot.yTicks=snapshot.xTicks;
    auto& line=snapshot.series.emplace_back();line.kind=sst::ui::plot::SeriesKind::Line;line.label="A";line.x={0,1};line.y={0,1};
    Settings settings;settings.asShown=false;settings.widthMm=640*25.4/300;settings.heightMm=480*25.4/300;settings.dpi=300;settings.transparent=true;
    const auto image=Render(snapshot,settings);Copy(image);
    {ClipboardLock lock;
        for(UINT format:{UINT(CF_ENHMETAFILE),SvgFormat(),PngFormat(),UINT(CF_DIB),UINT(CF_DIBV5),PrivateFormat()})EXPECT_TRUE(IsClipboardFormatAvailable(format));
        const auto emf=static_cast<HENHMETAFILE>(GetClipboardData(CF_ENHMETAFILE));EXPECT_GT(GetEnhMetaFileBits(emf,0,nullptr),100u);
        ENHMETAHEADER emfHeader{};ASSERT_NE(GetEnhMetaFileHeader(emf,sizeof(emfHeader),&emfHeader),0u);EXPECT_NEAR(emfHeader.rclFrame.right-emfHeader.rclFrame.left,640.*2540/settings.dpi,3);
        const auto dib=GetClipboardData(CF_DIBV5);const auto* header=static_cast<const BITMAPV5HEADER*>(GlobalLock(dib));ASSERT_NE(header,nullptr);EXPECT_EQ(header->bV5Width,640);EXPECT_EQ(header->bV5Height,-480);GlobalUnlock(dib);
        const auto png=GetClipboardData(PngFormat());const auto* data=static_cast<const BYTE*>(GlobalLock(png));ASSERT_NE(data,nullptr);EXPECT_EQ(std::memcmp(data,"\x89PNG",4),0);GlobalUnlock(png);
    }
    const auto copy=Read();ASSERT_TRUE(copy);EXPECT_EQ(copy->series[0].y,line.y);EXPECT_NE(image.svg.find("<metadata"),std::string::npos);
    const auto pngCopy=FromImage(image.png);ASSERT_TRUE(pngCopy);EXPECT_EQ(pngCopy->series[0].x,line.x);
    const auto svgCopy=FromImage({reinterpret_cast<const unsigned char*>(image.svg.data()),image.svg.size()});ASSERT_TRUE(svgCopy);EXPECT_EQ(svgCopy->series[0].x,line.x);
    auto damaged=image.png;const auto it=std::search(damaged.begin(),damaged.end(),"SST plot","SST plot"+8);ASSERT_NE(it,damaged.end());*it='X';EXPECT_FALSE(FromImage(damaged));
    IStream* stream=nullptr;ASSERT_TRUE(SUCCEEDED(CreateStreamOnHGlobal(nullptr,TRUE,&stream)));ULONG written=0;ASSERT_TRUE(SUCCEEDED(stream->Write(image.png.data(),ULONG(image.png.size()),&written)));LARGE_INTEGER zero{};stream->Seek(zero,STREAM_SEEK_SET,nullptr);
    {Gdiplus::Bitmap decoded(stream);ASSERT_EQ(decoded.GetLastStatus(),Gdiplus::Ok);EXPECT_EQ(decoded.GetWidth(),640u);EXPECT_EQ(decoded.GetHeight(),480u);Gdiplus::Color corner;ASSERT_EQ(decoded.GetPixel(0,0,&corner),Gdiplus::Ok);EXPECT_EQ(corner.GetAlpha(),0);}stream->Release();
}
TEST(PlotClipboard,TransferCommandsUseJobsAndOfficePackagesContainThreePictures) {
    Threading::SetMainThread();PlotRaster::Start();
    struct ResetRaster {~ResetRaster(){PlotRaster::Stop();PlotRaster::Start();}} resetRaster;
    PythonInterpreter python;ASSERT_TRUE(python.Start());
    (void)ResolvePlotFont("DejaVu Sans","");
    Workflow w(CreateRef<JobSystem>(nullptr,1));
    auto snapshot=std::make_shared<PlotClipboard::Snapshot>();snapshot->ranges={0,1,0,1};
    auto& line=snapshot->series.emplace_back();line.kind=sst::ui::plot::SeriesKind::Line;line.label="Device";line.x={0,1};line.y={0,1};line.style.color={0,.3f,.8f,1};
    for(const auto& extension:{"pptx","docx"})for(bool emf:{false,true}) {
        auto job=CreateRef<PlotOfficeJob>();job->settings.asShown=false;job->settings.widthMm=640*25.4/96;job->settings.heightMm=480*25.4/96;job->settings.dpi=96;
        job->emf=emf;job->plots={{"Band",snapshot},{"IV",snapshot},{"QE",snapshot}};
        job->path=PlotEvidencePath()/(std::string("office-")+(emf?"emf.":"png.")+extension);
        std::filesystem::remove(job->path);auto id=CreateRef<JobId>(0);CommandContext c;c.Set("plot.transfer.job",Ref<IJob>(job));c.Set("plot.transfer.id",id);
        ASSERT_TRUE(w.commands->Execute(CommandID{"plot.transfer.submit"},std::move(c)));ASSERT_NE(*id,0u);
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(60);
        while(std::chrono::steady_clock::now()<deadline){PlotRaster::Pump();const auto status=w.jobs->TryGetStatus(*id);if(status && (*status==JobStatus::Completed || *status==JobStatus::Failed))break;std::this_thread::sleep_for(std::chrono::milliseconds(5));}
        const auto status=w.jobs->GetJob(*id);ASSERT_EQ(status->status,JobStatus::Completed)<<status->errorMessage;
#if DS_PYTHON_CAPI_AVAILABLE
        namespace nb=nanobind;nb::gil_scoped_acquire gil;nb::dict vars;vars["path"]=job->path.string();
        vars["svg"]=PlotClipboard::Render(*snapshot,job->settings).svg;
        nb::exec(R"PY(
import xml.etree.ElementTree as ET
root = ET.fromstring(svg)
assert root.tag.endswith('svg')
assert any(child.tag.endswith('metadata') for child in root)
from pathlib import Path
if Path(path).suffix == '.pptx':
    from pptx import Presentation
    deck = Presentation(path)
    assert len(deck.slides) == 3
    assert sum(sum(s.shape_type == 13 for s in slide.shapes) for slide in deck.slides) == 3
else:
    from docx import Document
    doc = Document(path)
    assert len(doc.inline_shapes) == 3
    assert len([p for p in doc.paragraphs if p.style.name == 'Caption']) == 3
)PY",vars);
#endif
    }
}
TEST(PlotClipboard,FileAndClipboardImportUseTheSameTypedCommandJob) {
    using namespace SST::PlotClipboard;
    Snapshot source;source.graph=73;source.ranges={0,1,0,1};auto& series=source.series.emplace_back();series.kind=sst::ui::plot::SeriesKind::Line;series.label="Import";series.x={0,1};series.y={.3,.7};
    Settings options;options.asShown=false;options.widthMm=320*25.4/96;options.heightMm=240*25.4/96;options.dpi=96;const auto image=Render(source,options);Copy(image);
    const auto path=(PlotEvidencePath()/"import-job.png");Save(image,path,"png");
    Workflow w(CreateRef<JobSystem>(nullptr,1));
    for(bool clipboard:{false,true}){auto job=CreateRef<PlotImportJob>();job->path=path;job->clipboard=clipboard;auto id=CreateRef<JobId>(0);CommandContext context;context.Set("plot.transfer.job",Ref<IJob>(job));context.Set("plot.transfer.id",id);ASSERT_TRUE(w.commands->Execute(CommandID{"plot.transfer.submit"},std::move(context)));
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);while(std::chrono::steady_clock::now()<deadline){const auto status=w.jobs->TryGetStatus(*id);if(status && (*status==JobStatus::Completed || *status==JobStatus::Failed))break;std::this_thread::sleep_for(std::chrono::milliseconds(5));}
        const auto status=w.jobs->GetJob(*id);ASSERT_EQ(status->status,JobStatus::Completed)<<status->errorMessage;ASSERT_TRUE(job->snapshot);EXPECT_EQ(job->snapshot->graph,73u);EXPECT_EQ(job->snapshot->series[0].y,series.y);
    }
}
#include "Core/Presentation/Panels/WindowWorkspace.hpp"
TEST_F(PolishUi,ConsoleFocusSelectsAnAlreadyCreatedInactiveDockTab) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));
    PanelRegistry registry;auto workspace=CreateRef<WindowWorkspace>(registry);
    auto commands=CreateRef<CommandRegistry>();ASSERT_TRUE(workspace->Bind(commands,{}));
    auto console=CreateRef<ToolWindow>(w,2);auto other=CreateRef<ToolWindow>(w,1);
    const auto id=registry.AddExisting(console);registry.AddExisting(other);
    ImGui::GetIO().ConfigFlags|=ImGuiConfigFlags_DockingEnable;
    const auto frame=[&]{ImGui::NewFrame();const auto dock=ImGui::DockSpaceOverViewport();
        for(auto& entry:registry.Entries())entry.panel->Render();workspace->RenderOverlays();ImGui::Render();return dock;};
    console->FocusInput();const auto dock=frame();frame();
    for(auto tool:{console,other}){WindowRequest request{WindowAction::Dock,tool->GetId()};request.dockId=dock;ASSERT_TRUE(workspace->Execute(request));}
    frame();frame();ASSERT_TRUE(workspace->Execute({WindowAction::Activate,other->GetId()}));frame();frame();
    console->FocusInput();frame();frame();frame();
    EXPECT_EQ(workspace->Capture().active,id);
    auto* gui=ImGui::FindWindowByName(console->ImGuiName().c_str());ASSERT_NE(gui,nullptr);
    EXPECT_EQ(gui->DockNode->TabBar->SelectedTabId,gui->TabId);
}
TEST_F(PolishUi,CollapseRequestClosesEveryDescendantAndExpandReopensThem) {
    std::array<ImGuiID,3> ids{};
    const auto draw=[&](std::optional<bool> request){
        ImGui::NewFrame();ImGui::Begin("Tree request");
        auto tree=[&](auto&& self,int depth)->void {
            const auto name="node"+std::to_string(depth);ids[depth]=ImGui::GetID(name.c_str());
            if(TreeNodeWithRequest(name.c_str(),ImGuiTreeNodeFlags_DefaultOpen,request)){
                if(depth<2)self(self,depth+1);ImGui::TreePop();
            }
        };tree(tree,0);ImGui::End();ImGui::Render();
    };
    draw(true);draw(false);
    auto* window=ImGui::FindWindowByName("Tree request");
    for(auto id:ids)EXPECT_EQ(window->StateStorage.GetInt(id,-1),0);
    draw(true);for(auto id:ids)EXPECT_EQ(window->StateStorage.GetInt(id,-1),1);
}
TEST_F(PolishUi,PaletteChangesRenderedSeriesAndPersistsWithoutReplacingExplicitColour) {
    PlotSession session;ImU32 before=0,after=0,explicitColour=0;
    auto draw=[&]{
        ImGui::NewFrame();ImGui::Begin("Palette plot");
        if(BeginSavedPlot(session,"series",{500,300})) {
            const double x[]={0,1},y[]={1,2};DrawPlotLine("default",x,y,2);
            DrawPlotLine("device",x,y,2,{ImPlotProp_LineColor,ImVec4(1,0,0,1)});
            after=ImPlot::GetItem("default")->Color;explicitColour=ImPlot::GetItem("device")->Color;
            EndSavedPlot(session,"series");
        }ImGui::End();ImGui::Render();
    };
    draw();before=after;session.settings.palettes["*"]={{0,1,0,1}};draw();
    EXPECT_NE(before,after);EXPECT_EQ(after,ImGui::ColorConvertFloat4ToU32({0,1,0,1}));
    EXPECT_EQ(explicitColour,ImGui::ColorConvertFloat4ToU32({1,0,0,1}));
    PlotSettings restored;restored.Read(session.settings.Write());EXPECT_EQ(restored.palettes,session.settings.palettes);
}
TEST(Dockz3,ConsoleEvaluatesExpressionsRetainsVariablesAndCapturesErrors) {
    PythonInterpreter python;ASSERT_TRUE(python.Start());
    EXPECT_EQ(EvaluatePythonConsole("1+1"),"2\n");
    EXPECT_EQ(EvaluatePythonConsole("dockz3_value = 7"),"");
    EXPECT_EQ(EvaluatePythonConsole("dockz3_value * 3"),"21\n");
    EXPECT_NE(EvaluatePythonConsole("1/0").find("ZeroDivisionError"),std::string::npos);
    EXPECT_EQ(ToString(*ParseKeyChord("Ctrl+`")),"Ctrl+`");
}
TEST(Dockz3,ActivePlotExportsEveryFormat) {
    PythonInterpreter python;ASSERT_TRUE(python.Start());
    sst::plotlab::GraphSnapshot snapshot;snapshot.ranges={0,1,0,2};
    auto& series=snapshot.series.emplace_back();series.label="test";series.x={0,1};series.y={1,2};series.kind=sst::ui::plot::SeriesKind::Line;series.style.color={0,0,1,1};
    const auto root=std::filesystem::current_path();
    for(const auto* format:{"png","svg","pdf","csv"}) {
        const auto path=root/("export-test."+std::string(format));
        ASSERT_NO_THROW(WriteActivePlot(snapshot,path.string(),format,96));
        ASSERT_TRUE(std::filesystem::exists(path));EXPECT_GT(std::filesystem::file_size(path),0u);
    }
}
