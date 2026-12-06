#include "AnalysisJobs.hpp"
#include "AnalysisPanel.hpp"
#include <sst/plotlab/PlotEditing.hpp>
#include <sst/plotlab/host/PlotEditingPython.hpp>
#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <thread>
#include <imgui_internal.h>
#include <implot.h>

using namespace SST;
using namespace SST::Prototypes::PlotLab;
class PlotGapAnalysisJobs : public testing::Test {
protected:
    Ref<CommandRegistry> commands=CreateRef<CommandRegistry>();
    Ref<UndoStack> undo=CreateRef<UndoStack>();
    Ref<EventBus> bus=CreateRef<EventBus>();
    Ref<JobSystem> jobs=CreateRef<JobSystem>(bus,2);
    Document doc{commands,undo,bus,jobs};
    AnalysisController analysis{doc,jobs};
    pl::AnalysisRecipe recipe;
    void SetUp() override {
        doc.Execute(pl::importTable(*doc.project,doc.project->root(),"Data",pl::CsvImporter{}.read("X,Y\ns,V\n0,2\n1,5\n2,8\n3,11\n")));
        auto book=doc.project->children(doc.project->root()).front();recipe.worksheet=doc.project->children(book).front();
        auto columns=doc.project->children(recipe.worksheet);recipe.xColumn=columns[0];recipe.yColumn=columns[1];recipe.id="owner-recipe";
        undo->Clear();undo->MarkClean();
    }
    void TearDown() override {analysis.Cancel();jobs->Shutdown(true);}
};
TEST_F(PlotGapAnalysisJobs, CoreCommandSharedPoolTypedParityAndOneAcceptUndo) {
    std::vector<std::string> commandsSeen;
    auto observer=commands->AddObserver([&](const CommandExecutionEvent& event){if(event.state==CommandExecutionState::Succeeded)commandsSeen.push_back(event.id.value);});
    const auto source=CaptureAnalysisSource(*doc.project,recipe);const auto direct=pl::analyze(source.View(),recipe.settings);
    const auto sourceX=source.View().x.data();EXPECT_EQ(sourceX,std::get<std::vector<double>>(std::get<pl::Column>(source.x->data).values()).data());
    auto id=analysis.Submit(recipe);ASSERT_NE(id,0);ASSERT_EQ(analysis.Wait().stage,AnalysisStage::PreviewReady);
    auto result=analysis.Status().preview;ASSERT_TRUE(result);const auto& actual=*result->items.front().result;
    EXPECT_EQ(actual.parameters,direct.parameters);EXPECT_EQ(actual.values,direct.values);EXPECT_EQ(actual.rowIds,direct.rowIds);
    EXPECT_EQ(result->snapshotNumericCopiedBytes,0);EXPECT_EQ(actual.copiedInputBytes,64);EXPECT_EQ(undo->GetUndoDepth(),0);
    std::cout<<"ANALYSIS copied_source_numeric_bytes="<<actual.copiedInputBytes<<" snapshot_numeric_bytes="<<result->snapshotNumericCopiedBytes<<" mask_bytes="<<result->maskCopiedBytes<<'\n';
    EXPECT_NE(std::find(commandsSeen.begin(),commandsSeen.end(),"plotlab.analysis.run"),commandsSeen.end());
    for(int i=0;i<100;++i)EXPECT_EQ(analysis.Poll().preview.get(),result.get());
    analysis.Accept();EXPECT_EQ(undo->GetUndoDepth(),1);ASSERT_EQ(analysis.Status().outputWorksheets.size(),3);
    const auto output=analysis.Status().outputWorksheets.front();const auto rows=std::get<pl::Worksheet>(doc.project->object(output).data).rows;
    const auto values=doc.project->children(output);EXPECT_EQ(analysis.Status().publishedCopiedBytes,4968);EXPECT_TRUE(actual.normalizedResiduals.empty());
    ASSERT_TRUE(undo->Undo());EXPECT_THROW(doc.project->object(output),std::exception);ASSERT_TRUE(undo->Redo());
    EXPECT_EQ(std::get<pl::Worksheet>(doc.project->object(output).data).rows,rows);EXPECT_EQ(doc.project->children(output),values);
    std::cout<<"ANALYSIS publication_copy_bytes="<<analysis.Status().publishedCopiedBytes<<'\n';
    commands->RemoveObserver(observer);
}
TEST_F(PlotGapAnalysisJobs, StaleFailureCancelAndProjectReplacementClearPreviousPreview) {
    analysis.Submit(recipe);ASSERT_EQ(analysis.Wait().stage,AnalysisStage::PreviewReady);ASSERT_TRUE(analysis.Status().preview);
    analysis.Submit(recipe);doc.SetValues(recipe.yColumn,std::vector<double>{4,7,10,13});
    EXPECT_EQ(analysis.Wait().stage,AnalysisStage::Stale);EXPECT_FALSE(analysis.Status().preview);EXPECT_EQ(undo->GetUndoDepth(),1);
    recipe.settings.xFrom=100;analysis.Submit(recipe);EXPECT_EQ(analysis.Wait().stage,AnalysisStage::Failed);EXPECT_FALSE(analysis.Status().preview);
    recipe.settings.xFrom.reset();analysis.Submit(recipe);analysis.Cancel();EXPECT_EQ(analysis.Poll().stage,AnalysisStage::Cancelled);EXPECT_FALSE(analysis.Status().preview);
    std::weak_ptr<pl::Project> oldProject=doc.project;
    analysis.Submit(recipe);doc.New();EXPECT_TRUE(oldProject.expired());EXPECT_EQ(analysis.Wait().stage,AnalysisStage::Stale);EXPECT_FALSE(analysis.Status().preview);
}
TEST_F(PlotGapAnalysisJobs, PreviewCannotBeAcceptedAndBatchKeepsMixedStatusIds) {
    analysis.Submit(recipe,{},true);ASSERT_EQ(analysis.Wait().stage,AnalysisStage::PreviewReady);EXPECT_THROW(analysis.Accept(),std::invalid_argument);EXPECT_EQ(undo->GetUndoDepth(),0);
    auto bad=recipe;bad.id="bad-recipe";bad.settings.xFrom=100;
    analysis.SubmitBatch({{"good",recipe},{"bad",bad}});ASSERT_EQ(analysis.Wait().stage,AnalysisStage::PreviewReady);
    const auto result=analysis.Status().preview;ASSERT_EQ(result->items.size(),2);EXPECT_EQ(result->items[0].id,"good");EXPECT_TRUE(result->items[0].result->ok());
    EXPECT_EQ(result->items[1].id,"bad");EXPECT_EQ(result->items[1].recipeId,"bad-recipe");EXPECT_EQ(result->items[1].result->error,pl::AnalysisError::InsufficientPoints);
    analysis.Accept();EXPECT_EQ(analysis.Status().outputWorksheets.size(),3);EXPECT_EQ(undo->GetUndoDepth(),1);
}
TEST_F(PlotGapAnalysisJobs, EmptyModelDiagnosticClearsPreviousPreviewAndReportsFailure) {
    analysis.Submit(recipe);ASSERT_EQ(analysis.Wait().stage,AnalysisStage::PreviewReady);ASSERT_TRUE(analysis.Status().preview);
    recipe.settings.operation=pl::ScientificOperation::UserFit;recipe.settings.userModelId="empty-error";
    recipe.settings.parameters={{"a","V",2,-10,10}};
    pl::UserAnalysisModel model{"empty-error","s","V",1,{"a"},[](auto,auto,auto){throw std::runtime_error("");}};
    analysis.Submit(recipe,model);ASSERT_EQ(analysis.Wait().stage,AnalysisStage::Failed);
    EXPECT_FALSE(analysis.Status().message.empty());EXPECT_NE(analysis.Status().error,pl::AnalysisError::None);
    EXPECT_FALSE(analysis.Status().preview);EXPECT_THROW(analysis.Accept(),std::invalid_argument);
}
TEST_F(PlotGapAnalysisJobs, GlobalFitUsesSameCommandJobAndAtomicAcceptWithFullRecipe) {
    auto second=doc.AddColumn(recipe.worksheet);doc.SetValues(second,std::vector<double>{4,7,10,13});auto column=doc.project->object(second);std::get<pl::Column>(column.data).units="V";doc.Execute(doc.project->change("Units",{std::move(column)}));
    recipe.settings.parameters=pl::defaultAnalysisParameters(recipe.settings,"s","V");recipe.settings.parameters[1].shared=true;
    recipe.globalInputs={{"second",recipe.worksheet,recipe.xColumn,second,0,{}}};undo->Clear();
    auto id=analysis.Submit(recipe);ASSERT_GT(id,0);ASSERT_EQ(analysis.Wait().stage,AnalysisStage::PreviewReady)<<analysis.Status().message;
    auto result=analysis.Status().preview;ASSERT_EQ(result->items.size(),3);EXPECT_EQ(result->items.back().result->modelId,"global");EXPECT_EQ(result->items.back().result->degreesOfFreedom,5);
    EXPECT_DOUBLE_EQ(result->items[0].result->parameters[1],result->items[1].result->parameters[1]);EXPECT_NEAR(result->items[1].result->parameters[0],4,1e-4);EXPECT_EQ(result->snapshotNumericCopiedBytes,0);
    analysis.Accept();EXPECT_EQ(undo->GetUndoDepth(),1);ASSERT_EQ(doc.workflowState.acceptedRecipes.size(),3);
    for(const auto& [book,saved]:doc.workflowState.acceptedRecipes)EXPECT_EQ(*saved,recipe);
    for(auto id:analysis.Status().outputWorksheets){const auto& inputs=std::get<pl::Worksheet>(doc.project->object(id).data).analysisInputs;EXPECT_NE(std::find(inputs.begin(),inputs.end(),recipe.yColumn),inputs.end());EXPECT_NE(std::find(inputs.begin(),inputs.end(),second),inputs.end());}
    const auto outputs=analysis.Status().outputWorksheets;ASSERT_TRUE(undo->Undo());for(auto sheet:outputs)EXPECT_FALSE(doc.project->objects().contains(sheet));ASSERT_TRUE(undo->Redo());for(auto sheet:outputs)EXPECT_TRUE(doc.project->objects().contains(sheet));
    recipe.settings.includeCurves=false;analysis.Submit(recipe);ASSERT_EQ(analysis.Wait().stage,AnalysisStage::PreviewReady);for(const auto& item:analysis.Status().preview->items)EXPECT_TRUE(item.result->values.empty());
}
TEST_F(PlotGapAnalysisJobs, UntrustedProjectRejectsUserCallableBeforeExecution) {
    const auto file=std::filesystem::temp_directory_path()/("plotgap-untrusted-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".plotlab");
    doc.SaveScript("Owner model","raise RuntimeError('must not execute before trust')");
    doc.project->save(file);doc.Open(file);
    ASSERT_FALSE(doc.PythonTrusted());std::atomic_int calls=0;
    recipe.settings.operation=pl::ScientificOperation::UserFit;recipe.settings.userModelId="trusted.line";
    recipe.settings.parameters={{"a","V",2,-10,10},{"b","V/s",3,-10,10}};
    pl::UserAnalysisModel model{"trusted.line","s","V",1,{"a","b"},[&](auto x,auto p,auto out){++calls;for(std::size_t i=0;i<x.size();++i)out[i]=p[0]+p[1]*x[i];}};
    try {analysis.Submit(recipe,model);FAIL()<<"Untrusted model was accepted";} catch(const pl::AnalysisException& error) {EXPECT_EQ(error.code,pl::AnalysisError::Trust);}
    EXPECT_EQ(calls,0);
    std::filesystem::remove(file);
}
TEST_F(PlotGapAnalysisJobs, CancelRunningCallableReleasesSourceAndDoesNotPublish) {
    analysis.Submit(recipe);ASSERT_EQ(analysis.Wait().stage,AnalysisStage::PreviewReady);ASSERT_TRUE(analysis.Status().preview);
    recipe.settings.operation=pl::ScientificOperation::UserFit;recipe.settings.userModelId="slow";recipe.settings.parameters={{"a","V",2,-10,10,true}};
    std::promise<void> entered,release;auto gate=release.get_future().share();
    pl::UserAnalysisModel model{"slow","s","V",1,{"a"},[&](auto x,auto p,auto out){entered.set_value();gate.wait();for(std::size_t i=0;i<x.size();++i)out[i]=p[0];}};
    const auto job=analysis.Submit(recipe,model);ASSERT_EQ(entered.get_future().wait_for(std::chrono::seconds(5)),std::future_status::ready);
    analysis.Cancel();release.set_value();EXPECT_FALSE(analysis.Poll().preview);
    for(int i=0;i<5000;++i) {auto state=jobs->GetJob(job);if(state && state->status==JobStatus::Cancelled)break;std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    ASSERT_EQ(jobs->GetJob(job)->status,JobStatus::Cancelled);EXPECT_EQ(undo->GetUndoDepth(),0);
}
TEST_F(PlotGapAnalysisJobs, AcceptedWorksheetSaveReopenKeepsIdsAndProvenance) {
    analysis.Submit(recipe);ASSERT_EQ(analysis.Wait().stage,AnalysisStage::PreviewReady);analysis.Accept();
    const auto sheets=analysis.Status().outputWorksheets;const auto sourceRows=analysis.Status().accepted->items.front().result->rowIds;
    const auto file=std::filesystem::temp_directory_path()/"plotgap-accepted.plotlab";doc.Save(file);doc.Open(file);
    for(auto sheet:sheets) {
        const auto& saved=std::get<pl::Worksheet>(doc.project->object(sheet).data);
        EXPECT_EQ(saved.source.at("analysis.recipe_id"),recipe.id);EXPECT_EQ(saved.source.at("analysis.model_id"),"linear");
    }
    EXPECT_EQ(std::get<pl::Worksheet>(doc.project->object(recipe.worksheet).data).rows,sourceRows);
    const auto& summary=std::get<pl::Worksheet>(doc.project->object(sheets.back()).data);EXPECT_EQ(summary.rows.size(),1);
    std::filesystem::remove(file);
}
TEST_F(PlotGapAnalysisJobs, HeadlessPanelKeepsPreviewAndHasNoIdConflicts) {
    ImGui::CreateContext();ImPlot::CreateContext();
    struct Cleanup {~Cleanup(){ImPlot::DestroyContext();ImGui::DestroyContext();}} cleanup;
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize={1600,1200};io.DeltaTime=1.f/60;
    io.BackendFlags|=ImGuiBackendFlags_RendererHasTextures;io.ConfigDebugHighlightIdConflicts=true;
    AnalysisPanel panel{analysis};panel.SetRecipe(recipe);
    analysis.Submit(recipe);ASSERT_EQ(analysis.Wait().stage,AnalysisStage::PreviewReady);const auto preview=analysis.Status().preview;
    for(int frame=0;frame<4;++frame) {
        ImGui::NewFrame();ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize({1000,1100});panel.Draw();ImGui::Render();
        EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);EXPECT_EQ(analysis.Status().preview,preview);
    }
    EXPECT_EQ(undo->GetUndoDepth(),0);
}
TEST_F(PlotGapAnalysisJobs, MultiPeakAndGlobalEditorsRetainPreviewAndUniqueIds) {
    ImGui::CreateContext();ImPlot::CreateContext();
    struct Cleanup {~Cleanup(){ImPlot::DestroyContext();ImGui::DestroyContext();}} cleanup;
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize={1700,1200};io.DeltaTime=1.f/60;io.BackendFlags|=ImGuiBackendFlags_RendererHasTextures;io.ConfigDebugHighlightIdConflicts=true;
    recipe.settings.operation=pl::ScientificOperation::MultiPeakFit;recipe.settings.peaks={{"a",pl::PeakShape::Voigt},{"b",pl::PeakShape::SplitGaussian}};recipe.settings.anchors={{0,0}};
    recipe.settings.parameters=pl::defaultAnalysisParameters(recipe.settings,"s","V");for(auto& p:recipe.settings.parameters)p.fixed=true;
    analysis.Submit(recipe);ASSERT_EQ(analysis.Wait().stage,AnalysisStage::PreviewReady)<<analysis.Status().message;
    AnalysisPanel panel{analysis};panel.SetRecipe(recipe);panel.OpenGlobal();auto previous=analysis.Status().preview;
    for(int frame=0;frame<5;++frame){ImGui::NewFrame();ImGui::SetNextWindowSize({1300,1100});panel.Draw();ImGui::Render();EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);EXPECT_EQ(analysis.Status().preview,previous);}
}
TEST_F(PlotGapAnalysisJobs, RecalculateRemainsClickableBesideScrollingSettings) {
    ImGui::CreateContext();ImPlot::CreateContext();
    struct Cleanup {~Cleanup(){ImPlot::DestroyContext();ImGui::DestroyContext();}} cleanup;
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize={1600,1000};io.DeltaTime=1.f/60;io.BackendFlags|=ImGuiBackendFlags_RendererHasTextures;
    recipe.settings.operation=pl::ScientificOperation::MultiPeakFit;recipe.settings.peaks={{"a",pl::PeakShape::Gaussian},{"b",pl::PeakShape::Lorentzian}};recipe.settings.anchors={{0,0}};
    recipe.settings.parameters=pl::defaultAnalysisParameters(recipe.settings,"s","V");for(auto& p:recipe.settings.parameters)p.fixed=true;
    AnalysisPanel panel{analysis};panel.SetRecipe(recipe);
    auto frame=[&]{ImGui::NewFrame();ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize({800,900});panel.Draw();ImGui::Render();};
    frame();frame();auto* window=ImGui::FindWindowByName("Scientific analysis");ASSERT_NE(window,nullptr);
    auto* table=GImGui->Tables.GetByKey(ImHashStr("Analysis layout",0,window->ID));ASSERT_NE(table,nullptr);
    const ImVec2 point{table->Columns[1].WorkMinX+20,window->DC.CursorStartPos.y+ImGui::GetFrameHeight()/2};
    io.AddMousePosEvent(point.x,point.y);frame();io.AddMouseButtonEvent(0,true);frame();io.AddMouseButtonEvent(0,false);frame();
    EXPECT_GT(analysis.Status().job,0u)<<(GImGui->HoveredWindow?GImGui->HoveredWindow->Name:"no hovered window");
    if(analysis.Status().job)EXPECT_EQ(analysis.Wait().stage,AnalysisStage::PreviewReady);
}
TEST_F(PlotGapAnalysisJobs, GlobalEditorPreservesDatasetIdentitiesWithinOneWorksheet) {
    ImGui::CreateContext();ImPlot::CreateContext();
    struct Cleanup {~Cleanup(){ImPlot::DestroyContext();ImGui::DestroyContext();}} cleanup;
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize={1600,1000};io.DeltaTime=1.f/60;io.BackendFlags|=ImGuiBackendFlags_RendererHasTextures;io.ConfigDebugHighlightIdConflicts=true;
    recipe.settings.parameters=pl::defaultAnalysisParameters(recipe.settings,"s","V");recipe.globalInputs={{"330K",recipe.worksheet,recipe.xColumn,recipe.yColumn,0,{}},{"350K",recipe.worksheet,recipe.xColumn,recipe.yColumn,0,{}}};recipe.autoPreview=false;
    AnalysisPanel panel{analysis};panel.SetRecipe(recipe);panel.OpenGlobal();
    for(int frame=0;frame<4;++frame){ImGui::NewFrame();panel.Draw();ImGui::Render();EXPECT_EQ(panel.Recipe(),recipe);EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0);}
}

TEST_F(PlotGapAnalysisJobs, RecalculateUpdatesExistingReport) {
    analysis.Submit(recipe);ASSERT_EQ(analysis.Wait().stage,AnalysisStage::PreviewReady);analysis.Accept();
    const auto report=analysis.Status().outputWorksheets.back();pl::Id intercept=0;
    for(auto id:doc.project->children(report))if(doc.project->object(id).name=="intercept")intercept=id;
    ASSERT_NE(intercept,0);doc.SetValues(recipe.yColumn,std::vector<double>{4,7,10,13});
    analysis.Submit(recipe);ASSERT_EQ(analysis.Wait().stage,AnalysisStage::PreviewReady);
    EXPECT_NEAR(std::get<std::vector<double>>(std::get<pl::Column>(doc.project->object(intercept).data).values())[0],4,1e-10);
    EXPECT_EQ(analysis.Poll().stage,AnalysisStage::PreviewReady);
}

TEST_F(PlotGapAnalysisJobs, LaptopAllOperationEditorsHaveUniqueIds) {
    ImGui::CreateContext();ImPlot::CreateContext();struct Cleanup{~Cleanup(){ImPlot::DestroyContext();ImGui::DestroyContext();}} cleanup;
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize={1366,768};io.DeltaTime=1.f/60;io.BackendFlags|=ImGuiBackendFlags_RendererHasTextures;io.ConfigDebugHighlightIdConflicts=true;
    AnalysisPanel panel{analysis};recipe.autoPreview=false;
    for(int op=0;op<static_cast<int>(std::size(pl::scientificOperationIds));++op){recipe.settings={};recipe.settings.operation=static_cast<pl::ScientificOperation>(op);panel.SetRecipe(recipe);
        for(int frame=0;frame<3;++frame){ImGui::NewFrame();ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize({1280,720});panel.Draw();ImGui::Render();EXPECT_EQ(GImGui->DebugDrawIdConflictsCount,0)<<op;}
    }
}

TEST_F(PlotGapAnalysisJobs, AcceptGraphBandsAnnotationOneUndoAndSaveLoad) {
    recipe.settings.drawing.confidence=recipe.settings.drawing.prediction=true;
    analysis.Submit(recipe);ASSERT_EQ(analysis.Wait().stage,AnalysisStage::PreviewReady)<<analysis.Status().message;
    const auto original=doc.project->objects().size();analysis.Accept();ASSERT_EQ(undo->GetUndoDepth(),1);
    pl::Id graph=0,layer=0;int bands=0;
    for(const auto& [id,object]:doc.project->objects()) {
        if(std::holds_alternative<pl::Graph>(object->data))graph=id;
        if(std::holds_alternative<pl::Layer>(object->data))layer=id;
        if(const auto* series=std::get_if<pl::Plot>(&object->data);series && series->kind==pl::plot::SeriesKind::ErrorBand)++bands;
    }
    ASSERT_NE(graph,0);ASSERT_NE(layer,0);EXPECT_EQ(bands,2);
    const auto notes=std::get<pl::Layer>(doc.project->object(layer).data).spec.annotations;ASSERT_EQ(notes.size(),1);
    EXPECT_NE(notes[0].text.find("intercept = "),std::string::npos);EXPECT_NE(notes[0].text.find("[V]"),std::string::npos);
    ASSERT_TRUE(undo->Undo());EXPECT_EQ(doc.project->objects().size(),original);EXPECT_THROW(doc.project->object(graph),std::out_of_range);
    ASSERT_TRUE(undo->Redo());EXPECT_EQ(std::get<pl::Layer>(doc.project->object(layer).data).spec.annotations,notes);
    const auto edit=SST::PlotEditingPython::Decode({{"action","annotation"},{"annotation_index",0},{"x_axis_value",1},{"y_axis_value",5},{"text","Owner-edited fit parameters"}},*doc.project,layer);
    doc.Execute(pl::editPlot(*doc.project,layer,edit));ASSERT_TRUE(undo->Undo());
    EXPECT_EQ(std::get<pl::Layer>(doc.project->object(layer).data).spec.annotations,notes);ASSERT_TRUE(undo->Redo());
    const auto file=std::filesystem::temp_directory_path()/("fx1b-fit-"+std::to_string(doc.project->id())+".plotlab");
    doc.Save(file);doc.Open(file);std::filesystem::remove(file);
    EXPECT_EQ(std::get<pl::Layer>(doc.project->object(layer).data).spec.annotations,(std::vector<pl::plot::Annotation>{edit.annotation}));
    EXPECT_TRUE(std::holds_alternative<pl::Graph>(doc.project->object(graph).data));
    int savedBands=0;for(auto id:doc.project->children(layer))if(std::get<pl::Plot>(doc.project->object(id).data).kind==pl::plot::SeriesKind::ErrorBand)++savedBands;
    EXPECT_EQ(savedBands,2);
}


TEST_F(PlotGapAnalysisJobs, GSFIX1FailedFitClearsPreviousModelAndRejectsAccept) {
    analysis.Submit(recipe);ASSERT_EQ(analysis.Wait().stage,AnalysisStage::PreviewReady);
    recipe.settings.maxIterations=0;
    recipe.settings.operation=pl::ScientificOperation::ExponentialFit;
    recipe.settings.parameters.clear();
    analysis.Submit(recipe);EXPECT_FALSE(analysis.Status().preview);
    ASSERT_EQ(analysis.Wait().stage,AnalysisStage::Failed);
    EXPECT_EQ(analysis.Status().error,pl::AnalysisError::Nonconvergence);
    EXPECT_FALSE(analysis.Status().preview);EXPECT_FALSE(analysis.Status().message.empty());
    EXPECT_NE(analysis.Status().message,"Analysis failed without diagnostic details.");
    EXPECT_THROW(analysis.Accept(),std::invalid_argument);EXPECT_EQ(undo->GetUndoDepth(),0);
    recipe.settings.operation=pl::ScientificOperation::LinearFit;recipe.settings.maxIterations=100;
    analysis.Submit(recipe);ASSERT_EQ(analysis.Wait().stage,AnalysisStage::PreviewReady);
    recipe.worksheet=doc.project->root();EXPECT_ANY_THROW(analysis.Submit(recipe));
    EXPECT_FALSE(analysis.Status().preview);EXPECT_THROW(analysis.Accept(),std::invalid_argument);
}
TEST_F(PlotGapAnalysisJobs, GSFIX1FormulaFitAcceptSaveUndoRedo) {
    doc.Execute(doc.project->setFormula(recipe.yColumn,"X*3+2"));doc.project->recompute().wait();undo->Clear();
    recipe.settings.drawing.confidence=recipe.settings.drawing.prediction=true;
    analysis.Submit(recipe);ASSERT_EQ(analysis.Wait().stage,AnalysisStage::PreviewReady);
    const auto original=doc.project->objects().size();analysis.Accept();
    pl::Id layer=0;for(const auto& [id,o]:doc.project->objects())if(std::holds_alternative<pl::Layer>(o->data))layer=id;
    ASSERT_NE(layer,0);doc.graphViews[layer].viewport=plot::Bounds{0,3,-1,12};
    const auto revision=doc.project->revision(),depth=undo->GetUndoDepth();
    const auto file=std::filesystem::temp_directory_path()/("gsfix1-fit-"+std::to_string(doc.project->id())+".plotlab");
    doc.Save(file);EXPECT_EQ(doc.project->revision(),revision);EXPECT_EQ(undo->GetUndoDepth(),depth);
    const auto saved=pl::Project::load(file);std::filesystem::remove(file);
    EXPECT_EQ(saved.autoRecompute(),doc.project->autoRecompute());
    EXPECT_EQ(std::get<pl::Layer>(saved.object(layer).data).view.viewport,doc.graphViews.at(layer).viewport);
    const auto result=undo->Undo();ASSERT_TRUE(result)<<result.Error().technicalDetails;
    EXPECT_EQ(doc.project->objects().size(),original);ASSERT_TRUE(undo->Redo());
    EXPECT_FALSE(std::get<pl::Layer>(doc.project->object(layer).data).spec.annotations.empty());
}
TEST_F(PlotGapAnalysisJobs, SmoothingPublishesBesideSourceWithRowsMasksAndUndo) {
    const auto rows=std::get<pl::Worksheet>(doc.project->object(recipe.worksheet).data).rows;
    auto source=doc.project->object(recipe.yColumn);std::get<pl::Column>(source.data).masks[rows[1]]=0xff123456;
    doc.Execute(doc.project->change("Mask gap",{std::move(source)}));undo->Clear();
    const auto columns=doc.project->children(recipe.worksheet),books=doc.project->children(doc.project->root());
    recipe.settings.operation=pl::ScientificOperation::Mean3;recipe.settings.difference=true;
    analysis.Submit(recipe);ASSERT_EQ(analysis.Wait().stage,AnalysisStage::PreviewReady)<<analysis.Status().message;
    const auto result=analysis.Status().preview->items.front().result;ASSERT_EQ(result->values.size(),4);EXPECT_EQ(result->values[0],2);EXPECT_EQ(result->values[1],5);
    analysis.Accept();EXPECT_EQ(undo->GetUndoDepth(),1);EXPECT_EQ(analysis.Status().outputWorksheets,(std::vector<pl::Id>{recipe.worksheet}));
    EXPECT_EQ(doc.project->children(doc.project->root()),books);const auto after=doc.project->children(recipe.worksheet);ASSERT_EQ(after.size(),columns.size()+2);
    EXPECT_EQ(after[0],recipe.xColumn);EXPECT_EQ(after[1],recipe.yColumn);
    const auto output=after[2];EXPECT_EQ(std::get<pl::Column>(doc.project->object(output).data).masks.at(rows[1]),0xff123456);
    EXPECT_EQ(std::get<pl::Worksheet>(doc.project->object(recipe.worksheet).data).rows,rows);
    ASSERT_TRUE(doc.workflowState.acceptedRecipes.contains(output));EXPECT_EQ(*doc.workflowState.acceptedRecipes.at(output),recipe);
    ASSERT_TRUE(undo->Undo());EXPECT_EQ(doc.project->children(recipe.worksheet),columns);ASSERT_TRUE(undo->Redo());EXPECT_EQ(doc.project->children(recipe.worksheet),after);
}
TEST_F(PlotGapAnalysisJobs, IntegralAutomaticallyCapturesWorksheetYErrorAndChecksUnits) {
    const auto error=doc.project->reserveId();pl::Column c;c.role=pl::Role::YError;c.errorOf=recipe.yColumn;c.units="V";c.values()=std::vector<double>(4,1);
    doc.Execute(doc.project->change("Y errors",{{error,recipe.worksheet,"sigma",0,std::move(c),2}}));
    recipe.settings.operation=pl::ScientificOperation::Integrate;
    analysis.Submit(recipe);ASSERT_EQ(analysis.Wait().stage,AnalysisStage::PreviewReady)<<analysis.Status().message;
    const auto& result=*analysis.Status().preview->items.front().result;EXPECT_EQ(result.sigmaColumn,error);EXPECT_EQ(analysis.Status().preview->recipes.front().sigmaColumn,error);ASSERT_EQ(result.uncertainties.size(),4);EXPECT_NEAR(result.uncertainties.back(),std::sqrt(2.5),1e-13);
    auto changed=doc.project->object(error);std::get<pl::Column>(changed.data).units="A";doc.Execute(doc.project->change("Wrong units",{std::move(changed)}));
    analysis.Submit(recipe);EXPECT_EQ(analysis.Wait().error,pl::AnalysisError::Units);
}
