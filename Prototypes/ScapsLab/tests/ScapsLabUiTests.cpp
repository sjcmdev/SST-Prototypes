#include <sst/plotlab/host/PlotFont.hpp>
#include <gtest/gtest.h>
#include "Panel.hpp"
#include "Core/Presentation/Panels/PanelRegistry.hpp"
#include "Core/Presentation/Panels/WindowWorkspace.hpp"
#include <imgui.h>
#include <imgui_internal.h>
#include <implot.h>
#include <implot_internal.h>
#include <thread>
#include "Core/Platform/ProcessRunner.hpp"
#include <bit>
#include <cstdlib>
#include <scaps_core/api.hpp>
#include <scaps_core/device_project_yaml.hpp>
#include "Core/ScientificRuntime/Python/PythonInterpreter.hpp"
#include "Core/ScientificRuntime/Python/PythonGilScope.hpp"
#include "Core/JobSystem/JobContext.hpp"
using namespace SST;
using namespace SST::ScapsLab;
TEST(ScapsLab,NativeAxesRestoreAfterDomainSetup) {
    ImGui::CreateContext();auto* plot=ImPlot::CreateContext();
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize={1280,900};io.DeltaTime=1.f/60;
    io.ConfigDebugHighlightIdConflicts=true;io.Fonts->AddFontDefault();SST::PlotGeometry::SceneFont(SST::ResolvePlotFontAsset("DejaVu Sans","",400,-1),13); io.Fonts->Build();
    {
        Workflow workflow(CreateRef<JobSystem>(nullptr,1));auto& device=workflow.Current();
        device.document=ReadProject(SCAPSLAB_PROJECT);workflow.project.ui=Json::object();
        device.result={{"points",Json::array({{{"voltage_V",.1},{"J_A_m2",1.},{"valid",true}},{{"voltage_V",.2},{"J_A_m2",2.},{"valid",true}},{{"voltage_V",.3},{"J_A_m2",3.},{"valid",true}}})}};
        workflow.project.compare_set.insert(device.id);
        auto& saved=device.plotViews["10.I-V compare"];saved.saved=true;saved.ranges={.05,.35,.5,3.5};
        saved.xFlags=ImPlotAxisFlags_Invert|ImPlotAxisFlags_NoGridLines;saved.yFlags=ImPlotAxisFlags_NoGridLines;
        saved.xScale=ImPlotScale_Log10;saved.yScale=ImPlotScale_Log10;saved.legendLocation=ImPlotLocation_NorthWest;
        Panel panel(&workflow,10,true);
        for(int frame=0;frame<3;++frame) {
            ImGui::NewFrame();ImGui::SetNextWindowSize({1200,800});ImGui::Begin("Saved native graph");
            panel.RenderContent();ImGui::End();ImGui::Render();
            ASSERT_EQ(plot->Plots.GetBufSize(),1);
            const auto* rendered=plot->Plots.GetByIndex(0);
            EXPECT_TRUE(rendered->Axes[ImAxis_X1].IsInverted());
            EXPECT_TRUE(rendered->Axes[ImAxis_X1].Flags&ImPlotAxisFlags_NoGridLines);
            EXPECT_EQ(rendered->Axes[ImAxis_X1].Scale,ImPlotScale_Log10);
            EXPECT_EQ(rendered->Axes[ImAxis_Y1].Scale,ImPlotScale_Log10);
            EXPECT_NEAR(rendered->Axes[ImAxis_X1].Range.Min,.05,1e-12);
            EXPECT_NEAR(rendered->Axes[ImAxis_X1].Range.Max,.35,1e-12);
            EXPECT_TRUE(saved.xFlags&ImPlotAxisFlags_Invert);
            EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);
        }
    }
    ResetGraphExportUi();ImPlot::DestroyContext(plot);ImGui::DestroyContext();
}
TEST(GraphExportUi,FreshPythonRuntimeExportsWithoutDomainBindings) {
    if(PythonInterpreter::IsRuntimeInitialized() || Py_IsInitialized()) {
        const auto executable=Platform::CurrentExecutablePath();ASSERT_TRUE(executable);
        Platform::ProcessRunOptions options;options.executable=executable.Value();
        options.arguments={"--gtest_filter=GraphExportUi.FreshPythonRuntimeExportsWithoutDomainBindings"};
        options.timeout=std::chrono::minutes(2);
        const auto child=Platform::RunProcess(options);ASSERT_TRUE(child);
        ASSERT_EQ(child->exitCode,0)<<child->standardOutput<<child->standardError;
        return;
    }
    PythonInterpreter python;ASSERT_TRUE(python.Start());
    {
        PythonGilAcquireScope gil;
        EXPECT_EQ(PyMapping_HasKeyString(PyImport_GetModuleDict(),"sst_scapslab"),0);
    }
    auto snapshot=std::make_shared<sst::plotlab::GraphSnapshot>();
    snapshot->widthMm=80;snapshot->heightMm=60;snapshot->ranges={0,4,0,8};
    sst::plotlab::SnapshotSeries series;series.label="Fresh runtime";series.x={1,2,3};series.y={2,4,6};series.style.color={.2f,.4f,.8f,1.f};snapshot->series.push_back(std::move(series));
    JobContext context([](float,float){},[](const std::string&){},[](const std::string&){},[](JobLogLevel,const std::string&){},[]{return false;});
    const auto* artifacts=std::getenv("SST_PLOT_EXPORT_ARTIFACT_DIR");
    for(const char* format:{"png","jpeg"}) {
        PlotExportRequest request;request.snapshot=snapshot;request.format=format;
        request.destination=(artifacts?std::filesystem::path(artifacts):std::filesystem::temp_directory_path())/(std::string("scapslab-fresh.")+format);
        EXPECT_NO_THROW(ExportPlotsJson(context,std::span<const PlotExportRequest>(&request,1)));
        EXPECT_TRUE(std::filesystem::is_regular_file(request.destination));
        if(!artifacts)std::filesystem::remove(request.destination);
    }
}
TEST(GraphExportUi,FirstOpenWorksWithoutAnApplicationOrGraphData) {
    ImGui::CreateContext();ImPlot::CreateContext();ResetGraphExportUi();
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize={1400,1000};io.DeltaTime=1.f/60;
    io.ConfigDebugHighlightIdConflicts=true;io.Fonts->AddFontDefault();SST::PlotGeometry::SceneFont(SST::ResolvePlotFontAsset("DejaVu Sans","",400,-1),13); io.Fonts->Build();
    auto commands=CreateRef<CommandRegistry>();auto jobs=CreateRef<JobSystem>(nullptr,1);
    sst::ui::plot::ExportOptions settings;int stores=0;
    GraphExportSource source;source.name="Empty graph";source.settings=[&]{return settings;};
    source.store=[&](const auto& value){sst::ui::plot::ValidateExportOptions(value);++stores;};
    source.snapshot=[](auto)->std::shared_ptr<const sst::plotlab::GraphSnapshot>{throw std::invalid_argument("Graph has no finite data");};
    for(auto format:sst::ui::plot::exportFormats) {
        settings.format=format;OpenGraphExport(source);
        for(int frame=0;frame<3;++frame) {
            ImGui::NewFrame();ImGui::Begin("Test host");
            RenderGraphExportDialog(commands,jobs);ImGui::End();ImGui::Render();
        }
    }
    EXPECT_EQ(stores,0);ResetGraphExportUi();
    ImPlot::DestroyContext();ImGui::DestroyContext();
}
TEST(ScapsLab,ProjectTitleAndTabHaveNoConflictingIds) {
    ImGui::CreateContext();ImPlot::CreateContext();
    auto &io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize=ImVec2(1280,800);
    io.ConfigFlags|=ImGuiConfigFlags_DockingEnable;io.ConfigDebugHighlightIdConflicts=true;
    io.Fonts->AddFontDefault();SST::PlotGeometry::SceneFont(SST::ResolvePlotFontAsset("DejaVu Sans","",400,-1),13); io.Fonts->Build();
    Workflow w(CreateRef<JobSystem>(nullptr,1));w.Current().document=ReadProject(SCAPSLAB_PROJECT);
    PanelRegistry registry;auto panel=CreateRef<Panel>(&w,0);registry.AddExisting(panel,5);
    auto workspace=CreateRef<WindowWorkspace>(registry);auto commands=CreateRef<CommandRegistry>();
    ASSERT_TRUE(workspace->Bind(commands,{}));workspace->InstallSettingsHandler();
    int hoveredSamples=0;
    auto frame=[&] {
        io.DeltaTime=1.f/60;ImGui::NewFrame();
        ImGui::DockSpaceOverViewport(ImGui::GetMainViewport()->ID);
        panel->Render();workspace->RenderOverlays();ImGui::Render();
        if(GImGui->HoveredId) ++hoveredSamples;
        EXPECT_LE(GImGui->HoveredIdPreviousFrameItemCount,1)<<"Hovered ID "<<GImGui->HoveredIdPreviousFrame<<" at "<<io.MousePos.x<<","<<io.MousePos.y;
    };
    frame();frame();
    // Cover both the custom floating title and the amended dock tab, including Close.
    for(bool docked:{false,true}) {
        if(docked) {auto state=panel->GetState();state.dockId=ImGui::GetMainViewport()->ID;panel->ApplyState(state);frame();frame();}
        auto *window=ImGui::FindWindowByName(panel->ImGuiName().c_str());
        const auto title=docked?window->DC.DockTabItemRect:window->TitleBarRect();
        const float right=docked?window->DockNode->Rect().Max.x:title.Max.x;
        for(float x=title.Min.x+2;x<right;x+=6) {
            io.AddMousePosEvent(x,title.GetCenter().y);frame();frame();frame();
        }
    }
    EXPECT_GT(hoveredSamples,5)<<"The regression must exercise actual hovered title/tab controls";
    workspace->RemoveSettingsHandler();ImPlot::DestroyContext();ImGui::DestroyContext();
}

TEST(ScapsLab,OWN1210_50SavedProjectBindsLiveWindowSessionAndConvertedSourceUnbinds) {
    Workflow w(CreateRef<JobSystem>(nullptr,1));w.Current().document=ReadProject(SCAPSLAB_PROJECT);
    PanelRegistry panels;auto windows=CreateRef<WindowWorkspace>(panels);w.windows=windows;
    const auto run=[&](const Json& request) {
        const auto started=w.Dispatch(request);if(!started.at("ok").get<bool>()) return started;
        while(w.Busy()) {w.OnUpdate(0);std::this_thread::sleep_for(std::chrono::milliseconds(1));} return w.response;
    };
    const auto path=std::filesystem::temp_directory_path()/"own1210-50-scapslab.scapslab";
    ASSERT_TRUE(run({{"operation","project_save"},{"path",path.string()}}).at("ok").get<bool>());
    EXPECT_EQ(windows->BoundProjectSession(),path);
    ASSERT_TRUE(run({{"operation","project_load"},{"path",path.string()}}).at("ok").get<bool>());
    EXPECT_EQ(windows->BoundProjectSession(),path);
    ASSERT_TRUE(run({{"operation","project_load"},{"path",SCAPSLAB_PROJECT}}).at("ok").get<bool>());
    if(std::filesystem::path(SCAPSLAB_PROJECT).extension()!=".scapslab")
        EXPECT_TRUE(windows->BoundProjectSession().empty())<<"A converted source has no project file of its own";
    auto sidecar=path;sidecar+=L".windows.json";std::filesystem::remove(sidecar);std::filesystem::remove(path);
}
TEST(ScapsLab,UiAddsDefectAndMatchesYamlBitwise) {
    ImGui::CreateContext();ImPlot::CreateContext();
    auto &io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize=ImVec2(1200,1000);io.ConfigDebugHighlightIdConflicts=true;
    io.Fonts->AddFontDefault();SST::PlotGeometry::SceneFont(SST::ResolvePlotFontAsset("DejaVu Sans","",400,-1),13); io.Fonts->Build();
    Workflow w(CreateRef<JobSystem>(nullptr,1));w.Current().document=ReadProject(SCAPSLAB_PROJECT);
    w.Current().document["layers"][0]["defects"]=Json::array();w.Current().document["voltage"]={{"start_V",0.0},{"stop_V",0.05},{"step_V",0.05}};
    Panel panel(&w,11);bool found=false;ImVec2 button;
    auto frame=[&] {
        io.DeltaTime=1.f/60;ImGui::NewFrame();ImGui::SetNextWindowPos(ImVec2(0,0));ImGui::SetNextWindowSize(ImVec2(600,950));
        ImGui::Begin("UI parity");panel.RenderContent();ImGui::End();ImGui::Render();
        EXPECT_LE(GImGui->HoveredIdPreviousFrameItemCount,1);
    };
    frame();frame();const auto id=ImGui::FindWindowByName("UI parity")->GetID("Add defect");
    for(float y=30;y<190 && !found;y+=4) {
        io.AddMousePosEvent(35,y);frame();frame();
        if(GImGui->HoveredId==id) {button=ImVec2(35,y);found=true;}
    }
    EXPECT_TRUE(found);
    if(found) {io.AddMousePosEvent(button.x,button.y);io.AddMouseButtonEvent(0,true);frame();io.AddMouseButtonEvent(0,false);frame();}
    while(w.Busy()) {w.OnUpdate(0);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    EXPECT_EQ(w.Current().document["layers"][0]["defects"].size(),1u);
    const auto path=std::filesystem::temp_directory_path()/"scapslab-ui-defect.yaml";WriteProject(w.Current().document,path.string());
    Workflow yaml(CreateRef<JobSystem>(nullptr,1));yaml.Current().document=ReadProject(path.string());
    EXPECT_TRUE(w.Dispatch({{"operation","run"}}).at("ok").get<bool>());EXPECT_TRUE(yaml.Dispatch({{"operation","run"}}).at("ok").get<bool>());
    while(w.Busy() || yaml.Busy()) {w.OnUpdate(0);yaml.OnUpdate(0);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    EXPECT_EQ(w.Current().result.at("points"),yaml.Current().result.at("points"));EXPECT_EQ(w.Current().result.at("mesh_x_m"),yaml.Current().result.at("mesh_x_m"));
    for(std::size_t i=0;i<w.Current().result.at("points").size();++i) {
        const auto &a=w.Current().result.at("points")[i],&b=yaml.Current().result.at("points")[i];
        if(a.at("J_A_m2").is_number()) EXPECT_EQ(std::bit_cast<std::uint64_t>(a.at("J_A_m2").get<double>()),std::bit_cast<std::uint64_t>(b.at("J_A_m2").get<double>()));
        for(const auto *key:{"Ec_eV","Ev_eV","n_m3","p_m3"}) for(std::size_t j=0;j<a.at(key).size();++j)
            EXPECT_EQ(std::bit_cast<std::uint64_t>(a.at(key)[j].get<double>()),std::bit_cast<std::uint64_t>(b.at(key)[j].get<double>()));
    }
    const auto project=scaps_core::load_device_project_yaml(path);const auto device=scaps_core::make_device_from_project(project);
    const auto pc=scaps_core::physical_constants(project.constants_mode);auto volts=scaps_core::make_voltage_list(project.voltage);for(auto &v:volts)v=-v;
    const auto mesh=scaps_core::prepare_mesh(device,project.mesh,volts,{project.temperature_K},project.solver,pc);
    const auto native=scaps_core::solve_iv(device,mesh,volts,project.temperature_K,project.solver,pc);
    for(std::size_t i=0;i<native.size();++i) {
        ASSERT_EQ(native[i].status,scaps_core::SolverStatus::Converged);
        const double current=native[i].state.Jn_Am2.front()+native[i].state.Jp_Am2.front();
        EXPECT_EQ(std::bit_cast<std::uint64_t>(w.Current().result.at("points")[i].at("J_A_m2").get<double>()),std::bit_cast<std::uint64_t>(current));
    }
    std::filesystem::remove(path);ImPlot::DestroyContext();ImGui::DestroyContext();
}

TEST(ScapsLab,AllEditorControlsHaveUniqueIdsAtNarrowWidth) {
    ImGui::CreateContext();ImPlot::CreateContext();auto &io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize=ImVec2(1280,1600);
    io.ConfigDebugHighlightIdConflicts=true;io.Fonts->AddFontDefault();SST::PlotGeometry::SceneFont(SST::ResolvePlotFontAsset("DejaVu Sans","",400,-1),13); io.Fonts->Build();
    Workflow w(CreateRef<JobSystem>(nullptr,1));w.Current().document=ReadProject(SCAPSLAB_PROJECT);
    auto second=w.Current().document["layers"][0];second["scapslab_id"]="test-layer";w.Current().document["layers"].push_back(second);
    w.Current().document["layers"][0]["defects"]=Json::array({NewDefect()});w.Current().document["interface_defects"]=Json::array({NewDefect(true)});
    for(int view:{1,2,3,4,11,12,13,14,15}) {
        Panel panel(&w,view);
        auto frame=[&] {io.DeltaTime=1.f/60;ImGui::NewFrame();ImGui::SetNextWindowPos(ImVec2(0,0));ImGui::SetNextWindowSize(ImVec2(340,1500));ImGui::Begin("Editor IDs");panel.RenderContent();ImGui::End();ImGui::Render();EXPECT_LE(GImGui->HoveredIdPreviousFrameItemCount,1)<<view;};
        frame();frame();for(float y=35;y<900;y+=9) for(float x=160;x<330;x+=36) {io.AddMousePosEvent(x,y);frame();frame();}
    }
    ImPlot::DestroyContext();ImGui::DestroyContext();
}

TEST(ScapsLab,StructureThicknessDragIsUndoable) {
    ImGui::CreateContext();ImPlot::CreateContext();auto &io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize=ImVec2(1200,800);
    io.Fonts->AddFontDefault();SST::PlotGeometry::SceneFont(SST::ResolvePlotFontAsset("DejaVu Sans","",400,-1),13); io.Fonts->Build();Workflow w(CreateRef<JobSystem>(nullptr,1));w.Current().document=ReadProject(SCAPSLAB_PROJECT);
    const auto original=w.Current().document;Panel panel(&w,14);
    auto frame=[&] {io.DeltaTime=1.f/60;ImGui::NewFrame();ImGui::SetNextWindowPos(ImVec2(0,0));ImGui::SetNextWindowSize(ImVec2(1000,700));ImGui::Begin("Structure drag");panel.RenderContent();ImGui::End();ImGui::Render();};
    frame();frame();io.AddMousePosEvent(988,120);frame();frame();io.AddMouseButtonEvent(0,true);frame();
    io.AddMousePosEvent(968,120);frame();io.AddMouseButtonEvent(0,false);frame();
    while(w.Busy()) {w.OnUpdate(0);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    EXPECT_LT(w.Current().document["layers"][0]["thickness_m"].get<double>(),original["layers"][0]["thickness_m"].get<double>());
    EXPECT_TRUE(w.Dispatch({{"operation","undo"}}).at("ok").get<bool>());
    while(w.Busy()) {w.OnUpdate(0);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    EXPECT_EQ(w.Current().document,original);ImPlot::DestroyContext();ImGui::DestroyContext();
}

namespace {
std::size_t sharedReferenceStrokes=0;
bool ObserveReferences(const SST::PlotGeometry::Geometry& geometry,SST::PlotGeometry::ImPlotCanvas&) {
    bool clipped=false;
    for(const auto& primitive:geometry.primitives) {
        if(primitive.kind==SST::PlotGeometry::Kind::Clip)clipped=true;
        if(primitive.kind==SST::PlotGeometry::Kind::ResetClip)clipped=false;
        if(clipped && primitive.kind==SST::PlotGeometry::Kind::Line && primitive.values[0]==primitive.values[2] && primitive.values[1]!=primitive.values[3])++sharedReferenceStrokes;
    }
    return false;
}
}
TEST(ScapsLab,DiscreteLevelsAndBandEdgesUseSharedSceneWithoutExpandingY) {
    ImGui::CreateContext();auto* plot=ImPlot::CreateContext();
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize={1280,900};io.DeltaTime=1.f/60;io.ConfigDebugHighlightIdConflicts=true;
    io.Fonts->AddFontDefault();SST::PlotGeometry::SceneFont(SST::ResolvePlotFontAsset("DejaVu Sans","",400,-1),13);io.Fonts->Build();
    {
        Workflow workflow(CreateRef<JobSystem>(nullptr,1));auto& device=workflow.Current();
        device.document=ReadProject(SCAPSLAB_PROJECT);workflow.project.ui=Json::object();
        device.document["layers"][0]["scapslab_id"]="reference-layer";
        Json preview={{"sheet",false},{"layer_id","reference-layer"},{"id","defect"},{"single",true},
            {"energy_eV",{0.,.5,1.5}},{"density_m3_eV",{0.,0.,0.}},{"level_energy_eV",.4},{"second_level_energy_eV",.9},{"band_edges_eV",{-.1,1.6}}};
        device.bandResult={{"points",Json::array({{{"voltage_V",0.},{"status","Pending"},{"defect_previews",Json::array({preview})}}})}};
        Panel panel(&workflow,11,true);
        const auto previous=SST::PlotGeometry::scenePresenter;
        struct Restore {SST::PlotGeometry::ScenePresenter value;~Restore(){SST::PlotGeometry::scenePresenter=value;}} restore{previous};
        SST::PlotGeometry::scenePresenter=ObserveReferences;
        for(int frame=0;frame<5;++frame) {
            sharedReferenceStrokes=0;
            ImGui::NewFrame();ImGui::SetNextWindowSize({1200,800});ImGui::Begin("Reference scene");panel.RenderContent();ImGui::End();ImGui::Render();
            ASSERT_EQ(plot->Plots.GetBufSize(),1);const auto* native=plot->Plots.GetByIndex(0);
            EXPECT_EQ(sharedReferenceStrokes,4u);EXPECT_EQ(native->Items.GetLegendCount(),3);
            EXPECT_DOUBLE_EQ(native->Axes[ImAxis_Y1].Range.Min,0);EXPECT_DOUBLE_EQ(native->Axes[ImAxis_Y1].Range.Max,1);
            EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);
        }
        const auto layer=workflow.PlotLayer(workflow.project.active_device+"/Nt(E) and occupancy");
        ASSERT_EQ(workflow.plotSettings->children(layer).size(),3u);
        EXPECT_DOUBLE_EQ(plot->Plots.GetByIndex(0)->Axes[ImAxis_X1].Range.Min,-.5);
        EXPECT_DOUBLE_EQ(plot->Plots.GetByIndex(0)->Axes[ImAxis_X1].Range.Max,2.0);
        for(auto id:workflow.plotSettings->children(layer)) {
            auto object=workflow.plotSettings->object(id);auto& series=std::get<sst::plotlab::Plot>(object.data);
            if(series.group=="Ev / Ec"){series.visible=false;workflow.plotSettings->change("Hide band edges",{object}).apply(*workflow.plotSettings);}
        }
        for(int frame=0;frame<2;++frame) {
            sharedReferenceStrokes=0;ImGui::NewFrame();ImGui::SetNextWindowSize({1200,800});ImGui::Begin("Reference scene");panel.RenderContent();ImGui::End();ImGui::Render();
            EXPECT_EQ(sharedReferenceStrokes,2u);EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);
        }
        // The shared Origin preset rounds visible reference bounds outward to nice intervals.
        EXPECT_DOUBLE_EQ(plot->Plots.GetByIndex(0)->Axes[ImAxis_X1].Range.Min,.3);
        EXPECT_DOUBLE_EQ(plot->Plots.GetByIndex(0)->Axes[ImAxis_X1].Range.Max,1.0);
    }
    ResetGraphExportUi();ImPlot::DestroyContext(plot);ImGui::DestroyContext();
}
