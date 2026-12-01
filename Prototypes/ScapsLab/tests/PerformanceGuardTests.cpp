#include "../../../tools/PerformanceGuard.hpp"
#include "Panel.hpp"
#include "PlotUi.hpp"
#include "Commands/Commands.hpp"
#include <scaps_core/boundary_probe.hpp>
#include <imgui_internal.h>
#include <implot.h>
#include <thread>

using namespace SST;
using namespace SST::ScapsLab;
namespace {
void Wait(Workflow& w) {
    const auto deadline=perfguard::Clock::now()+std::chrono::minutes(8);
    while(w.Pending() && perfguard::Clock::now()<deadline){w.OnUpdate(0);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    ASSERT_FALSE(w.Pending());ASSERT_TRUE(w.response.value("ok",false))<<w.response;
}
void Small(Workflow& w) {
    w.lightResponse=true;w.autoRecalculate=false;w.autoRecalculateBand=false;
    auto draft=CreateRef<ProjectDraft>(*DraftFromDocument(ReadProject(SCAPSLAB_PROJECT)));
    draft->project.mesh.points_per_layer=21;
    draft->project.voltage={0.,.01,.01};w.Current().SetDraft(std::move(draft));
}
void Sweep5(Workflow& w) {
    w.lightResponse=true;w.autoRecalculate=false;w.autoRecalculateBand=false;
    const auto path=std::filesystem::path(__FILE__).parent_path()/"fixtures/perfguard-sweep5.scapslab";
    ASSERT_TRUE(w.Dispatch({{"operation","project_load"},{"path",path.string()}}).value("ok",false));Wait(w);
    for(const auto& device:w.project.devices)if(device->name=="light")w.project.active_device=device->id;
}
}
TEST(PerformanceGuard, StaticDataBoundaries) {perfguard::BoundaryCheck(__FILE__);}
TEST(PerformanceGuard, LiveEditFramesAndPlotUpdate) {
    auto* gui=ImGui::CreateContext();auto* plot=ImPlot::CreateContext();
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize={1500,1000};io.DeltaTime=1.f/60;
    io.ConfigDebugHighlightIdConflicts=true;io.Fonts->AddFontDefault();io.Fonts->Build();
    {
        Workflow w(CreateRef<JobSystem>(nullptr,1));w.autoRecalculate=w.autoRecalculateBand=false;
        auto& d=w.Current();d.SetDocument(ReadProject(SCAPSLAB_PROJECT));
        auto result=CreateRef<IvResult>();
        for(int i=0;i<200;++i){IvPoint p;p.voltage_V=i*.005;p.J_A_m2=i*.01+1;p.valid=true;result->points.push_back(p);d.previewV.push_back(p.voltage_V);d.previewJ.push_back(p.J_A_m2+1);}
        d.result.adopt(result);d.changeIv=result;d.needsRecalculate=true;w.dragging=true;
        Panel panel(&w,10);int frame=0;
        perfguard::Frames("ScapsLab.live.frame",[&]{
            if(++frame%6==0)for(auto& y:d.previewJ)y+=.01;
            ImGui::NewFrame();ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize({1450,950});
            ImGui::Begin("Live guard");panel.RenderContent();ImGui::End();ImGui::Render();
            EXPECT_EQ(gui->DebugDrawIdConflictsCount,0);EXPECT_EQ(d.previewJ.size(),200u);
        },5.);
        CurveMorph morph;morph.Update(d.previewV,d.previewJ,0);
        perfguard::Frames("ScapsLab.live.plot_update",[&]{
            for(auto& y:d.previewJ)y+=.01;
            morph.Update(d.previewV,d.previewJ,1./60.,false,true);
            EXPECT_EQ(morph.y.size(),200u);EXPECT_TRUE(std::isfinite(morph.y.back()));
        },1.);
    }
    ImPlot::DestroyContext(plot);ImGui::DestroyContext(gui);
}
TEST(PerformanceGuard, CommandJobTypedConsumerHasNoResultSerialization) {
    Workflow w(CreateRef<JobSystem>(nullptr,2));Small(w);
    scaps_core::boundary_probe::result_adapters=0;
    ASSERT_TRUE(Cmd::Run::With().Execute(w));Wait(w);
    ASSERT_TRUE(w.Current().Iv());ASSERT_FALSE(w.Current().Iv()->points.empty());
    auto spec=BatchDefaults();spec["axes"][0]={{"parameter_id","temperature_K"},{"values",{290.,310.}}};
    ASSERT_TRUE(Cmd::RunBatch::With({{"spec",spec}}).Execute(w));Wait(w);
    ASSERT_TRUE(w.Current().batchResult.typed());ASSERT_EQ(w.Current().batchResult.typed()->rows.size(),2u);
    EXPECT_EQ(scaps_core::boundary_probe::result_adapters,0u);
    (void)w.Current().Iv()->Dump();EXPECT_GT(scaps_core::boundary_probe::result_adapters,0u);
}
TEST(PerformanceGuard, Batch342PanelsFrameBudget_F04_F35) {
    auto* gui=ImGui::CreateContext();auto* plot=ImPlot::CreateContext();
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize={1500,1000};io.DeltaTime=1.f/60;io.ConfigDebugHighlightIdConflicts=true;io.BackendFlags|=ImGuiBackendFlags_RendererHasVtxOffset;
    io.Fonts->AddFontDefault();io.Fonts->Build();
    {
        Workflow w(CreateRef<JobSystem>(nullptr,4));Sweep5(w);
        // Deterministic typed result fixture: real sweep5 spec and 342 retained member curves, without solving during frame timing.
        auto configured=w.Current().BatchSpec();configured["columns"]=RecorderDefaults();
        const auto preview=BatchPreview(*w.Current().draft,configured);
        ASSERT_EQ(preview.at("member_count"),342);
        auto table=CreateRef<BatchResult>();table->native=true;table->body.prim={{"columns",Json::array({{{"id","J_at_0V"},{"quantity","J"},{"unit","A/m^2"}}})},{"spec",preview.at("spec")}};
        for(int i=0;i<342;++i){auto row=CreateRef<scaps_core::BatchRow>();row->id="point_"+std::to_string(i);for(const auto& [path,value]:preview.at("combinations")[i].items())row->parameters[path]=value.get<double>();row->values["J_at_0V"]={double(i),"ok"};for(int v=0;v<200;++v){scaps_core::IVSample point;point.voltage_V=v*.005;point.J_Am2=i*.01+v;point.status=scaps_core::SolverStatus::Converged;row->iv.push_back(point);}table->rows.push_back(row);}
        w.Current().batchResult.adopt(table);
        for(int view:{16,17,18}) {
            Panel panel(&w,view);
            perfguard::Frames(("ScapsLab.view"+std::to_string(view)+".F04.F35").c_str(),[&]{
                ImGui::NewFrame();ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize({1450,950});
                ImGui::Begin("ScapsLab guard");panel.RenderContent();ImGui::End();ImGui::Render();
                EXPECT_EQ(gui->DebugDrawIdConflictsCount,0);
            },view==16?20.:view==17?2.:5.);
        }
        table->runPlan=CreateRef<const RunPlan>();table->projectSnapshot=w.Current().draft;table->recorderDraft=ReadRecorderDraft(RecorderDefaults());table->batchDraft=CreateRef<const BatchDraft>(PrepareBatch(*w.Current().draft,*ReadBatchDraft(configured),*table->recorderDraft).spec);
        for(const auto& row:table->rows) {
            auto iv=CreateRef<IvResult>();iv->has=1u<<31;
            iv->curve=row->iv;for(auto& point:iv->curve)point.current_conservation_error_Am2=0;
            auto member=CreateRef<MemberActions>();member->summary=row;member->results.emplace_back(ActionKind::Iv,std::move(iv));table->actionMembers.push_back(std::move(member));
        }
        w.Current().runs=CreateRef<const RunMap>(RunMap{{"guard-actions",table}});w.Current().selectedRun="guard-actions";
        w.Current().history=Json::array({{{"run_id","guard-actions"},{"kind","batch"},{"label","Batch Actions"},{"pinned",false},{"name",""},{"visible",true},{"explicit",true},{"group_id",""}}});
        Panel browser(&w,18);scaps_core::boundary_probe::result_adapters=0;
        perfguard::Frames("ScapsLab.Actions342.Results",[&]{ImGui::NewFrame();ImGui::SetNextWindowSize({1450,950});ImGui::Begin("Action Results guard");browser.RenderContent();ImGui::End();ImGui::Render();EXPECT_EQ(gui->DebugDrawIdConflictsCount,0);},5.);
        EXPECT_EQ(scaps_core::boundary_probe::result_adapters,0u);EXPECT_FALSE(table->HasView());
    }
    ImPlot::DestroyContext(plot);ImGui::DestroyContext(gui);
}
TEST(PerformanceGuard, Sweep5BatchMemoryPlateau) {
    Workflow w(CreateRef<JobSystem>(nullptr,4));Sweep5(w);w.project.ui["history_retention"]=1;
    perfguard::Plateau("ScapsLab.sweep5",[&]{
        ASSERT_TRUE(Cmd::RunBatch::With().Execute(w));Wait(w);
        ASSERT_TRUE(w.Current().batchResult.typed());ASSERT_EQ(w.Current().batchResult.typed()->rows.size(),342u);
    },32ull*1024*1024);
}
TEST(PerformanceGuard, ActionBatchMemoryPlateau) {
    Workflow w(CreateRef<JobSystem>(nullptr,4));Sweep5(w);
    ASSERT_TRUE(w.Exec(Cmd::SetRunPlan::Make(CreateRef<RunPlan>())).value("ok",false));
    perfguard::Plateau("ScapsLab.actions.sweep5",[&]{
        ASSERT_TRUE(w.Exec(Cmd::RunBatch::With()).value("ok",false));Wait(w);
        ASSERT_EQ(w.Current().batchResult.typed()->actionMembers.size(),342u);
        ASSERT_TRUE(w.Exec(Cmd::ClearHistory::With({{"include_pinned",true}})).value("ok",false));
        w.Current().undo.Clear();w.projectUndo.Clear(); // release deliberate Undo retention before measuring discarded runs
    },32ull*1024*1024);
}
