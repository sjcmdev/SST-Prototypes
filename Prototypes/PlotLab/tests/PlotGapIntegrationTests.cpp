#include "PlotLabWorkspace.hpp"
#include "WorksheetPython.hpp"
#include "Core/ScientificRuntime/Python/PythonInterpreter.hpp"
#include <gtest/gtest.h>
#include <imgui_internal.h>
#include <fstream>
#include <sst/plotlab/Extensions.hpp>
#include <sst/plotlab/GraphSnapshot.hpp>
#include <nlohmann/json.hpp>

using namespace SST;
using namespace SST::Prototypes::PlotLab;

TEST(PlotGapIntegration, ImportUsesRegistryJobAndPublicationCommand) {
    auto commands=CreateRef<CommandRegistry>();auto undo=CreateRef<UndoStack>();Document doc(commands,undo,CreateRef<EventBus>());
    std::vector<std::string> succeeded;
    const auto observer=commands->AddObserver([&](const CommandExecutionEvent& event){if(event.state==CommandExecutionState::Succeeded)succeeded.push_back(event.id.value);});
    const auto file=std::filesystem::temp_directory_path()/"plotimpl-c-registry.csv";
    {std::ofstream out(file);out<<"X,Y\n1,2\n";}
    ImportRequest request;request.paths={file};request.recipe.mapping={{"X","X","",pl::Role::X},{"Y","Y","",pl::Role::Y}};
    const auto job=doc.ImportCommand(std::move(request));EXPECT_GT(job,0u);auto preview=doc.WaitImport();
    ASSERT_TRUE(preview->items[0].plan->ready());doc.CommitImport(preview);auto result=doc.WaitImport();ASSERT_GT(result->items[0].worksheet,0u);
    EXPECT_EQ(succeeded,(std::vector<std::string>{"plotlab.import","plotlab.import","plotlab.edit"}));EXPECT_EQ(undo->GetUndoDepth(),1u);
    commands->RemoveObserver(observer);std::filesystem::remove(file);
}

TEST(PlotGapIntegration, ImportPanelKeepsNativeImGuiIdsUnique) {
    ImGui::CreateContext();auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize={1400,900};io.DeltaTime=.05f;
    io.BackendFlags|=ImGuiBackendFlags_RendererHasTextures;io.ConfigDebugHighlightIdConflicts=true;
    auto doc=CreateRef<Document>(CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),CreateRef<EventBus>());
    doc->importUi.open=true;doc->importUi.recipe.mapping={{"X","X","V",pl::Role::X},{"Y","Y","A",pl::Role::Y}};
    doc->importUi.paths={std::filesystem::temp_directory_path()/"one.dat",std::filesystem::temp_directory_path()/"two.dat"};
    auto session=CreateRef<Session>(doc,nullptr,std::filesystem::path{});ImportPanel panel(*session);
    for(int frame=0;frame<3;++frame){ImGui::NewFrame();panel.Render();panel.Render();ImGui::Render();EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);EXPECT_EQ(ImGui::FindWindowByName("Import Measurements")->BeginCount,1);}
    EXPECT_NE(ImGui::FindWindowByName("Import Measurements"),nullptr);EXPECT_FALSE(doc->PollImport());
    const auto file=std::filesystem::temp_directory_path()/"plotimpl-c-wide.csv";
    {std::ofstream out(file);for(int c=0;c<1000;++c)out<<(c?",":"")<<"C"<<c;out<<'\n';for(int c=0;c<1000;++c)out<<(c?",":"")<<1;out<<'\n';}
    panel.Open({file});
    for(int frame=0;frame<8;++frame){ImGui::NewFrame();panel.Render();ImGui::Render();}
    const auto preview=doc->WaitImport();ASSERT_TRUE(preview);ASSERT_EQ(preview->items[0].plan->parsedPreview.columns.size(),1000u);
    for(int frame=0;frame<3;++frame){ImGui::NewFrame();panel.Render();ImGui::Render();EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);}
    EXPECT_EQ(doc->project->objects().size(),1u);std::filesystem::remove(file);
    ImGui::DestroyContext();
}

TEST(PlotGapIntegration, HistogramFileAndSnapshotRoundTrip) {
    pl::Project project;pl::Table table;table.names={"X","Y"};table.columns.resize(2);
    table.columns[0].role=pl::Role::X;table.columns[0].values()=std::vector<double>{0,1,2,3};
    table.columns[1].role=pl::Role::Y;table.columns[1].values()=std::vector<double>{0,1,2,3};
    pl::importTable(project,project.root(),"Book",table).apply(project);
    const auto sheet=project.children(project.children(project.root()).front()).front();const auto columns=project.children(sheet);
    const auto graph=project.reserveId(),layer=project.reserveId(),curve=project.reserveId();
    pl::Plot plot;plot.worksheet=sheet;plot.x=columns[0];plot.y=columns[1];plot.kind=pl::plot::SeriesKind::Histogram;
    plot.style.histogramEdges={0,1,3};plot.style.histogramNormalization=pl::plot::HistogramNormalization::Density;
    project.change("Histogram",{{graph,project.root(),"Graph",0,pl::Graph{}},{layer,graph,"Layer",0,pl::Layer{}},{curve,layer,"Histogram",0,plot}}).apply(project);
    const auto loaded=pl::Project::fromJson(project.toJson());
    EXPECT_EQ(std::get<pl::Plot>(loaded.object(curve).data).style,plot.style);
    pl::plot::PlotViewState view;view.viewport=pl::plot::Bounds{0,3,0,1};
    const auto snapshot=pl::snapshotGraph(loaded,graph,view);
    const auto decoded=pl::snapshotFromJson(pl::snapshotJson(*snapshot));
    EXPECT_EQ(decoded.series[0].style.histogramEdges,plot.style.histogramEdges);
    EXPECT_EQ(decoded.series[0].style.histogramNormalization,plot.style.histogramNormalization);
    EXPECT_EQ(decoded.series[0].chart->paths.size(),2u);
    auto encoded=pl::encodeSnapshot(*snapshot);encoded["series"][0]["histogram_normalization"]=4294967296ULL;
    EXPECT_THROW(pl::decodeSnapshot(encoded),std::invalid_argument);
    encoded=pl::encodeSnapshot(*snapshot);encoded["series"][0]["bins"]=4294967306ULL;
    EXPECT_THROW(pl::decodeSnapshot(encoded),std::invalid_argument);
    encoded=pl::encodeSnapshot(*snapshot);encoded["series"][0]["histogram_range_y_units"]={0,1,2};
    EXPECT_THROW(pl::decodeSnapshot(encoded),std::invalid_argument);
}
