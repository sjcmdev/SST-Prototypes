#include "PlotWorkflow.hpp"
#include <sst/plotlab/Tags.hpp>
#include "PlotWorkflowPanel.hpp"
#include "PlotLabWorkspace.hpp"
#include <gtest/gtest.h>
#include <fstream>
#include <atomic>
#include "Core/JobSystem/JobContext.hpp"
#include <thread>
#include <imgui_internal.h>
#include <implot.h>
#include <implot_internal.h>
#include <nlohmann/json.hpp>
using namespace SST;
using namespace SST::Prototypes::PlotLab;
TEST(PlotShouldPersistence, NewSettingsRoundtripAndVersionOneMigration) {
    const auto file=std::filesystem::temp_directory_path()/"plotshould2-migration.plotlab";
    WorkflowState state;auto& r=state.recipe;r.id="shared-peaks";r.worksheet=12;r.xColumn=13;r.yColumn=14;
    auto& s=r.settings;s.operation=pl::ScientificOperation::MultiPeakFit;s.peaks={{"a",pl::PeakShape::Voigt},{"b",pl::PeakShape::SplitGaussian}};s.anchors={{0,1},{10,2}};
    s.parameters=pl::defaultAnalysisParameters(s,"ns","counts");s.parameters[2].shared=true;
    s.degree=7;s.order=6;s.x0=.4;s.drawing.confidence=true;s.drawing.points=512;s.drawing.level=90;s.drawing.extendLeft=2;s.drawing.color={.3f,.6f,.2f,1};r.settingsFraction=.63;r.publishCurves=false;
    s.outputFrom=-2;s.outputTo=15;s.acknowledgeExtrapolation=true;s.targetX={-2,15};r.globalInputs={{"330K",22,23,24,0,s.parameters}};
    state.acceptedRecipes.emplace(80,std::make_shared<const pl::AnalysisRecipe>(r));SaveWorkflowState(file,state);
    auto loaded=LoadWorkflowState(file);EXPECT_EQ(loaded.recipe,r);ASSERT_EQ(loaded.acceptedRecipes.size(),1);EXPECT_EQ(*loaded.acceptedRecipes.at(80),r);
    auto sidecar=file;sidecar+=".analysis.json";nlohmann::json j;{std::ifstream in(sidecar);in>>j;}j["version"]=1;j["accepted_recipes"]=nlohmann::json::array();
    auto& old=j["recipe"];old.erase("global_inputs");auto& settings=old["settings"];settings["operation"]=0;
    for(auto key:{"output_from","output_to","acknowledge_extrapolation","peaks"})settings.erase(key);
    for(auto& p:settings["parameters"])p.erase("shared");{std::ofstream out(sidecar);out<<j;}
    loaded=LoadWorkflowState(file);EXPECT_TRUE(loaded.recipe.globalInputs.empty());EXPECT_FALSE(loaded.recipe.settings.outputFrom);EXPECT_FALSE(loaded.recipe.settings.outputTo);EXPECT_FALSE(loaded.recipe.settings.acknowledgeExtrapolation);EXPECT_TRUE(loaded.recipe.settings.peaks.empty());
    for(const auto& p:loaded.recipe.settings.parameters)EXPECT_FALSE(p.shared);EXPECT_EQ(loaded.recipe.settings.operation,pl::ScientificOperation::LinearFit);
    j["version"]=3;{std::ofstream out(sidecar);out<<j;}EXPECT_THROW(LoadWorkflowState(file),std::invalid_argument);std::filesystem::remove(sidecar);
}

TEST(PlotWorkflow, SharedCommandsAnalysisMapTemplateAndPersistenceMigration) {
    auto bus=CreateRef<EventBus>();auto jobs=CreateRef<JobSystem>(bus,2);
    Document doc(CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),bus,jobs);
    doc.Execute(pl::importTable(*doc.project,doc.project->root(),"Grid",pl::CsvImporter{}.read("X,Y,Z\n0,0,1\n1,0,2\n2,0,3\n0,1,4\n1,1,5\n2,1,6\n")));
    auto book=doc.project->children(doc.project->root()).front();auto sheet=doc.project->children(book).front();auto columns=doc.project->children(sheet);
    auto& workflow=doc.Workflow();pl::MapPlotRequest map;map.worksheet=sheet;map.x=columns[0];map.y=columns[1];map.z=columns[2];map.gridColumns=3;map.spec.contours.levels={2.5,4.5};map.spec.z.scale=plot::AxisScale::Log10;
    const auto before=doc.undo->GetUndoDepth();auto graph=workflow.CreateMap(map);ASSERT_EQ(doc.undo->GetUndoDepth(),before+1);
    auto layer=doc.project->children(graph).front();auto series=doc.project->series(doc.project->children(layer).front());
    EXPECT_EQ(series.data.x,std::get<std::vector<double>>(std::get<pl::Column>(doc.project->object(columns[0]).data).values()).data());
    auto t=std::make_shared<const pl::GraphTemplate>(pl::captureGraphTemplate(*doc.project,graph));pl::BatchPlotPlan plan{t,{{sheet,"Grid copy",{},pl::mapGraphTemplate(*doc.project,sheet,*t)}}};ASSERT_TRUE(plan.valid());
    auto active=doc.activeSheet;workflow.StartBatch(plan,"png",{});auto status=workflow.WaitBatch();EXPECT_EQ(status.graphs.size(),1);EXPECT_TRUE(status.errors.empty());EXPECT_EQ(doc.activeSheet,active);
    workflow.StartBatch(plan,"png",{});workflow.CancelBatch();EXPECT_TRUE(workflow.WaitBatch().graphs.empty());
    pl::AnalysisRecipe r;r.id="fit-grid";r.name="Grid fit";r.worksheet=sheet;r.xColumn=columns[0];r.yColumn=columns[2];r.settings.xTo=2;r.showResiduals=false;r.autoPreview=false;
    // Select the first physical scan line; the full grid's duplicate X values are deliberately rejected.
    auto fit=doc.AddColumn(sheet);doc.SetValues(fit,std::vector<double>{0,1,2,3,4,5});r.xColumn=fit;
    workflow.panel.SetRecipe(r);workflow.panel.open=true;workflow.panel.previewView.viewport=plot::Bounds{0,5,1,6};
    workflow.analysis.Submit(r);ASSERT_EQ(workflow.analysis.Wait().stage,AnalysisStage::PreviewReady);
    const auto& result=*workflow.analysis.Status().preview->items.front().result;EXPECT_NEAR(result.parameters[0],1,1e-12);EXPECT_NEAR(result.parameters[1],1,1e-12);
    workflow.analysis.Accept();ASSERT_EQ(doc.workflowState.acceptedRecipes.size(),1);
    const auto file=std::filesystem::temp_directory_path()/"plotint1-workflow.plotlab";doc.Save(file);
    Document reopened(CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),bus,jobs);reopened.Open(file);EXPECT_EQ(reopened.workflowState.recipe,r);EXPECT_TRUE(reopened.Workflow().panel.open);ASSERT_TRUE(reopened.Workflow().panel.previewView.viewport);EXPECT_EQ(reopened.Workflow().panel.previewView.viewport->maxX,5);ASSERT_EQ(reopened.workflowState.acceptedRecipes.size(),1);EXPECT_EQ(*reopened.workflowState.acceptedRecipes.begin()->second,r);
    auto sidecar=file;sidecar+=".analysis.json";{std::ofstream out(sidecar);out<<"{\"format\":\"sst.plotlab.analysis-editor\",\"version\":99}";}
    const auto original=reopened.project;EXPECT_THROW(reopened.Open(file),std::exception);EXPECT_EQ(reopened.project,original);
    std::filesystem::remove(sidecar);reopened.Open(file);EXPECT_EQ(reopened.workflowState.recipe.worksheet,0);EXPECT_FALSE(reopened.Workflow().panel.open);EXPECT_EQ(reopened.project->children(graph),doc.project->children(graph));
    std::filesystem::remove(file);jobs->Shutdown(true);
}

TEST(PlotWorkflow, CancellableMapPreviewKeepsLastGoodMapAndDoesNotMutateDocument) {
    auto bus=CreateRef<EventBus>();auto jobs=CreateRef<JobSystem>(bus,1);Document doc(CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),bus,jobs);
    doc.Execute(pl::importTable(*doc.project,doc.project->root(),"Grid",pl::CsvImporter{}.read("X,Y,Z\n0,0,1\n1,0,2\n0,1,3\n1,1,4\n")));
    auto sheet=doc.project->children(doc.project->children(doc.project->root()).front()).front();auto c=doc.project->children(sheet);auto& w=doc.Workflow();auto revision=doc.project->revision();
    pl::MapPlotRequest r;r.worksheet=sheet;r.x=c[0];r.y=c[1];r.z=c[2];r.gridColumns=2;w.PreviewMap(r);
    while(w.PollMap().running)std::this_thread::sleep_for(std::chrono::milliseconds(1));ASSERT_TRUE(w.PollMap().project);auto previous=w.PollMap().project;
    r.gridColumns=3;w.PreviewMap(r);while(w.PollMap().running)std::this_thread::sleep_for(std::chrono::milliseconds(1));EXPECT_EQ(w.PollMap().project,previous);EXPECT_FALSE(w.PollMap().message.empty());EXPECT_EQ(doc.project->revision(),revision);jobs->Shutdown(true);
}

TEST(PlotWorkflow, IntegratedPanelsHaveOneWindowAndUniqueIds) {
    ImGui::CreateContext();ImPlot::CreateContext();auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize={1600,1000};io.DeltaTime=.05f;io.BackendFlags|=ImGuiBackendFlags_RendererHasTextures;io.ConfigDebugHighlightIdConflicts=true;
    auto bus=CreateRef<EventBus>();auto jobs=CreateRef<JobSystem>(bus,1);auto doc=CreateRef<Document>(CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),bus,jobs);
    doc->Execute(pl::importTable(*doc->project,doc->project->root(),"Grid",pl::CsvImporter{}.read("X,Y,Z\n0,0,1\n1,0,2\n0,1,3\n1,1,4\n")));
    auto sheet=doc->project->children(doc->project->children(doc->project->root()).front()).front();auto session=CreateRef<Session>(doc,jobs,std::filesystem::path{});PlotWorkflowPanel panel(*session);
    panel.OpenAnalysis(sheet);doc->Workflow().panel.OpenBatch();panel.OpenMap(sheet);panel.OpenTemplates();panel.OpenData(sheet);panel.OpenImage();
    for(int frame=0;frame<5;++frame){ImGui::NewFrame();panel.Render();panel.Render();ImGui::Render();EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);EXPECT_EQ(ImGui::FindWindowByName("Scientific analysis")->BeginCount,1);}
    jobs->Shutdown(true);ImPlot::DestroyContext();ImGui::DestroyContext();
}

TEST(PlotWorkflow, WorksheetErrorChoiceReachesPublicationWithoutChangingAssociation) {
    auto bus=CreateRef<EventBus>();Document doc(CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),bus);
    doc.Execute(pl::importTable(*doc.project,doc.project->root(),"Errors",pl::CsvImporter{}.read("X,Y\n0,1\n1,2\n2,3\n")));
    const auto sheet=doc.project->children(doc.project->children(doc.project->root()).front()).front();const auto columns=doc.project->children(sheet);const auto error=doc.AddColumn(sheet);
    doc.SetValues(error,std::vector<double>{.1,.2,.3});auto object=doc.project->object(error);auto& sigma=std::get<pl::Column>(object.data);sigma.role=pl::Role::YError;sigma.errorOf=columns[1];doc.Execute(doc.project->change("Associate yErr",{std::move(object)}));
    const auto graph=doc.PlotColumns(sheet,{columns[1]},plot::SeriesKind::LineScatter,0,columns[0],error);
    const auto snapshot=PublicationSnapshot(*doc.project,graph);ASSERT_EQ(snapshot->series.size(),1);EXPECT_EQ(snapshot->series[0].yError,(std::vector<double>{.1,.2,.3}));EXPECT_LT(snapshot->ranges.minY,.9);EXPECT_GT(snapshot->ranges.maxY,3.3);
    EXPECT_EQ(std::get<pl::Column>(doc.project->object(error).data).errorOf,columns[1]);
    doc.graphViews[graph].viewport=plot::Bounds{.2,1.5,1.2,2.5};const auto zoomed=doc.SnapshotGraph(graph);EXPECT_EQ(zoomed->ranges.minX,.2);EXPECT_EQ(zoomed->ranges.maxY,2.5);
    doc.graphViews[graph].renderedPlotRect=std::array<double,4>{.1,.2,.8,.9};doc.graphViews[graph].renderedDpi=144;doc.graphViews[graph].renderedLayerRectPx=std::array<double,4>{10,20,300,200};doc.graphViews[graph].axisState.emplace();doc.graphViews[graph].axisState->x.ticks.positions.resize(5000);const auto captured=CapturePublicationView(doc.graphViews[graph]);EXPECT_FALSE(captured.axisState);EXPECT_FALSE(captured.contourGeometry);EXPECT_EQ(captured.viewport->minX,.2);EXPECT_EQ(captured.renderedPlotRect,doc.graphViews[graph].renderedPlotRect);EXPECT_EQ(captured.renderedLayerRectPx,doc.graphViews[graph].renderedLayerRectPx);EXPECT_FLOAT_EQ(captured.renderedDpi,144);
    const auto file=std::filesystem::temp_directory_path()/"plotint1-current-view.plotlab";doc.Save(file);Document reopened(CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),bus);reopened.Open(file);EXPECT_EQ(reopened.SnapshotGraph(graph)->ranges.minX,.2);std::filesystem::remove(file);
}

TEST(PlotWorkflow, AnalysisPreviewRefitsWhenOutputUnitsChange) {
    ImGui::CreateContext();ImPlot::CreateContext();auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize={1600,1200};io.DeltaTime=.05f;io.BackendFlags|=ImGuiBackendFlags_RendererHasTextures;
    auto bus=CreateRef<EventBus>();auto jobs=CreateRef<JobSystem>(bus,1);Document doc(CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),bus,jobs);
    doc.Execute(pl::importTable(*doc.project,doc.project->root(),"Signal",pl::CsvImporter{}.read("X,Y\n0,1\n1,3\n2,5\n")));
    const auto sheet=doc.project->children(doc.project->children(doc.project->root()).front()).front();const auto columns=doc.project->children(sheet);
    for(int i=0;i<2;++i){auto object=doc.project->object(columns[i]);std::get<pl::Column>(object.data).units=i?"A":"s";doc.Execute(doc.project->change("Units",{std::move(object)}));}
    auto& w=doc.Workflow();w.panel.open=true;pl::AnalysisRecipe r;r.id="unit-change";r.worksheet=sheet;r.xColumn=columns[0];r.yColumn=columns[1];r.autoPreview=false;r.showResiduals=false;
    Document untrusted(CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),bus,jobs);untrusted.SaveScript("Untrusted","raise RuntimeError('must not execute')");untrusted.Open(Ref<pl::Project>(untrusted.project->operationSnapshot().release()),{});
    EXPECT_FALSE(untrusted.PythonTrusted());EXPECT_THROW(PythonBinding::LoadUserAnalysisModel(untrusted,"must-not-execute.py",r),pl::AnalysisException);
    auto draw=[&](float height=1100){for(int frame=0;frame<3;++frame){ImGui::NewFrame();ImGui::SetNextWindowSize({800,height},ImGuiCond_Always);w.panel.Draw();ImGui::Render();}};
    r.settings.operation=pl::ScientificOperation::Integrate;
    w.panel.SetRecipe(r);w.analysis.Submit(r);ASSERT_EQ(w.analysis.Wait().stage,AnalysisStage::PreviewReady);w.analysis.Accept();draw();
    r.settings.operation=pl::ScientificOperation::Differentiate;w.panel.SetRecipe(r);w.analysis.Submit(r);ASSERT_EQ(w.analysis.Wait().stage,AnalysisStage::PreviewReady);draw(300);draw();
    EXPECT_EQ(w.analysis.Status().preview->items.front().result->outputUnits,"(A)/(s)");
    ASSERT_TRUE(w.panel.previewView.viewport);EXPECT_GT(w.panel.previewView.viewport->minY,1);EXPECT_LT(w.panel.previewView.viewport->maxY,3);
    jobs->Shutdown(true);ImPlot::DestroyContext();ImGui::DestroyContext();
}
TEST(PlotWorkflow, PeakMarkerDragEditsTypedParametersAndKeepsSourcesAndIds) {
    ImGui::CreateContext();ImPlot::CreateContext();auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize={1600,1000};io.DeltaTime=.05f;io.BackendFlags|=ImGuiBackendFlags_RendererHasTextures;io.ConfigDebugHighlightIdConflicts=true;
    auto bus=CreateRef<EventBus>();auto jobs=CreateRef<JobSystem>(bus,1);Document doc(CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),bus,jobs);
    doc.Execute(pl::importTable(*doc.project,doc.project->root(),"Peak",pl::CsvImporter{}.read("X,Y\n-2,0.1353352832\n-1,0.6065306597\n0,1\n1,0.6065306597\n2,0.1353352832\n")));
    const auto sheet=doc.project->children(doc.project->children(doc.project->root()).front()).front();const auto c=doc.project->children(sheet);const auto revision=doc.project->revision();
    auto& w=doc.Workflow();w.panel.open=true;pl::AnalysisRecipe r;r.id="drag";r.worksheet=sheet;r.xColumn=c[0];r.yColumn=c[1];r.autoPreview=false;r.showResiduals=false;
    r.settings.operation=pl::ScientificOperation::MultiPeakFit;r.settings.peaks={{"p",pl::PeakShape::Gaussian}};r.settings.anchors={{0,0}};
    r.settings.parameters=pl::defaultAnalysisParameters(r.settings,"","");for(auto& p:r.settings.parameters){p.fixed=true;p.start=p.name=="p_center"?0:1;}
    w.panel.SetRecipe(r);w.analysis.Submit(r);ASSERT_EQ(w.analysis.Wait().stage,AnalysisStage::PreviewReady);
    auto frame=[&]{ImGui::NewFrame();ImGui::SetNextWindowPos({20,20},ImGuiCond_Always);w.panel.Draw();ImGui::Render();EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);};
    for(int i=0;i<3;++i)frame();
    ImPlotPlot* plot=nullptr;auto* context=ImPlot::GetCurrentContext();
    for(int i=0;i<context->Plots.GetBufSize();++i){auto* candidate=context->Plots.GetByIndex(i);if(candidate->TitleOffset>=0 && std::string(candidate->GetTitle())=="analysis-preview")plot=candidate;}
    ASSERT_NE(plot,nullptr);const float x=plot->Axes[ImAxis_X1].PlotToPixels(0),y=plot->Axes[ImAxis_Y1].PlotToPixels(1);
    io.AddMousePosEvent(x,y);frame();io.AddMouseButtonEvent(0,true);frame();io.AddMousePosEvent(x+30,y+10);frame();io.AddMouseButtonEvent(0,false);frame();
    const auto& changed=w.panel.Recipe();EXPECT_NE(changed.settings.parameters[1].start,r.settings.parameters[1].start);EXPECT_EQ(changed.settings.peaks,r.settings.peaks);EXPECT_EQ(doc.project->revision(),revision);
    w.analysis.Submit(changed);EXPECT_EQ(w.analysis.Wait().stage,AnalysisStage::PreviewReady);EXPECT_TRUE(w.analysis.Status().exact);
    jobs->Shutdown(true);ImPlot::DestroyContext();ImGui::DestroyContext();
}
TEST(PlotWorkflow, AnalysisPreviewKeepsHeldRangeEasesAfterReleaseAndPreservesManualPan) {
    ImGui::CreateContext();ImPlot::CreateContext();
    struct Cleanup {~Cleanup(){ImPlot::DestroyContext();ImGui::DestroyContext();}} cleanup;
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize={1600,1200};io.DeltaTime=.05f;io.BackendFlags|=ImGuiBackendFlags_RendererHasTextures;
    auto bus=CreateRef<EventBus>();auto jobs=CreateRef<JobSystem>(bus,1);Document doc(CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),bus,jobs);
    doc.Execute(pl::importTable(*doc.project,doc.project->root(),"Signal",pl::CsvImporter{}.read("X,Y\n0,1\n1,3\n2,5\n")));
    const auto sheet=doc.project->children(doc.project->children(doc.project->root()).front()).front();const auto c=doc.project->children(sheet);
    auto& w=doc.Workflow();w.panel.open=true;pl::AnalysisRecipe r;r.id="stable";r.worksheet=sheet;r.xColumn=c[0];r.yColumn=c[1];r.autoPreview=false;r.showResiduals=false;
    r.settings.operation=pl::ScientificOperation::LinearFit;r.settings.parameters=pl::defaultAnalysisParameters(r.settings,"","");
    for(auto& p:r.settings.parameters){p.fixed=true;p.start=10;}
    auto submit=[&]{w.panel.SetRecipe(r);w.analysis.Submit(r);ASSERT_EQ(w.analysis.Wait().stage,AnalysisStage::PreviewReady);};
    auto frame=[&]{ImGui::NewFrame();ImGui::SetNextWindowPos({20,20},ImGuiCond_Always);w.panel.Draw();ImGui::Render();};
    submit();for(int i=0;i<4;++i)frame();ASSERT_TRUE(w.panel.previewView.viewport);const auto initial=*w.panel.previewView.viewport;
    io.AddMousePosEvent(-100,-100);io.AddMouseButtonEvent(0,true);frame();
    for(auto& p:r.settings.parameters)p.start=.1;submit();for(int i=0;i<4;++i)frame();
    EXPECT_EQ(w.panel.previewView.viewport->maxY,initial.maxY);
    io.AddMouseButtonEvent(0,false);frame();EXPECT_LT(w.panel.previewView.viewport->maxY,initial.maxY);
    for(int i=0;i<40;++i)frame();
    ImPlotPlot* plot=nullptr;auto* context=ImPlot::GetCurrentContext();
    for(int i=0;i<context->Plots.GetBufSize();++i){auto* candidate=context->Plots.GetByIndex(i);if(candidate->TitleOffset>=0 && std::string(candidate->GetTitle())=="analysis-preview")plot=candidate;}
    ASSERT_NE(plot,nullptr);const auto point=plot->PlotRect.GetCenter();
    io.AddMousePosEvent(point.x,point.y);frame();io.AddMouseButtonEvent(0,true);frame();io.AddMousePosEvent(point.x+30,point.y+10);frame();io.AddMouseButtonEvent(0,false);frame();
    const auto manual=*w.panel.previewView.viewport;EXPECT_NE(manual.minX,initial.minX);
    for(auto& p:r.settings.parameters)p.start=100;submit();for(int i=0;i<4;++i)frame();
    EXPECT_EQ(*w.panel.previewView.viewport,manual);jobs->Shutdown(true);
}

TEST(PlotWorkflow, BatchPreviewDimensionsStatusCancellationAndStaleSource) {
    auto bus=CreateRef<EventBus>();auto jobs=CreateRef<JobSystem>(bus,1);Document doc(CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),bus,jobs);
    doc.Execute(pl::importTable(*doc.project,doc.project->root(),"Batch",pl::CsvImporter{}.read("X,Y\n0,1\n1,2\n2,3\n")));
    const auto sheet=doc.project->children(doc.project->children(doc.project->root()).front()).front();const auto columns=doc.project->children(sheet);
    const auto graph=doc.PlotColumns(sheet,{columns[1]},plot::SeriesKind::Line,0,columns[0]);auto t=std::make_shared<const pl::GraphTemplate>(pl::captureGraphTemplate(*doc.project,graph));
    pl::BatchPlotPlan plan{t,{{sheet,"First",{},pl::mapGraphTemplate(*doc.project,sheet,*t)},{sheet,"Second",{},pl::mapGraphTemplate(*doc.project,sheet,*t)}}};plan.sizeMm=std::array<double,2>{125,75};
    auto source=doc.project;const auto revision=source->revision(),count=source->objects().size();const auto undo=doc.undo->GetUndoDepth();const auto values=std::get<pl::Column>(source->object(columns[1]).data).values();
    auto preview=PreviewBatchPlot(*source,plan,0);EXPECT_NE(preview.project.get(),source.get());EXPECT_EQ(source->revision(),revision);EXPECT_EQ(source->objects().size(),count);EXPECT_EQ(doc.undo->GetUndoDepth(),undo);
    const auto snapshot=PublicationSnapshot(*preview.project,preview.graph);EXPECT_DOUBLE_EQ(snapshot->widthMm,125);EXPECT_DOUBLE_EQ(snapshot->heightMm,75);
    auto& w=doc.Workflow();w.StartBatch(plan,"svg",{});const auto& first=w.PollBatch();ASSERT_EQ(first.items.size(),2);EXPECT_EQ(first.items[0].stage,BatchItemStage::Completed);EXPECT_EQ(first.items[1].stage,BatchItemStage::Pending);
    w.CancelBatch();const auto& cancelled=w.WaitBatch();EXPECT_EQ(cancelled.items[0].stage,BatchItemStage::Completed);EXPECT_EQ(cancelled.items[1].stage,BatchItemStage::Cancelled);EXPECT_EQ(cancelled.graphs.size(),1);
    EXPECT_EQ(std::get<pl::Column>(source->object(columns[1]).data).values(),values);EXPECT_EQ(doc.undo->GetUndoDepth(),undo+1);
    w.StartBatch(plan,"svg",{});w.PollBatch();doc.SetValues(columns[1],std::vector<double>{1,2,4});const auto& stale=w.WaitBatch();EXPECT_EQ(stale.items[0].stage,BatchItemStage::Completed);EXPECT_EQ(stale.items[1].stage,BatchItemStage::Failed);EXPECT_FALSE(stale.items[1].message.empty());
    plan.sourceProject=source->id();plan.sourceRevision=source->revision();doc.SetValues(columns[1],std::vector<double>{1,2,5});
    EXPECT_THROW(w.StartBatch(plan,"svg",{}),std::invalid_argument);
    jobs->Shutdown(true);
}
TEST(PlotWorkflow, BatchDestinationAppearingAfterPreflightPreservesExistingFileAndCompletedGraphs) {
    auto bus=CreateRef<EventBus>();auto jobs=CreateRef<JobSystem>(bus,1);Document doc(CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),bus,jobs);
    doc.Execute(pl::importTable(*doc.project,doc.project->root(),"Batch",pl::CsvImporter{}.read("X,Y\n0,1\n1,2\n")));
    const auto sheet=doc.project->children(doc.project->children(doc.project->root()).front()).front();const auto columns=doc.project->children(sheet);
    const auto graph=doc.PlotColumns(sheet,{columns[1]},plot::SeriesKind::Line,0,columns[0]);auto t=std::make_shared<const pl::GraphTemplate>(pl::captureGraphTemplate(*doc.project,graph));
    const auto file=std::filesystem::temp_directory_path()/"plbatchui2-late.svg";std::filesystem::remove(file);
    pl::BatchPlotPlan plan{t,{{sheet,"First",{},pl::mapGraphTemplate(*doc.project,sheet,*t)},{sheet,"Second",file,pl::mapGraphTemplate(*doc.project,sheet,*t)}}};auto& w=doc.Workflow();
    {std::ofstream out(file);out<<"owner data";}EXPECT_THROW(w.StartBatch(plan,"svg",{}),std::invalid_argument);std::filesystem::remove(file);
    w.StartBatch(plan,"svg",{});w.PollBatch();{std::ofstream out(file);out<<"owner data";}const auto& status=w.WaitBatch();
    EXPECT_EQ(status.items[0].stage,BatchItemStage::Completed);EXPECT_EQ(status.items[1].stage,BatchItemStage::Failed);EXPECT_EQ(status.graphs.size(),1);
    std::ifstream in(file);std::string value;std::getline(in,value);EXPECT_EQ(value,"owner data");in.close();std::filesystem::remove(file);jobs->Shutdown(true);
}

TEST(PlotWorkflow, QueuedExportRechecksDestinationAndCancellationRetainsCreatedGraph) {
    class BlockWorker final:public IJob {
    public:
        std::atomic<bool> started=false,release=false;
        std::string GetName() const override{return "Hold batch worker";}
        std::string GetType() const override{return "plotlab.test.block";}
        void Execute(JobContext&) override{started=true;while(!release)std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    };
    auto bus=CreateRef<EventBus>();auto jobs=CreateRef<JobSystem>(bus,1);Document doc(CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),bus,jobs);
    doc.Execute(pl::importTable(*doc.project,doc.project->root(),"Batch",pl::CsvImporter{}.read("X,Y\n0,1\n1,2\n")));
    const auto sheet=doc.project->children(doc.project->children(doc.project->root()).front()).front();const auto columns=doc.project->children(sheet);
    const auto graph=doc.PlotColumns(sheet,{columns[1]},plot::SeriesKind::Line,0,columns[0]);const auto file=std::filesystem::temp_directory_path()/"plbatchui2-worker.svg";std::filesystem::remove(file);
    auto hold=CreateRef<BlockWorker>();jobs->Submit(hold);while(!hold->started)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    ExportRequest request;request.graph=doc.SnapshotGraph(graph);request.destination=file;request.format="svg";request.failIfExists=true;
    auto& w=doc.Workflow();auto job=w.Export(request);{std::ofstream out(file);out<<"late owner data";}hold->release=true;try {w.WaitExport(job);FAIL()<<"Late destination must fail";}catch(const std::runtime_error& e){EXPECT_NE(std::string(e.what()).find("Batch destination appeared"),std::string::npos);}
    std::ifstream in(file);std::string value;std::getline(in,value);EXPECT_EQ(value,"late owner data");in.close();std::filesystem::remove(file);
    hold=CreateRef<BlockWorker>();jobs->Submit(hold);while(!hold->started)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    auto t=std::make_shared<const pl::GraphTemplate>(pl::captureGraphTemplate(*doc.project,graph));pl::BatchPlotPlan plan{t,{{sheet,"Cancelled export",file,pl::mapGraphTemplate(*doc.project,sheet,*t)},{sheet,"Unstarted",{},pl::mapGraphTemplate(*doc.project,sheet,*t)}}};
    w.StartBatch(plan,"svg",{});w.PollBatch();w.CancelBatch();hold->release=true;const auto& status=w.WaitBatch();
    EXPECT_EQ(status.graphs.size(),1);EXPECT_EQ(status.items[0].stage,BatchItemStage::Cancelled);EXPECT_EQ(status.items[1].stage,BatchItemStage::Cancelled);EXPECT_FALSE(std::filesystem::exists(file));
    jobs->Shutdown(true);
}

TEST(PlotWorkflow, CapturedBatchPanelRendersLabelsAndDistinctIds) {
    ImGui::CreateContext();ImPlot::CreateContext();auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize={1600,1200};io.DeltaTime=.05f;io.BackendFlags|=ImGuiBackendFlags_RendererHasTextures;io.ConfigDebugHighlightIdConflicts=true;
    auto bus=CreateRef<EventBus>();auto jobs=CreateRef<JobSystem>(bus,1);auto doc=CreateRef<Document>(CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),bus,jobs);
    doc->Execute(pl::importTable(*doc->project,doc->project->root(),"Batch",pl::CsvImporter{}.read("X,Y\n0,1\n1,2\n")));
    const auto sheet=doc->project->children(doc->project->children(doc->project->root()).front()).front();const auto columns=doc->project->children(sheet);
    const auto graph=doc->PlotColumns(sheet,{columns[1]},plot::SeriesKind::Line,0,columns[0]);auto session=CreateRef<Session>(doc,jobs,std::filesystem::path{});session->selected=graph;PlotWorkflowPanel panel(*session);panel.OpenTemplates();
    auto frame=[&]{ImGui::NewFrame();ImGui::SetNextWindowPos({20,20},ImGuiCond_Always);panel.Render();ImGui::Render();EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);};
    frame();frame();auto* window=ImGui::FindWindowByName("Graph templates / batch");ASSERT_NE(window,nullptr);const auto height=window->ContentSize.y;
    const auto origin=window->DC.CursorStartPos;io.AddMousePosEvent(origin.x+30,origin.y+ImGui::GetFrameHeight()*.5f);frame();io.AddMouseButtonEvent(0,true);frame();io.AddMouseButtonEvent(0,false);frame();
    frame();EXPECT_GT(window->ContentSize.y,height+100);EXPECT_EQ(doc->project->children(sheet),columns);
    jobs->Shutdown(true);ImPlot::DestroyContext();ImGui::DestroyContext();
}

namespace {
struct TagBatchFixture {
    Ref<EventBus> bus=CreateRef<EventBus>();
    Ref<JobSystem> jobs=CreateRef<JobSystem>(bus,1);
    Document doc{CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),bus,jobs};
    std::vector<pl::BatchPlotInput> inputs;
    std::shared_ptr<const pl::GraphTemplate> graphTemplate;
    pl::BatchPlotOptions options;
    pl::Id graph=0;
    TagBatchFixture() {
        options.groupTag="Device series";options.orderTag="Sweep temperature";options.exportFiles=false;
        pl::TagEdit definition;definition.target=doc.project->root();definition.definitions={{"","Device series"},{"","Sweep temperature","K"},{"","Acquisition state"}};
        doc.Execute(pl::editTags(*doc.project,std::move(definition)));
        for(int i=0;i<16;++i) {
            pl::Table table;table.names={"Voltage","Current"};table.columns.resize(2);
            table.columns[0].role=pl::Role::X;table.columns[0].units="V";table.columns[0].values()=std::vector<double>{-1,0,1};
            table.columns[1].role=pl::Role::Y;table.columns[1].units="A";table.columns[1].values()=std::vector<double>{-double(i+1),0,double(i+1)};
            const auto before=doc.project->children(doc.project->root());doc.Execute(pl::importTable(*doc.project,doc.project->root(),"Run "+std::to_string(i),table));
            auto books=doc.project->children(doc.project->root());const auto book=*std::find_if(books.begin(),books.end(),[&](auto id){return std::find(before.begin(),before.end(),id)==before.end();});
            const auto sheet=doc.project->children(book).front();inputs.push_back({sheet});
            set(sheet,"Device series",std::string(i<8?"001":"002"));set(sheet,"Sweep temperature",double(370-(i%8)*10),"K");set(sheet,"Acquisition state",std::string(i%2?"light":"dark"));
            if(!graph){const auto cols=doc.project->children(sheet);graph=doc.PlotColumns(sheet,{cols[1]},plot::SeriesKind::Line,0,cols[0]);}
        }
        graphTemplate=std::make_shared<const pl::GraphTemplate>(pl::captureGraphTemplate(*doc.project,graph));
    }
    void set(pl::Id sheet,const std::string& name,pl::MetadataValue value,const std::string& unit="") {
        pl::MetadataField field;field.name=name;field.value=std::move(value);field.units=unit;field.status=pl::MetadataStatus::Confirmed;field.manual=true;
        pl::TagEdit edit;edit.target=sheet;edit.fields={std::move(field)};doc.Execute(pl::editTags(*doc.project,std::move(edit)));
    }
    pl::BatchPlotPlan plan(){return pl::planBatchPlots(*doc.project,graphTemplate,inputs,options);}
    ~TagBatchFixture(){jobs->Shutdown(true);}
};
}
TEST(PlotWorkflow, TagBatchSixteenIVSortPreviewPublishStyleAndUndo) {
    TagBatchFixture f;auto& p=*f.doc.project;auto plan=f.plan();ASSERT_TRUE(plan.valid());ASSERT_EQ(plan.items.size(),2u);
    const auto revision=p.revision(),depth=f.doc.undo->GetUndoDepth(),count=p.objects().size();
    for(const auto& item:plan.items) {ASSERT_EQ(item.members.size(),8u);for(std::size_t i=0;i<8;++i)EXPECT_EQ(pl::tagText(pl::resolveTag(p,item.members[i].worksheet,"Sweep temperature")),std::to_string(300+int(i)*10));}
    const auto preview=PreviewBatchPlot(p,plan,0);EXPECT_EQ(p.revision(),revision);EXPECT_EQ(p.objects().size(),count);EXPECT_EQ(f.doc.undo->GetUndoDepth(),depth);
    const auto layer=preview.project->children(preview.graph).front();const auto curves=preview.project->children(layer);ASSERT_EQ(curves.size(),8u);
    for(std::size_t i=0;i<curves.size();++i){const auto& curve=std::get<pl::Plot>(preview.project->object(curves[i]).data);EXPECT_EQ(curve.worksheet,plan.items[0].members[i].worksheet);EXPECT_EQ(curve.x,p.children(curve.worksheet).front());}
    f.options.groupTag="Sweep temperature";f.options.orderTag="Device series";const auto byTemperature=f.plan();ASSERT_TRUE(byTemperature.valid());EXPECT_EQ(byTemperature.items.size(),8u);for(const auto& item:byTemperature.items)EXPECT_EQ(item.members.size(),2u);
    auto& w=f.doc.Workflow();w.StartBatch(plan,"png",{});const auto status=w.WaitBatch();ASSERT_TRUE(status.errors.empty());ASSERT_EQ(status.graphs.size(),2u);EXPECT_EQ(f.doc.undo->GetUndoDepth(),depth+2);
    auto format=pl::getFormat(p,f.graph);format.layers[0].series[0].lineWidthPt=3.5;f.doc.Execute(pl::pasteFormat(p,format,status.graphs,plot::FormatScope::All));
    EXPECT_EQ(f.doc.undo->GetUndoDepth(),depth+3);for(auto graph:status.graphs)for(auto curve:p.children(p.children(graph).front()))EXPECT_EQ(p.series(curve).style.lineWidthPt,3.5);
    ASSERT_TRUE(f.doc.undo->Undo());ASSERT_TRUE(f.doc.undo->Undo());ASSERT_TRUE(f.doc.undo->Undo());EXPECT_EQ(p.objects().size(),count);
    ASSERT_TRUE(f.doc.undo->Redo());ASSERT_TRUE(f.doc.undo->Redo());ASSERT_TRUE(f.doc.undo->Redo());
}
TEST(PlotWorkflow, TagBatchNeedsInputUnitsConflictNamesRenameReorderAndCancelStale) {
    TagBatchFixture f;auto& p=*f.doc.project;
    for(std::size_t i=0;i<f.inputs.size();++i)f.set(f.inputs[i].worksheet,"Drive",i%2?1000.:1.,i%2?"mV":"V");
    EXPECT_EQ(pl::tagDefinition(p,"Drive"),nullptr);f.options.groupTag="Drive";f.options.orderTag.clear();auto equivalent=f.plan();ASSERT_TRUE(equivalent.valid());ASSERT_EQ(equivalent.items.size(),1u);EXPECT_EQ(equivalent.items.front().members.size(),16u);
    f.set(f.inputs[0].worksheet,"Drive",1.,"A");EXPECT_FALSE(f.plan().valid());f.options.groupTag="Device series";f.options.orderTag="Sweep temperature";
    f.set(f.inputs[0].worksheet,"Sweep temperature",26.85,"degC");auto plan=f.plan();ASSERT_TRUE(plan.valid());EXPECT_EQ(plan.items[0].members.front().worksheet,f.inputs[0].worksheet);
    auto id=pl::tagDefinition(p,"Device series")->id;pl::TagEdit rename;rename.target=p.root();rename.rename={{"Device series","Series renamed"}};f.doc.Execute(pl::editTags(p,std::move(rename)));f.options.groupTag=id;
    auto column=p.children(f.inputs[0].worksheet).back();f.doc.Rename(column,"Renamed current");auto moved=p.object(column),first=p.object(p.children(f.inputs[0].worksheet).front());std::swap(moved.order,first.order);f.doc.Execute(p.change("Reorder current",{moved,first}));
    plan=f.plan();ASSERT_TRUE(plan.valid());ASSERT_EQ(plan.items.size(),2u);
    const auto stale=plan;f.doc.Rename(f.inputs[0].worksheet,"Renamed sheet");EXPECT_THROW(PreviewBatchPlot(p,stale,0),std::invalid_argument);
    EXPECT_THROW(f.doc.Workflow().StartBatch(stale,"png",{}),std::invalid_argument);
    plan=f.plan();auto& w=f.doc.Workflow();w.StartBatch(plan,"png",{});w.PollBatch();w.CancelBatch();auto cancelled=w.WaitBatch();EXPECT_EQ(cancelled.graphs.size(),1u);EXPECT_EQ(cancelled.items[1].stage,BatchItemStage::Cancelled);
    plan=f.plan();w.StartBatch(plan,"png",{});w.PollBatch();f.doc.Rename(f.inputs[0].worksheet,"Changed during batch");auto changed=w.WaitBatch();EXPECT_EQ(changed.graphs.size(),1u);EXPECT_EQ(changed.items[1].stage,BatchItemStage::Failed);
    f.set(f.inputs[0].worksheet,"Sweep temperature",300.,"quux");EXPECT_FALSE(f.plan().valid());f.set(f.inputs[0].worksheet,"Sweep temperature",300.,"K");
    auto object=p.object(f.inputs[0].worksheet);object.tags.erase(std::remove_if(object.tags.begin(),object.tags.end(),[&](const auto& tag){return tag.definition==id || tag.name=="Series renamed";}),object.tags.end());f.doc.Execute(p.change("Missing tag",{object}));
    auto missing=f.plan();EXPECT_FALSE(missing.valid());EXPECT_EQ(missing.items.size(),3u);
    f.set(f.inputs[0].worksheet,"Series renamed",std::string{"001"});object=p.object(f.inputs[0].worksheet);for(auto& tag:object.tags)if(tag.name=="Series renamed")tag.status=pl::MetadataStatus::Conflict;f.doc.Execute(p.change("Conflicting tag",{object}));EXPECT_FALSE(f.plan().valid());
    f.set(f.inputs[0].worksheet,"Series renamed",std::string{"001"});const auto bad=p.children(f.inputs[1].worksheet).back();object=p.object(bad);std::get<pl::Column>(object.data).units="mA";f.doc.Execute(p.change("Units mismatch",{object}));EXPECT_FALSE(f.plan().valid());
    object=p.object(bad);std::get<pl::Column>(object.data).units="A";f.doc.Execute(p.change("Restore units",{object}));
    f.options.exportFiles=true;f.options.outputDirectory=std::filesystem::temp_directory_path();f.options.namePattern="same-name";EXPECT_FALSE(f.plan().valid());
    f.options.exportFiles=false;f.options.groupTag="Acquisition state";f.options.orderTag=id;plan=f.plan();ASSERT_TRUE(plan.valid());ASSERT_EQ(plan.items.size(),2u);EXPECT_EQ(plan.items[0].members.size(),8u);
}
