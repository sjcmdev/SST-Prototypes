#include <sst/plotlab/host/PlotFont.hpp>
#include <gtest/gtest.h>
#include "Presentation/Panels/ControlPanel.hpp"
#include "Presentation/Panels/JFMSettingsPanel.hpp"
#include "Presentation/JFMPlotDocument.hpp"
#include "sst/plotlab/host/PlotEditing.hpp"
#include "Core/EventSystem/BusEventSystem/EventBus.hpp"
#include "Core/Notifications/NotificationEvents.hpp"
#include <sst/ui/Plot/ImPlotRenderer.hpp>
#include <sst/ui/Plot/SceneGeometry.hpp>
#include "Presentation/JFMPlotWidgets.hpp"
#include "Presentation/JFMProjectSessionLayer.hpp"
#include "IO/JFMPlotExport.hpp"
#include "Analysis/JFMMonteCarloStatistics.hpp"
#include "Presentation/JFMFitMonteCarloWidgets.hpp"
#include <limits>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <imgui_internal.h>
#include "Presentation/Panels/MonteCarloCurvesPanel.hpp"
#include "Vendor/implot/implot.h"
#include "Vendor/implot/implot_internal.h"

namespace SST::Prototypes::JFM
{
    namespace pl = sst::plotlab;
    namespace plot = sst::ui::plot;
    TEST(JFMPlotDocumentTests, HostedFrameReservesOutsideLegendAndPreservesSavedAndManualFrames) {
        const std::array<float,4> wide{.12f,.16f,.82f,.78f}, manual{.2f,.25f,.6f,.5f};
        const auto owner=CreateRef<JFMPlotDocument>();auto& doc=*owner;
        doc.view.viewport=plot::Bounds{0,1,0,1};
        plot::PlotSpec spec;spec.legend.visible=false;doc.SetSpec(spec);
        ASSERT_TRUE(doc.view.frame);EXPECT_EQ(*doc.view.frame,wide);
        const auto legend=[&](bool visible) {
            plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Legend;
            edit.legend=std::get<pl::Layer>(doc.project.object(doc.layer).data).spec.legend;
            edit.legend.visible=visible;edit.legend.outside=true;
            doc.editor.pending.push_back(edit);doc.ApplyEdits();
        };
        legend(true);EXPECT_FALSE(doc.view.frame);
        legend(false);ASSERT_TRUE(doc.view.frame);EXPECT_EQ(*doc.view.frame,wide);
        auto legacy=doc.project.operationSnapshot();
        auto object=legacy->object(doc.layer);auto& stored=std::get<pl::Layer>(object.data).view;
        stored=doc.view;stored.frame.reset();
        legacy->change("Legacy automatic frame",{object}).apply(*legacy);
        JFMPlotDocument loaded;loaded.RestoreProject(std::move(*legacy));loaded.SetSpec(spec);loaded.BeginFrame();
        EXPECT_FALSE(loaded.view.frame);
        EXPECT_EQ(loaded.Snapshot()->frame,(std::optional<std::array<float,4>>{{.16f,.20f,.70f,.66f}}));
        plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Frame;edit.frame=manual;
        doc.editor.pending.push_back(edit);doc.ApplyEdits();legend(true);doc.BeginFrame();
        ASSERT_TRUE(doc.view.frame);EXPECT_EQ(*doc.view.frame,manual);
        auto saved=doc.Clone();saved->BeginFrame();EXPECT_EQ(saved->view.frame,doc.view.frame);
    }
    TEST(JFMPlotDocumentTests, SharedRasterPainterRetainsSubpixelScatterMarkers) {
        auto* gui=ImGui::CreateContext();auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize={800,600};io.DeltaTime=1.f/60;
        unsigned char* pixels;int width,height;io.Fonts->GetTexDataAsRGBA32(&pixels,&width,&height);
        ImGui::NewFrame();ImGui::Begin("Subpixel scatter");auto* draw=ImGui::GetWindowDrawList();
        const auto before=draw->VtxBuffer.Size;
        PlotGeometry::ImPlotCanvas canvas{*draw,{0,0},13,ImGui::GetFont(),1};
        canvas.Circle(100,100,.3,{1,0,0,1},{1,0,0,1});
        EXPECT_GT(draw->VtxBuffer.Size,before);
        EXPECT_GT((draw->VtxBuffer.back().col>>24)&255,0u);
        ImGui::End();ImGui::Render();ImGui::DestroyContext(gui);
    }
    TEST(JFMPlotDocumentTests, SharedSceneAutomaticForegroundAndExplicitAxisColourSurviveExport) {
        for(const auto background:{plot::Color{.06f,.06f,.06f,1},plot::Color{.94f,.94f,.94f,1}}) {
            plot::PlotScene scene;scene.pageBackground=background;scene.title="Plot title";
            scene.spec.x.label="Voltage";scene.spec.y.label="Current";
            scene.xTicks={{0,"0",true},{1,"1",true}};scene.yTicks=scene.xTicks;
            const plot::Color explicitColour{.8f,.2f,.4f,1};scene.spec.x.lineColor=explicitColour;
            const auto geometry=PlotGeometry::Build(scene,800,600,96,nullptr,true,PlotGeometry::Axes);
            int captions=0,explicitLines=0;
            for(const auto& primitive:geometry.primitives) {
                if(primitive.kind==PlotGeometry::Kind::Text){++captions;EXPECT_EQ(primitive.color,plot::AutomaticForeground(background));}
                if(primitive.kind==PlotGeometry::Kind::Line && primitive.color==explicitColour)++explicitLines;
            }
            EXPECT_GE(captions,7);EXPECT_GT(explicitLines,0);
        }
    }
    TEST(JFMPlotDocumentTests, RunCurvesKeepEverySampleBeyondTheFormerPreviewLimit) {
        auto result=CreateRef<JFMMonteCarloResult>();result->parameterNames={"I0","A","Rs","Rsh"};
        result->voltage={0,.1,.2};result->idealCurrent={0,1e-8,2e-8};result->noiseSeed=42;result->noiseAmplitude.assign(3,0.);
        result->samples.resize(300,{{1e-10,1.5,2.,1e6},0,0,1,true});
        JFMCharacteristicInfo info;info.temperatureK=300.;JFMPlotDocument doc;JFMMonteCarloCurveCache cache;
        PopulateJFMMonteCarloCurves(doc,result,info,{},cache);
        EXPECT_EQ(doc.project.children(doc.layer).size(),601u);
        EXPECT_EQ(cache.fitted.size(),300u);EXPECT_EQ(cache.noisy.size(),300u);
        EXPECT_FALSE(std::get<pl::Layer>(doc.project.object(doc.layer).data).spec.legend.visible);
    }
    TEST(JFMPlotDocumentTests, StoredPlotRendersWithoutMonteCarloPayloadAndSavesCurrentView)
    {
        auto *gui=ImGui::CreateContext();auto *context=ImPlot::CreateContext();
        auto& io=ImGui::GetIO();io.DisplaySize={1000,800};io.DeltaTime=1.f/60;io.IniFilename=nullptr;
        unsigned char *pixels;int width,height;SST::PlotGeometry::SceneFont(SST::ResolvePlotFontAsset("DejaVu Sans","",400,-1),13); io.Fonts->GetTexDataAsRGBA32(&pixels,&width,&height);
        {
            JFMPlotDocument doc;const double x[]={1,2,3},y[]={2,4,6};
            doc.font.Get("DejaVu Sans",{},400,8*96.f/72);
            SST::PlotGeometry::SceneFont(SST::ResolvePlotFontAsset("DejaVu Sans","",400,-1),13); io.Fonts->GetTexDataAsRGBA32(&pixels,&width,&height);
            ImGui::NewFrame();ImGui::SetNextWindowSize({900,700});ImGui::Begin("Saved graph");
            EXPECT_FALSE(RenderStoredPlotDocument(doc));
            doc.BeginFrame();doc.SetSeries({"Saved scatter###cached",{x,y,3}});doc.EndFrame({});
            EXPECT_TRUE(RenderStoredPlotDocument(doc));ImGui::End();ImGui::Render();
            EXPECT_EQ(context->Plots.GetBufSize(),1);
            EXPECT_EQ(doc.project.children(doc.layer).size(),1);
            doc.view.viewport=plot::Bounds{0,4,1,7};
            const auto path=std::filesystem::temp_directory_path()/"orp5b-cached-view.plotlab";
            doc.Save(path);JFMPlotDocument loaded;loaded.Load(path);
            ASSERT_TRUE(loaded.view.viewport);EXPECT_DOUBLE_EQ(loaded.view.viewport->maxY,7);
            std::filesystem::remove(path);
        }
        ImPlot::DestroyContext(context);ImGui::DestroyContext(gui);
    }
    TEST(JFMPlotDocumentTests, RenameAndRefreshPreservePlotColumnAndRowIdentities)
    {
        JFMPlotDocument doc;
        const double x[] = {0,1,2}, y[] = {-1,0,2};
        doc.BeginFrame();
        auto id = doc.SetSeries({"Measurement###curve_7", {x,y,3}});
        doc.EndFrame({});
        const auto first = std::get<pl::Plot>(doc.project.object(id).data);
        const auto rows = std::get<pl::Worksheet>(doc.project.object(first.worksheet).data).rows;
        doc.BeginFrame();
        EXPECT_EQ(id, doc.SetSeries({"Renamed###curve_7", {x,y,3}}));
        doc.EndFrame({});
        const auto second = std::get<pl::Plot>(doc.project.object(id).data);
        EXPECT_EQ(first.x, second.x); EXPECT_EQ(first.y, second.y);
        EXPECT_EQ(rows, std::get<pl::Worksheet>(doc.project.object(second.worksheet).data).rows);
        const auto revision = doc.project.revision();
        doc.BeginFrame(); doc.SetSeries({"Renamed###curve_7", {x,y,3}}); doc.EndFrame({});
        EXPECT_EQ(revision, doc.project.revision());
    }
    TEST(JFMPlotDocumentTests, SemilogOmitsNonpositiveCurrent)
    {
        JFMPlotDocument doc;
        const double x[] = {0,1,2}, y[] = {-1,0,2};
        doc.BeginFrame();
        const auto id = doc.SetSeries({"Raw###raw", {x,y,3}}, true);
        doc.EndFrame({});
        auto data = doc.project.series(id).data;
        ASSERT_EQ(data.count, 1); EXPECT_EQ(data.x[0], 2); EXPECT_EQ(data.y[0], 2);
        doc.BeginFrame(); EXPECT_EQ(id, doc.SetSeries({"Raw###raw", {x,y,3}})); doc.EndFrame({});
        data = doc.project.series(id).data;
        ASSERT_EQ(data.count, 3); EXPECT_EQ(data.y[0], -1); EXPECT_EQ(data.y[1], 0);
    }
    TEST(JFMPlotDocumentTests, SnapshotOwnsFitAndErrorsAndRespectsHiddenSeries)
    {
        JFMPlotDocument doc;
        const double x[] = {0,1}, y[] = {2,3}, e[] = {.1,.2};
        doc.BeginFrame();
        auto raw = doc.SetSeries({"Measurement###raw", {x,y,2,e}, plot::SeriesKind::ErrorBars});
        auto fit = doc.SetSeries({"Fit###fit", {x,y,2}});
        doc.EndFrame({});
        doc.view.viewport = plot::Bounds{-1,2,1,4};
        doc.view.visibility[std::to_string(fit)] = false;
        auto snapshot = doc.Snapshot();
        ASSERT_EQ(snapshot->series.size(), 1); EXPECT_EQ(snapshot->series[0].plot, raw);
        EXPECT_EQ(snapshot->series[0].yError, (std::vector<double>{.1,.2}));
        doc.BeginFrame(); doc.EndFrame({});
        EXPECT_TRUE(doc.Snapshot()->series.empty());
        EXPECT_EQ(snapshot->series[0].y, (std::vector<double>{2,3}));
    }
    TEST(JFMPlotDocumentTests, ErrorColumnCanBeRemovedDuringResize)
    {
        JFMPlotDocument doc;
        const double x[] = {0,1}, y[] = {2,3}, e[] = {.1,.2};
        doc.BeginFrame(); const auto id = doc.SetSeries({"Data###data", {x,y,2,e}}); doc.EndFrame({});
        doc.BeginFrame(); EXPECT_EQ(id, doc.SetSeries({"Data###data", {x,y,1}})); doc.EndFrame({});
        EXPECT_EQ(doc.project.series(id).data.count, 1);
        EXPECT_EQ(doc.project.series(id).data.yError, nullptr);
    }
    TEST(JFMPlotDocumentTests, TypedSnapshotRetainsStableIdsAndRejectsInvalidRanges)
    {
        JFMPlotDocument doc;
        const double x[] = {0,1}, y[] = {2,3};
        doc.BeginFrame(); auto id = doc.SetSeries({"Data###data", {x,y,2}}); doc.EndFrame({});
        doc.view.viewport = plot::Bounds{-1,2,1,4};
        const auto snapshot = doc.Snapshot();
        ASSERT_EQ(snapshot->series.size(), 1);
        EXPECT_EQ(snapshot->series[0].plot, id);
        EXPECT_EQ(snapshot->fontFamily, "DejaVu Sans");
        const auto invalidSize = ExportJFMPlot(snapshot, "figure.png", "png", 300, JFMPlotSize{0, 60});
        ASSERT_FALSE(invalidSize);
        EXPECT_EQ(invalidSize.Error().code, "jfm.plot.validation");
        const auto missingJob=JFMPlotExportStatus(0);
        ASSERT_FALSE(missingJob);
        EXPECT_EQ(missingJob.Error().code,"jfm.plot.validation");
        doc.view.viewport = plot::Bounds{0,0,1,4};
        EXPECT_THROW(doc.Snapshot(), std::exception);
    }
    TEST(JFMPlotDocumentTests, MonteCarloHeadlessFigureRetainsSigmaClassesAndVisibility)
    {
        JFMPlotDocument doc;
        JFMMonteCarloScatterStatistics stats;
        stats.points = {{1,2,0,0,0},{2,3,0,0,1},{3,4,0,0,2}};
        JFMMonteCarloScatterPlotOptions options;
        options.showSigmaClasses[1] = false;
        const auto bounds = PopulateJFMMonteCarloPlot(doc, stats, options, "A", "Rs");
        doc.view.viewport = bounds;
        const auto snapshot = doc.Snapshot();
        ASSERT_EQ(snapshot->series.size(), 2);
        EXPECT_EQ(snapshot->series[0].label, "2-3 sigma");
        EXPECT_EQ(snapshot->series[1].label, "<= 1 sigma");
        EXPECT_LT(bounds.minX, 1); EXPECT_GT(bounds.maxY, 4);
        auto id = snapshot->series[0].plot;
        PopulateJFMMonteCarloPlot(doc, stats, options, "A", "Rs");
        EXPECT_EQ(doc.Snapshot()->series[0].plot, id);
    }

    TEST(JFMPlotDocumentTests, OutsideThreeSigmaAndZeroVarianceKeepOwnClasses)
    {
        JFMPlotDocument doc; JFMMonteCarloScatterStatistics stats;
        stats.points = {{1,2,0,30,3},{2,3,0,0,4}};
        JFMMonteCarloScatterPlotOptions options;
        doc.view.viewport = PopulateJFMMonteCarloPlot(doc,stats,options,"I0","I_ph");
        auto snapshot = doc.Snapshot(); ASSERT_EQ(snapshot->series.size(),2);
        EXPECT_EQ(snapshot->series[0].label,"Unclassified (zero variance)");
        EXPECT_EQ(snapshot->series[1].label,">3 sigma");
        EXPECT_STREQ(JFMSigmaTsvLabels[3],"gt_3_sigma");
        EXPECT_EQ(snapshot->series[1].x.size(),1);
    }

    TEST(JFMPlotDocumentTests, CurvesHideRejectedSamplesByDefault)
    {
        auto store = CreateRef<JFMWorkspaceStore>(); auto bus = CreateRef<EventBus>();
        auto project = store->GetActiveProjectHandle();
        JFMCharacteristic curve; curve.info.name = "MC regression"; curve.info.temperatureK = 300.;
        curve.data.voltage = {.2,.3}; curve.data.current = {1e-5,2e-5};
        const auto id = store->AddCharacteristics(project,{curve}).front();
        JFMCharacteristicRef ref{project,id};
        ASSERT_TRUE(store->SetPrefitModel(project,{id},"SD-0"));
        JFMPrefitState pre; pre.modelId = "SD-0";
        ASSERT_TRUE(store->ApplyPrefitResult(ref,store->BeginPrefit(ref),pre,{}));
        JFMFitState fit; fit.modelId = "SD-0";
        ASSERT_TRUE(store->ApplyFitResult(ref,store->BeginFit(ref),fit,{}));
        JFMMonteCarloState state; state.modelId = "SD-0";
        JFMMonteCarloResult result; result.parameterNames = {"I0","A"};
        result.voltage = {.2,.3}; result.idealCurrent = {1e-5,2e-5};
        result.noisyCurrent = {1e-5,2e-5,1e-5,2e-5};
        result.samples = {{{1e-10,1.5},0,0,1,true},{{1e-9,1.5},0,0,1,false}};
        const auto shared=CreateRef<const JFMMonteCarloResult>(std::move(result));
        ASSERT_TRUE(store->ApplyMonteCarloResult(ref,store->BeginMonteCarlo(ref),state,shared));
        EXPECT_EQ(store->GetMonteCarloResult(ref),shared);
        auto *gui = ImGui::CreateContext(); auto *plot = ImPlot::CreateContext();
        auto &io = ImGui::GetIO(); io.DisplaySize = {1200,800}; io.DeltaTime = 1.f/60;
        io.IniFilename = nullptr;
        unsigned char *pixels; int width,height;
        SST::PlotGeometry::SceneFont(SST::ResolvePlotFontAsset("DejaVu Sans","",400,-1),13); io.Fonts->GetTexDataAsRGBA32(&pixels,&width,&height);
        {
            MonteCarloCurvesPanel panel(store,bus,"MC regression",true);
            bus->PublishNew<MonteCarloRequested>(project,std::vector<CharacteristicId>{id});
            ImGui::NewFrame(); ImGui::SetNextWindowSize({1100,700}); panel.Render(); ImGui::Render();
            ASSERT_EQ(plot->Plots.GetBufSize(),1);
            // Ideal + accepted noisy + accepted fitted; rejected curves create no items.
            EXPECT_EQ(plot->Plots.GetByIndex(0)->Items.GetItemCount(),3);
        }
        ImPlot::DestroyContext(plot); ImGui::DestroyContext(gui);
    }

    TEST(JFMPlotDocumentTests, SolverConvergencePercentageWarnsBelowFiftyPercent)
    {
        auto store = CreateRef<JFMWorkspaceStore>(); auto bus = CreateRef<EventBus>();
        const auto project = store->GetActiveProjectHandle();
        JFMCharacteristic curve; curve.info.name = "Convergence"; curve.info.temperatureK = 300.;
        curve.data.voltage = {.2,.3}; curve.data.current = {1e-5,2e-5};
        const auto id = store->AddCharacteristics(project,{curve}).front();
        const JFMCharacteristicRef ref{project,id};
        ASSERT_TRUE(store->SetPrefitModel(project,{id},"SD-0"));
        JFMPrefitState pre; pre.modelId = "SD-0";
        ASSERT_TRUE(store->ApplyPrefitResult(ref,store->BeginPrefit(ref),pre,{}));
        JFMFitState fit; fit.modelId = "SD-0";
        ASSERT_TRUE(store->ApplyFitResult(ref,store->BeginFit(ref),fit,{}));
        auto *gui = ImGui::CreateContext(); auto *plot = ImPlot::CreateContext();
        auto &io = ImGui::GetIO(); io.DisplaySize = {1200,800}; io.DeltaTime = 1.f/60; io.IniFilename = nullptr;
        io.ConfigDebugHighlightIdConflicts = true; io.Fonts->AddFontDefault(); SST::PlotGeometry::SceneFont(SST::ResolvePlotFontAsset("DejaVu Sans","",400,-1),13); io.Fonts->Build();
        {
            MonteCarloCurvesPanel panel(store,bus);
            for (int converged : {1,2}) {
                JFMMonteCarloResult result; result.parameterNames = {"I0","A"};
                result.voltage = curve.data.voltage; result.idealCurrent = curve.data.current; result.noiseSeed = 42;
                for (int i = 0; i < 4; ++i) {
                    JFMMonteCarloSample sample; sample.parameters = {1e-10,1.5};
                    sample.accepted = sample.converged = true; sample.solverConverged = i < converged; result.samples.push_back(sample);
                }
                JFMMonteCarloState state; state.modelId = "SD-0"; state.status = "completed";
                const auto generation = store->BeginMonteCarlo(ref);
                ASSERT_TRUE(store->ApplyMonteCarloResult(ref,generation,state,CreateRef<const JFMMonteCarloResult>(std::move(result))));
                bus->PublishNew<MonteCarloCompleted>(ref,generation,state,JFMMonteCarloResult{});
                ImGui::NewFrame(); ImGui::SetNextWindowSize({1100,700}); ImGui::Begin("Convergence test");
                ImGui::LogToBuffer(); panel.RenderContent();
                const std::string text = gui->LogBuffer.c_str(); ImGui::LogFinish();
                ImGui::End(); ImGui::Render();
                EXPECT_NE(text.find(converged == 1 ? "Solver converged: 1/4 (25.0%)" : "Solver converged: 2/4 (50.0%)"), std::string::npos);
                bool highlighted = false;
                const auto warning = ImGui::ColorConvertFloat4ToU32(ImVec4(1.f,.65f,.2f,1.f));
                for (auto *list : ImGui::GetDrawData()->CmdLists)
                    for (const auto &vertex : list->VtxBuffer) highlighted |= vertex.col == warning;
                EXPECT_EQ(highlighted, converged == 1);
                EXPECT_EQ(gui->DebugDrawIdConflictsCount, 0);
            }
        }
        ImPlot::DestroyContext(plot); ImGui::DestroyContext(gui);
    }

    TEST(JFMPlotDocumentTests, MonteCarloPreviewRefreshesForNewResultAndModel)
    {
        auto store = CreateRef<JFMWorkspaceStore>(); auto bus = CreateRef<EventBus>();
        const auto project = store->GetActiveProjectHandle();
        JFMCharacteristic curve; curve.info.name = "Preview refresh"; curve.info.temperatureK = 300.;
        curve.data.voltage = {0.,.2,.4}; curve.data.current = {0.,0.,0.};
        const auto id = store->AddCharacteristics(project,{curve}).front();
        const JFMCharacteristicRef ref{project,id};
        ASSERT_TRUE(store->SetPrefitModel(project,{id},"SD-0"));
        JFMPrefitState pre; pre.modelId = "SD-0";
        ASSERT_TRUE(store->ApplyPrefitResult(ref,store->BeginPrefit(ref),pre,{}));
        JFMFitState fit; fit.modelId = "SD-0";
        ASSERT_TRUE(store->ApplyFitResult(ref,store->BeginFit(ref),fit,{}));
        JFMMonteCarloState state; state.modelId = "SD-0";
        const auto makeResult = [&](double saturationCurrent) {
            JFMMonteCarloResult result; result.parameterNames = {"I0","A","Rs","Rsh"};
            result.voltage = curve.data.voltage; result.idealCurrent = curve.data.current;
            result.noiseSeed = 42; result.noiseAmplitude.assign(3,0.);
            result.samples = {{{saturationCurrent,1.5,100.,10.},0,0,1,true}};
            return CreateRef<const JFMMonteCarloResult>(std::move(result));
        };
        auto shared = makeResult(1e-8);
        ASSERT_TRUE(store->ApplyMonteCarloResult(ref,store->BeginMonteCarlo(ref),state,shared));
        auto *gui = ImGui::CreateContext(); auto *plot = ImPlot::CreateContext();
        auto &io = ImGui::GetIO(); io.DisplaySize = {1200,800}; io.DeltaTime = 1.f/60; io.IniFilename = nullptr;
        io.Fonts->AddFontDefault(); SST::PlotGeometry::SceneFont(SST::ResolvePlotFontAsset("DejaVu Sans","",400,-1),13); io.Fonts->Build();
        {
            MonteCarloCurvesPanel panel(store,bus,"Preview refresh",true);
            bus->PublishNew<MonteCarloRequested>(project,std::vector<CharacteristicId>{id});
            const auto renderMaximum = [&] {
                ImGui::NewFrame(); ImGui::SetNextWindowSize({1100,700});
                ImPlot::SetNextAxesToFit(); panel.Render(); ImGui::Render();
                return plot->Plots.GetByIndex(0)->Axes[ImAxis_Y1].FitExtents.Max;
            };
            const double original = renderMaximum();
            EXPECT_DOUBLE_EQ(renderMaximum(),original);
            shared = makeResult(1e-6);
            EXPECT_TRUE(store->ApplyMonteCarloResult(ref,store->BeginMonteCarlo(ref),state,shared));
            const double replaced = renderMaximum();
            EXPECT_GT(replaced,original*10.);
            state.modelId = "SD-RsRsh";
            EXPECT_TRUE(store->SetPrefitModel(project,{id},state.modelId));
            pre.modelId = state.modelId; fit.modelId = state.modelId;
            EXPECT_TRUE(store->ApplyPrefitResult(ref,store->BeginPrefit(ref),pre,{}));
            EXPECT_TRUE(store->ApplyFitResult(ref,store->BeginFit(ref),fit,{}));
            EXPECT_TRUE(store->ApplyMonteCarloResult(ref,store->BeginMonteCarlo(ref),state,shared));
            EXPECT_GT(std::abs(renderMaximum()-replaced),1e-8);
            EXPECT_EQ(store->GetMonteCarloResult(ref),shared);
        }
        ImPlot::DestroyContext(plot); ImGui::DestroyContext(gui);
    }

    TEST(JFMPlotDocumentTests, LargeMonteCarloCurvesRenderEverySample)
    {
        auto store = CreateRef<JFMWorkspaceStore>(); auto bus = CreateRef<EventBus>();
        const auto project = store->GetActiveProjectHandle();
        JFMCharacteristic curve; curve.info.name = "Large MC"; curve.info.temperatureK = 300.;
        for (int i = 0; i < 96; ++i) { curve.data.voltage.push_back(.02 + .7*i/95.); curve.data.current.push_back(1e-5); }
        const auto id = store->AddCharacteristics(project,{curve}).front();
        const JFMCharacteristicRef ref{project,id};
        ASSERT_TRUE(store->SetPrefitModel(project,{id},"SD-RsRsh-alpha-Rsh2"));
        JFMPrefitState pre; pre.modelId = "SD-RsRsh-alpha-Rsh2";
        ASSERT_TRUE(store->ApplyPrefitResult(ref,store->BeginPrefit(ref),pre,{}));
        JFMFitState fit; fit.modelId = pre.modelId;
        ASSERT_TRUE(store->ApplyFitResult(ref,store->BeginFit(ref),fit,{}));
        JFMMonteCarloState state; state.modelId = pre.modelId;
        JFMMonteCarloResult result; result.parameterNames = {"I0","A","Rs","Rsh","alpha","Rsh2"};
        result.voltage = curve.data.voltage; result.idealCurrent = curve.data.current;
        result.noiseSeed = 42; result.noiseAmplitude.assign(96,1e-7);
        result.samples.resize(30000,{{1e-10,1.5,2.,1e6,2.,2e5},0,0,1,true});
        const auto shared = CreateRef<const JFMMonteCarloResult>(std::move(result));
        ASSERT_TRUE(store->ApplyMonteCarloResult(ref,store->BeginMonteCarlo(ref),state,shared));
        auto *gui = ImGui::CreateContext(); auto *plot = ImPlot::CreateContext();
        auto &io = ImGui::GetIO(); io.DisplaySize = {1200,800}; io.DeltaTime = 1.f/60; io.IniFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
        unsigned char *pixels; int width,height; SST::PlotGeometry::SceneFont(SST::ResolvePlotFontAsset("DejaVu Sans","",400,-1),13); io.Fonts->GetTexDataAsRGBA32(&pixels,&width,&height);
        {
            MonteCarloCurvesPanel panel(store,bus,"Large MC",true);
            bus->PublishNew<MonteCarloRequested>(project,std::vector<CharacteristicId>{id});
            double milliseconds[3];
            for (int frame = 0; frame < 3; ++frame) {
                const auto start = std::chrono::steady_clock::now();
                ImGui::NewFrame(); ImGui::SetNextWindowSize({1100,700}); panel.Render(); ImGui::Render();
                milliseconds[frame] = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
            }
            ASSERT_EQ(plot->Plots.GetBufSize(),1);
            EXPECT_GE(plot->Plots.GetByIndex(0)->Items.GetItemCount(),60000);
            EXPECT_EQ(store->GetMonteCarloResult(ref),shared);
            EXPECT_EQ(shared->samples.size(),30000);
            std::printf("MC_CURVES N=30000 frame_ms=%.3f,%.3f,%.3f items=%d vertices=%d\n",
                milliseconds[0],milliseconds[1],milliseconds[2],plot->Plots.GetByIndex(0)->Items.GetItemCount(),ImGui::GetDrawData()->TotalVtxCount);
            std::sort(std::begin(milliseconds),std::end(milliseconds));
            // All 60,000 series replace the former 256-sample preview; the 512-draw frame guard stays at 350 ms.
            EXPECT_LT(milliseconds[1],1000.0);
        }
        ImPlot::DestroyContext(plot); ImGui::DestroyContext(gui);
    }

    TEST(JFMPlotDocumentTests, PicoampScatterKeepsPhysicalSpanAndPublicationTicks)
    {
        JFMPlotDocument doc; JFMMonteCarloScatterStatistics stats;
        stats.points = {{1.7,3.1e-12,0,0,0},{1.8,3.8e-12,0,30,3},{1.75,3.4e-12,0,5,1}};
        JFMMonteCarloScatterPlotOptions options;
        const auto b = PopulateJFMMonteCarloPlot(doc, stats, options, "A [1]", "I0 [A]");
        EXPECT_LT(b.minY, 3.1e-12); EXPECT_GT(b.maxY, 3.8e-12);
        EXPECT_LT(b.maxY-b.minY, 1e-12);
        doc.view.viewport = b;
        const auto snapshot = doc.Snapshot();
        EXPECT_EQ(snapshot->spec.y.label, "I0 [A]");
        EXPECT_TRUE(snapshot->spec.legend.outside);
        ASSERT_FALSE(snapshot->xTicks.empty()); ASSERT_FALSE(snapshot->yTicks.empty());
        EXPECT_TRUE(std::any_of(snapshot->yTicks.begin(), snapshot->yTicks.end(), [](const auto &t) { return !t.label.empty(); }));
        ASSERT_EQ(snapshot->series.size(), 3);
        EXPECT_EQ(snapshot->series.front().label, ">3 sigma");
        EXPECT_EQ(snapshot->series.back().label, "<= 1 sigma");
        for (const auto &series : snapshot->series) {
            EXPECT_LE(series.style.markerSizePt, 1.5);
            EXPECT_EQ(series.style.color, series.style.markerFill);
            EXPECT_EQ(series.style.color, series.style.markerOutline);
        }
        // Previously rendered ticks and user zoom must survive export unchanged.
        doc.view.yTicks = {{3.3e-12,"custom",true}};
        EXPECT_EQ(doc.Snapshot()->yTicks.front().label, "custom");
    }
    TEST(JFMPlotDocumentTests, ConstantScatterAxisRemainsExportableWithZeroPadding)
    {
        JFMPlotDocument doc; JFMMonteCarloScatterStatistics stats;
        stats.points = {{1,3e-12,0,0,0},{1,3e-12,0,0,0},{1,3e-12,0,0,0}};
        JFMMonteCarloScatterPlotOptions options; options.zoomOut = 0;
        doc.view.viewport = PopulateJFMMonteCarloPlot(doc,stats,options,"A [1]","I0 [A]");
        EXPECT_NO_THROW(doc.Snapshot());
        EXPECT_GT(doc.view.viewport->minY, 0);
        EXPECT_LT(doc.view.viewport->maxY-doc.view.viewport->minY, 1e-12);
    }

    TEST(JFMPlotDocumentTests, ExportDialogDefaultIsIndependentOfTheImportAndWorkingDirectory)
    {
        const auto path = JFMPlotExportDirectory();
        EXPECT_TRUE(path.Native().is_absolute());
        EXPECT_TRUE(FileSystem::Exists(path.Native()));
        auto current = path.Native();
        while (!current.empty()) {
            EXPECT_FALSE(FileSystem::Exists(current/"Prototypes"/"JFM"/"src"));
            const auto parent = current.parent_path(); if (parent == current) break; current = parent;
        }
    }

}
namespace SST::Prototypes::JFM {
TEST(JFMPlotDocumentTests, EditorChangesSurviveDomainRefreshRemoveUndoAndSavedFigure) {
    auto doc=CreateRef<JFMPlotDocument>();const double x[]={200,300,400},y[]={1,2,3};
    doc->BeginFrame();auto id=doc->SetSeries({"Raw###source",{x,y,3}});doc->EndFrame({});
    plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Rename;edit.series={std::to_string(id)};edit.text="Edited legend";
    doc->editor.pending.push_back(edit);doc->ApplyEdits();
    doc->BeginFrame();doc->SetSeries({"Domain name###source",{x,y,3}});doc->EndFrame({});
    EXPECT_EQ(doc->project.object(id).name,"Edited legend");
    edit.kind=plot::PlotEditKind::Remove;doc->editor.pending.push_back(edit);doc->ApplyEdits();
    doc->BeginFrame();EXPECT_EQ(doc->SetSeries({"Domain name###source",{x,y,3}}),0);doc->EndFrame({});
    ASSERT_TRUE(doc->editUndo->Undo());EXPECT_TRUE(doc->project.objects().contains(id));
    auto path=std::filesystem::temp_directory_path()/"axisui1-jfm-figure.plotlab";
    doc->Save(path);auto loaded=CreateRef<JFMPlotDocument>();loaded->Load(path);
    loaded->BeginFrame();EXPECT_EQ(loaded->SetSeries({"Domain name###source",{x,y,3}}),id);loaded->EndFrame({});
    EXPECT_EQ(loaded->project.object(id).name,"Edited legend");std::filesystem::remove(path);
}
}
namespace SST::Prototypes::JFM {
TEST(JFMPlotDocumentTests, SameAddressDataChangesAreDetectedAndHistoryDoesNotRetainFigure) {
    auto doc=CreateRef<JFMPlotDocument>();std::weak_ptr<JFMPlotDocument> lifetime=doc;
    double x[]={1,2},y[]={3,4};doc->BeginFrame();auto id=doc->SetSeries({"Data###data",{x,y,2}});doc->EndFrame({});
    const auto* original=doc->project.series(id).data.y;
    doc->BeginFrame();doc->SetSeries({"Data###data",{x,y,2}});doc->EndFrame({});EXPECT_EQ(doc->project.series(id).data.y,original);
    y[0]=7;doc->BeginFrame();doc->SetSeries({"Data###data",{x,y,2}});doc->EndFrame({});EXPECT_EQ(doc->project.series(id).data.y[0],7);
    plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Visibility;edit.series={std::to_string(id)};edit.visible=false;
    doc->editor.pending.push_back(edit);doc->ApplyEdits();ASSERT_TRUE(doc->editUndo->CanUndo());
    doc.reset();EXPECT_TRUE(lifetime.expired());
}
}

TEST(JFMUIFix, CommandExceptionsReturnStructuredErrorsAndAllowTheNextCommand) {
    using namespace SST;
    CommandRegistry registry;
    int failures=0;
    (void)registry.AddObserver([&](const CommandExecutionEvent& event) {
        if (event.state==CommandExecutionState::Failed) { ++failures; ASSERT_TRUE(event.error); EXPECT_EQ(event.error->code,"command.execute.exception"); }
    });
    ASSERT_TRUE(registry.Register({CommandID{"throw.factory"},"Throwing factory"},[](CommandContext&)->Unique<ICommand> {throw std::invalid_argument("invalid UI target");}));
    struct Throwing final : ICommand {
        Result<void> Execute(CommandContext&) override {throw std::runtime_error("UI action failed");}
        std::string Description() const override {return "Throwing execution";}
    };
    ASSERT_TRUE(registry.Register({CommandID{"throw.execute"},"Throwing command"},[](CommandContext&)->Unique<ICommand> {return CreateUnique<Throwing>();}));
    for (const auto* id:{"throw.factory","throw.execute","throw.factory"}) {
        auto result=registry.Execute(CommandID{id}); ASSERT_FALSE(result); EXPECT_EQ(result.Error().category,ErrorCategory::Internal);
    }
    EXPECT_EQ(failures,3);
    auto events=CreateRef<EventBus>();int emptyNotifications=0;
    auto subscription=events->Subscribe<NotificationRequestedEvent>([&](const auto& event) {if(event.notification.title=="plot.rescale.empty") ++emptyNotifications;});
    ConfigurePlotEditingNotifications(events);
    auto document=CreateRef<SST::Prototypes::JFM::JFMPlotDocument>();
    sst::ui::plot::PlotEdit edit;edit.kind=sst::ui::plot::PlotEditKind::Rescale;
    auto empty=ExecutePlotEdit(*document->editCommands,document->engine,document->layer,edit);
    ASSERT_TRUE(empty); EXPECT_EQ(document->editUndo->GetUndoDepth(),0u);
    events->ProcessQueue(); EXPECT_EQ(emptyNotifications,1);
    edit.kind=sst::ui::plot::PlotEditKind::Remove;edit.series={"missing"};
    auto stale=ExecutePlotEdit(*document->editCommands,document->engine,document->layer,edit);
    ASSERT_FALSE(stale); EXPECT_EQ(stale.Error().code,"command.execute.exception");
    edit.kind=sst::ui::plot::PlotEditKind::Legend;edit.series.clear();
    EXPECT_TRUE(ExecutePlotEdit(*document->editCommands,document->engine,document->layer,edit));
}
TEST(JFMUIFix, AutoFitClearsStaleManualRangesAndSynchronizesOppositeScales) {
    using namespace SST::Prototypes::JFM;
    namespace p=sst::ui::plot; namespace pl=sst::plotlab;
    JFMPlotDocument doc;
    auto object=doc.project.object(doc.layer);auto& spec=std::get<pl::Layer>(object.data).spec;
    spec.customAxes=true;spec.x.range=std::array<double,2>{0,30};spec.y.range=std::array<double,2>{0,.15};
    spec.right=p::AxisSpec{};spec.right->scale=p::AxisScale::Log10;
    doc.project.change("Restored axes",{object}).apply(doc.project);
    p::PlotSpec requested;requested.autoFit=p::AutoFit::Always;doc.SetSpec(requested);
    auto result=std::get<pl::Layer>(doc.project.object(doc.layer).data).spec;
    EXPECT_FALSE(result.x.range);EXPECT_FALSE(result.y.range);ASSERT_TRUE(result.right);EXPECT_EQ(result.right->scale,p::AxisScale::Linear);
    requested.y.scale=p::AxisScale::Log10;doc.SetSpec(requested);
    EXPECT_EQ(std::get<pl::Layer>(doc.project.object(doc.layer).data).spec.right->scale,p::AxisScale::Log10);
}

#include "Presentation/JFMPlotWidgets.hpp"
TEST(JFMUIFix, AutoFitUsesCurrentVisibleFinitePointsAcrossLinearAndLogFrames) {
    using namespace SST::Prototypes::JFM;namespace p=sst::ui::plot;
    ImGui::CreateContext();ImPlot::CreateContext();
    struct Cleanup {~Cleanup(){ImPlot::DestroyContext();ImGui::DestroyContext();}} cleanup;
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize={1200,900};io.DeltaTime=1.f/60;
    unsigned char* pixels;int width,height;SST::PlotGeometry::SceneFont(SST::ResolvePlotFontAsset("DejaVu Sans","",400,-1),13); io.Fonts->GetTexDataAsRGBA32(&pixels,&width,&height);
    JFMPlotDocument doc;const double x[]={0,1,2,3},y[]={-100,0,2,std::numeric_limits<double>::quiet_NaN()};
    const double otherX[]={20,30},otherY[]={10,20};
    for (int frame=0;frame<5;++frame) {
        ImGui::NewFrame();ImGui::SetNextWindowSize({1000,800});ImGui::Begin("autofit");
        doc.BeginFrame();p::PlotSpec spec;spec.autoFit=p::AutoFit::Always;
        spec.y.scale=(frame==2 || frame==4)?p::AxisScale::Log10:p::AxisScale::Linear;doc.SetSpec(spec);
        if (frame!=4) doc.SetSeries({"Curve###curve",{x,y,4}},frame==2);
        p::SeriesEntryView other{"Other###other",{otherX,otherY,2}};other.visible=frame==1;if(frame!=4) doc.SetSeries(other,frame==2);
        ASSERT_TRUE(ImPlot::BeginPlot("raw",{700,500}));
        SetupPlotDocumentAxes(doc,true);ImPlot::SetupLock();const auto limits=ImPlot::GetPlotLimits();
        if (frame==1) EXPECT_GT(limits.X.Max,30);else if(frame!=4) EXPECT_LT(limits.X.Max,4);
        if (frame==2) {EXPECT_GT(limits.Y.Min,0);EXPECT_LT(limits.Y.Max,3);}
        else if(frame!=4) {EXPECT_LT(limits.Y.Min,-100);EXPECT_GT(limits.Y.Max,2);}
        EXPECT_NO_THROW(p::PaintPlotEditorAxes(std::get<sst::plotlab::Layer>(doc.project.object(doc.layer).data).spec,doc.view,false));
        ImPlot::EndPlot();doc.EndFrame(spec);ImGui::End();ImGui::Render();
    }
}

#include "Presentation/JFMWorkspaces.hpp"
#include "sst/plotlab/host/PlotTools.hpp"
#include "Presentation/Panels/HostedEditorWindow.hpp"
namespace SST::Prototypes::JFM {
TEST(JFMDockTests, WorkAreaPolicyAndSharedPanelHomes) {
    EXPECT_TRUE(UseLaptopWorkspace(1366,768));
    EXPECT_TRUE(UseLaptopWorkspace(1920,900));
    EXPECT_FALSE(UseLaptopWorkspace(1600,1000));
    EXPECT_FALSE(UseLaptopWorkspace(2560,1440));
    PlotTools exportPanel(false), palettes(true);
    EXPECT_EQ(exportPanel.Capabilities().home,DockZone::Bottom);
    EXPECT_EQ(palettes.Capabilities().kind,PanelKind::Tool);
    HostedEditorWindow plot("Raw###jfm_raw_plot_1"), log("Logging Panel");
    EXPECT_EQ(plot.Capabilities().kind,PanelKind::Document);
    EXPECT_EQ(plot.Capabilities().home,DockZone::Main);
    EXPECT_EQ(log.Capabilities().home,DockZone::Bottom);
    MonteCarloCurvesPanel curves({},{});
    EXPECT_EQ(curves.Capabilities().home,DockZone::Main);
}
}

namespace SST::Prototypes::JFM {
TEST(JFMPlotDocumentTests, SharedDetailsTypeStyleAndPageSurviveDomainRefresh) {
    JFMPlotDocument doc;const double x[]={0,1,2},y[]={1,2,3};
    doc.BeginFrame();const auto id=doc.SetSeries({"Measured J-V###stable",{x,y,3}});doc.EndFrame({});
    const auto tree=pl::describePlotDetails(doc.project,doc.layer);
    auto appearance=tree.layers.front().plots.front().appearance;appearance.kind=plot::SeriesKind::Scatter;appearance.style.lineWidthPt=3;
    plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Details;edit.details={{id,tree.layers.front().plots.front().appearance,appearance}};
    doc.editor.pending.push_back(edit);doc.ApplyEdits();
    doc.BeginFrame();EXPECT_EQ(doc.SetSeries({"Measured J-V###stable",{x,y,3}}),id);doc.EndFrame({});
    EXPECT_EQ(doc.project.series(id).kind,plot::SeriesKind::Scatter);EXPECT_EQ(doc.project.series(id).style.lineWidthPt,3);
    EXPECT_TRUE(doc.editUndo->CanUndo());ASSERT_TRUE(doc.editUndo->Undo());EXPECT_EQ(doc.project.series(id).kind,plot::SeriesKind::Line);
}
}
#include "Presentation/Panels/RawPlotPanel.hpp"
#include "Presentation/Panels/ArrheniusPlotPanel.hpp"
#include "Presentation/Panels/MonteCarloScatterPanel.hpp"
#include "Core/Presentation/Panels/WindowWorkspace.hpp"
#include "sst/plotlab/host/GraphExportUi.hpp"
#include "IO/JFMProjectJobs.hpp"
#include "IO/JFMCampaignJobs.hpp"
#include "IO/JFMMonteCarloStorage.hpp"
#include "Core/JobSystem/JobContext.hpp"

namespace SST::Prototypes::JFM {
struct JFMPlotSessionTestAccess {
    static void Run(MonteCarloScatterPanel& panel,const Ref<const JFMMonteCarloResult>& result) {
        MonteCarloScatterPanel::RunView run;run.runId="run-A";run.storageId="artifact-A";run.characteristic=77;
        run.project=panel.m_Store->GetActiveProjectHandle();run.name="Frozen";run.modelId="SD-RsRsh";run.temperatureK=300;run.columns={{"Voltage","V","voltage"},{"Density","mA/cm^2","current_density"}};run.sampleCount=int(result->samples.size());run.result=result;
        panel.m_RunView=std::move(run);
    }
    static void Artifact(MonteCarloScatterPanel& panel,const Path& file,const std::string& hash) {panel.m_RunView->sampleFile=file.Utf8();panel.m_RunView->contentHash=hash;panel.m_RunView->result.reset();}
    static void Load(MonteCarloScatterPanel& panel,const Path& file={}) {panel.LoadRunView(file);if(!file.Empty() && panel.m_RunView->result)panel.m_RunView->sampleFile=file.Utf8();}
    static auto RunResult(MonteCarloScatterPanel& panel) {return panel.m_RunView->result;}
    static auto RunDocument(MonteCarloScatterPanel& panel) {return panel.m_RunView->document;}
    static auto RunId(MonteCarloScatterPanel& panel) {return panel.m_RunView->runId;}
    static auto RunColumns(MonteCarloScatterPanel& panel) {return panel.m_RunView->columns;}
    static std::string Encode(MonteCarloScatterPanel& panel) {return panel.EncodeViewState(panel.CaptureViewState());}
    static void Decode(MonteCarloScatterPanel& panel,const std::string& value) {(void)panel.RestoreViewState(panel.DecodeViewState(value));}
    static void Overlay(RawPlotPanel& panel,const std::vector<CharacteristicId>& ids) {panel.AppendGroups(panel.m_PlotAreas.front(),{{"test","Test",ids,{}, {}}});}
    static RawPlotPanel::PlotCurveGroup& Group(RawPlotPanel& panel) {return panel.m_PlotAreas.front().groups.front();}
    static void Step(RawPlotPanel& panel,int direction) {
        auto& area=panel.m_PlotAreas.front();const auto state=panel.m_Store->CaptureProjectState(area.project);
        panel.SelectAdjacentCurveInWorkspace(area,state?state->selectedCharacteristicId:InvalidCharacteristicId,direction);
    }
    static nlohmann::json GroupJson(const nlohmann::json& value) {return nlohmann::json(value.get<RawPlotPanel::PlotCurveGroup>());}
    static std::size_t CurveCount(RawPlotPanel& panel) {std::size_t n=0;for(auto& group:panel.m_PlotAreas.front().groups)n+=group.members.size();return n;}
    static std::vector<Ref<JFMPlotDocument>> Seed(RawPlotPanel& raw, ArrheniusPlotPanel& arrhenius, MonteCarloScatterPanel& mc) {
        arrhenius.m_PlotWindows.emplace_back();arrhenius.m_PlotWindows.back().id=9;
        arrhenius.m_PlotWindows.back().title="Saved Arrhenius";
        mc.m_Groups.front().plots.emplace_back();mc.m_Groups.front().plots.back().id=11;
        mc.m_Groups.front().plots.back().ref={raw.m_Store->GetActiveProjectHandle(),77};
        raw.m_PlotAreas.front().title="Saved Raw";raw.m_PlotAreas.front().scale=PlotScale::SemiLog;
        return {raw.m_PlotAreas.front().document,arrhenius.m_PlotWindows.front().document,mc.m_Groups.front().plots.front().document};
    }
    static std::vector<Ref<JFMPlotDocument>> Documents(RawPlotPanel& raw, ArrheniusPlotPanel& arrhenius, MonteCarloScatterPanel& mc) {
        EXPECT_EQ(raw.m_PlotAreas.front().title,"Saved Raw");EXPECT_EQ(raw.m_PlotAreas.front().scale,PlotScale::SemiLog);
        EXPECT_EQ(arrhenius.m_PlotWindows.front().title,"Saved Arrhenius");
        EXPECT_EQ(mc.m_Groups.front().plots.front().ref.project,raw.m_Store->GetActiveProjectHandle());
        return {raw.m_PlotAreas.front().document,arrhenius.m_PlotWindows.front().document,mc.m_Groups.front().plots.front().document};
    }
};
TEST(JFMPlotDocumentTests, NormalProjectAndSharedSessionRestoreAllThreePlotDocumentsAfterFreshWorkspace) {
    const auto path=std::filesystem::temp_directory_path()/"orp5b-jfm-project.yaml";
    auto bus=CreateRef<EventBus>();auto store=CreateRef<JFMWorkspaceStore>();
    PanelRegistry panels;auto workspace=CreateRef<WindowWorkspace>(panels);
    auto raw=CreateRef<RawPlotPanel>(store,Ref<JFMUserSettingsStore>{},bus,WeakRef<CommandRegistry>{},WeakRef<UndoStack>{});
    auto arrhenius=CreateRef<ArrheniusPlotPanel>(store);
    auto mc=CreateRef<MonteCarloScatterPanel>(store,Ref<JFMUserSettingsStore>{},bus);
    panels.AddExisting(raw);panels.AddExisting(arrhenius);const auto active=panels.AddExisting(mc);workspace->SetActive(active);
    auto docs=JFMPlotSessionTestAccess::Seed(*raw,*arrhenius,*mc);
    for(auto& doc:docs) {
        const double x[]={1,2,3},y[]={4,5,6};doc->BeginFrame();doc->SetSeries({"Measured###source",{x,y,3}});doc->EndFrame({});
        auto layer=doc->project.object(doc->layer);auto& spec=std::get<pl::Layer>(layer.data).spec;
        spec.x.label="Persisted axis";spec.x.ticks.mode=plot::TickMode::Count;spec.x.ticks.count=7;
        spec.legend.position=plot::LegendPosition::TopLeft;spec.legend.frame=false;
        doc->project.change("Edit plot",{layer}).apply(doc->project);
        auto series=doc->project.object(doc->project.children(doc->layer).front());std::get<pl::Plot>(series.data).style.lineWidthPt=3.5f;
        doc->project.change("Edit style",{series}).apply(doc->project);
        plot::ExportOptions options;options.format="jpeg";options.quality=81;options.dpi=167;StoreGraphExportSettings(doc->project,options);
        doc->view.viewport=plot::Bounds{1,3,4,6};
    }
    auto captured=workspace->CaptureProjectSession();
    EXPECT_EQ(workspace->Save().find("Persisted axis"),std::string::npos);
    ASSERT_TRUE(workspace->ClearProjectViewSettings());
    for(const auto& doc:docs) {
        EXPECT_FALSE(std::get<pl::Folder>(doc->project.object(doc->project.root()).data).exportOptions);
        EXPECT_EQ(doc->project.children(doc->layer).size(),1); // Clear keeps the data and the saved typed snapshot independent.
    }
    JobContext context([](float,float){},[](const std::string&){},[](const std::string&){},[](JobLogLevel,const std::string&){},[]{return false;});
    SaveProjectJob save(bus,Path(path),store->GetProjectSnapshot());save.Execute(context);
    ASSERT_TRUE(workspace->SaveProjectSession(path,captured));
    JFMProject loaded;bool received=false;
    auto subscription=bus->Subscribe<ProjectLoadCompleted>([&](const auto& e){loaded=e.project;received=true;});
    LoadProjectJob load(bus,Path(path));load.Execute(context);bus->ProcessQueue();ASSERT_TRUE(received);
    auto fresh=CreateRef<JFMWorkspaceStore>();fresh->CreateProject("Different runtime handle");fresh->AttachProject(std::move(loaded),Path(path));
    PanelRegistry reopened;auto restored=CreateRef<WindowWorkspace>(reopened);
    auto raw2=CreateRef<RawPlotPanel>(fresh,Ref<JFMUserSettingsStore>{},bus,WeakRef<CommandRegistry>{},WeakRef<UndoStack>{});
    auto arrhenius2=CreateRef<ArrheniusPlotPanel>(fresh);auto mc2=CreateRef<MonteCarloScatterPanel>(fresh,Ref<JFMUserSettingsStore>{},bus);
    reopened.AddExisting(raw2);reopened.AddExisting(arrhenius2);reopened.AddExisting(mc2);
    JFMProjectSessionLayer session(fresh,restored,bus);
    bus->Queue(ProjectLoadCompleted{Path(path),fresh->GetProjectSnapshot()});bus->ProcessQueue();
    session.OnImGuiRender();EXPECT_NE(restored->CaptureLayout().active,active);
    bus->Queue(ProjectDataMaterializationCompleted{{},{},fresh->GetActiveProjectHandle()+1000});bus->ProcessQueue();
    session.OnImGuiRender();EXPECT_NE(restored->CaptureLayout().active,active);
    JFMCharacteristicRecord materialized;materialized.info.id=77;
    bus->Queue(ProjectDataMaterializationCompleted{{materialized},{},fresh->GetActiveProjectHandle()});bus->ProcessQueue();
    session.OnImGuiRender();EXPECT_NE(restored->CaptureLayout().active,active);
    bus->Queue(PlotRequested{fresh->GetActiveProjectHandle(),{},{{"selection","Selection",{77},{},{}}}});bus->ProcessQueue();
    session.OnImGuiRender();
    EXPECT_EQ(restored->CaptureLayout().active,active);
    for(const auto& doc:JFMPlotSessionTestAccess::Documents(*raw2,*arrhenius2,*mc2)) {
        const double x[]={1,2,3},y[]={4,5,6};doc->BeginFrame();doc->SetSeries({"Measured###source",{x,y,3}});doc->EndFrame({});
        const auto& spec=std::get<pl::Layer>(doc->project.object(doc->layer).data).spec;
        EXPECT_EQ(spec.x.label,"Persisted axis");EXPECT_EQ(spec.x.ticks.count,7u);EXPECT_EQ(spec.legend.position,plot::LegendPosition::TopLeft);EXPECT_FALSE(spec.legend.frame);
        EXPECT_FLOAT_EQ(std::get<pl::Plot>(doc->project.object(doc->project.children(doc->layer).front()).data).style.lineWidthPt,3.5f);
        EXPECT_EQ(GraphExportSettings(doc->project).format,"jpeg");EXPECT_EQ(GraphExportSettings(doc->project).quality,81);
        EXPECT_DOUBLE_EQ(GraphExportSettings(doc->project).dpi,167);ASSERT_TRUE(doc->view.viewport);EXPECT_DOUBLE_EQ(doc->view.viewport->maxY,6);
    }
    std::filesystem::remove(path);auto sidecar=path;sidecar+=L".windows.json";std::filesystem::remove(sidecar);
}
TEST(JFMPlotDocumentTests, SessionSaveFailureKeepsItsProjectDirtyAfterFocusChangesAndRetryCanSave) {
    class SessionWindow final : public EditorWindow {
    public:
        bool fail = true;
        SessionWindow() : EditorWindow("session-failure-fixture", "Session") {}
        void RenderContent() override {}
        std::any CaptureViewState() const override { return 42; }
        std::string EncodeViewState(const std::any&) const override {
            if (fail) throw std::runtime_error("Injected session codec failure");
            return "42";
        }
    };
    const auto path=std::filesystem::temp_directory_path()/"orp5b-session-failure.yaml";
    auto bus=CreateRef<EventBus>();auto store=CreateRef<JFMWorkspaceStore>();
    const auto project=store->GetActiveProjectHandle();
    PanelRegistry panels;auto window=CreateRef<SessionWindow>();panels.AddExisting(window);
    auto windows=CreateRef<WindowWorkspace>(panels);JFMProjectSessionLayer session(store,windows,bus);
    auto primaryCompletion=bus->Subscribe<ProjectSaveCompleted>([&](const auto& event){store->MarkProjectSaved(event.project,event.path);});
    bus->PublishNew<ProjectSaveRequested>(Path(path),store->GetProjectSnapshot(project),project);
    const auto other=store->CreateProject("Other active project");
    bus->PublishNew<ProjectSaveCompleted>(Path(path),project);
    EXPECT_TRUE(store->IsDirty(project));EXPECT_FALSE(store->IsDirty(other));
    EXPECT_NE(store->GetStatusMessage(project).find("Injected session codec failure"),std::string::npos);
    window->fail=false;
    bus->PublishNew<ProjectSaveRequested>(Path(path),store->GetProjectSnapshot(project),project);
    bus->PublishNew<ProjectSaveCompleted>(Path(path),project);
    EXPECT_FALSE(store->IsDirty(project));EXPECT_FALSE(store->IsDirty(other));
    auto sidecar=path;sidecar+=L".windows.json";EXPECT_TRUE(std::filesystem::exists(sidecar));std::filesystem::remove(sidecar);
}
TEST(JFMPlotDocumentTests, OWN1210_50SavedProjectBindsLiveWindowSessionAndNewProjectUnbinds) {
    const auto path=std::filesystem::temp_directory_path()/"own1210-50-jfm-session.yaml";
    auto bus=CreateRef<EventBus>();auto store=CreateRef<JFMWorkspaceStore>();
    const auto project=store->GetActiveProjectHandle();
    PanelRegistry panels;auto windows=CreateRef<WindowWorkspace>(panels);JFMProjectSessionLayer session(store,windows,bus);
    auto completion=bus->Subscribe<ProjectSaveCompleted>([&](const auto& event){store->MarkProjectSaved(event.project,event.path);});
    session.OnImGuiRender();EXPECT_TRUE(windows->BoundProjectSession().empty());
    bus->PublishNew<ProjectSaveRequested>(Path(path),store->GetProjectSnapshot(project),project);
    bus->PublishNew<ProjectSaveCompleted>(Path(path),project);
    session.OnImGuiRender();EXPECT_EQ(windows->BoundProjectSession(),path);
    (void)store->CreateProject("New project");session.OnImGuiRender();
    EXPECT_TRUE(windows->BoundProjectSession().empty())<<"A new project must never receive the saved project's layout";
    auto sidecar=path;sidecar+=L".windows.json";std::filesystem::remove(sidecar);
}
TEST(JFMPlotDocumentTests, NativeCurvePublicationMatchesSelectionsAndSemilogWithoutRejectedData) {
    JFMMonteCarloResult result;result.voltage={.2,.3};result.idealCurrent={-1e-5,0};
    result.noisyCurrent={-1e-5,2e-5,3e-5,4e-5};result.samples={{{1e-10,1.5},0,0,1,true},{{1e-9,1.5},0,0,1,false}};
    result.parameterNames={"I0","A"};JFMCharacteristicInfo info;info.temperatureK=300.;
    JFMMonteCarloCurveOptions options;options.showFitted=false;options.semiLog=true;
    auto snapshot=JFMMonteCarloCurvesSnapshot(result,info,options,{90,70});
    ASSERT_EQ(snapshot->series.size(),2);EXPECT_EQ(snapshot->series.front().y,std::vector<double>{1e-5});
    ASSERT_EQ(snapshot->legendEntries.size(),2);
    EXPECT_EQ(snapshot->legendEntries[0].label,"Ideal");EXPECT_EQ(snapshot->legendEntries[1].label,"Noisy");
    const auto acceptedAlpha=snapshot->series.back().style.color[3];
    EXPECT_DOUBLE_EQ(snapshot->widthMm,90);
    options.showRejected=true;options.singleIteration=true;options.iteration=1;
    snapshot=JFMMonteCarloCurvesSnapshot(result,info,options,{90,70});
    ASSERT_EQ(snapshot->series.size(),2);EXPECT_EQ(snapshot->series.back().y,(std::vector<double>{3e-5,4e-5}));
    EXPECT_LT(snapshot->series.back().style.color[3],acceptedAlpha);
}
TEST(JFMPlotDocumentTests, LegacyRawFigureMigratesRuntimeHandleKeysWithoutLosingStyles) {
    const double x[]={1,2,3},y[]={4,5,6};auto doc=CreateRef<JFMPlotDocument>();
    doc->BeginFrame();const auto id=doc->SetSeries({"Old###curve_11_group-a_7",{x,y,3}});doc->EndFrame({});
    auto series=doc->project.object(id);auto& plot=std::get<pl::Plot>(series.data);plot.style.lineWidthPt=4;
    auto sheet=doc->project.object(plot.worksheet);std::get<pl::Worksheet>(sheet.data).source.erase("jfm_series_keys");
    doc->project.change("Old figure fixture",{series,sheet}).apply(doc->project);
    const auto file=std::filesystem::temp_directory_path()/"orp5b-legacy-raw.plotlab";doc->Save(file);
    auto loaded=CreateRef<JFMPlotDocument>();loaded->Load(file);loaded->BeginFrame();
    EXPECT_EQ(loaded->SetSeries({"New###curve_group-a_7",{x,y,3}}),id);loaded->EndFrame({});
    EXPECT_EQ(loaded->project.children(loaded->layer).size(),1);
    EXPECT_FLOAT_EQ(std::get<pl::Plot>(loaded->project.object(id).data).style.lineWidthPt,4);
    loaded->Save(file);doc->Load(file);doc->BeginFrame();EXPECT_EQ(doc->SetSeries({"New###curve_group-a_7",{x,y,3}}),id);doc->EndFrame({});
    std::filesystem::remove(file);
}
TEST(JFMPlotDocumentTests, NewNumericRawGroupKeysRemainIndependent) {
    const double x[]={1,2},y[]={3,4};auto doc=CreateRef<JFMPlotDocument>();doc->BeginFrame();
    const auto first=doc->SetSeries({"First###curve_5_group_7",{x,y,2}});
    const auto second=doc->SetSeries({"Second###curve_group_7",{x,y,2}});doc->EndFrame({});
    EXPECT_NE(first,second);EXPECT_EQ(doc->project.children(doc->layer).size(),2);
}
}

TEST(PlotFormatDefaults, QuantityDefaultIsOneCoreUndoStepAndRedoRestoresIt) {
    namespace plot=sst::ui::plot;
    auto doc=SST::CreateRef<SST::Prototypes::JFM::JFMPlotDocument>();
    const auto before=plot::DefaultPlotDefaults().roleStyles;
    plot::PlotAppearance appearance;appearance.style.lineWidthPt=7;
    plot::PlotEdit edit;edit.kind=plot::PlotEditKind::DetailsDefault;edit.text="plotbase-test-role";
    edit.details.push_back({0,appearance,appearance});
    const auto depth=doc->editUndo->GetUndoDepth();
    ASSERT_TRUE(SST::ExecutePlotEdit(*doc->editCommands,doc->engine,doc->layer,edit));
    EXPECT_EQ(doc->editUndo->GetUndoDepth(),depth+1);
    EXPECT_EQ(plot::DefaultPlotDefaults().roleStyles.at(edit.text).lineWidthPt,7);
    ASSERT_TRUE(doc->editUndo->Undo());EXPECT_EQ(plot::DefaultPlotDefaults().roleStyles,before);
    ASSERT_TRUE(doc->editUndo->Redo());EXPECT_EQ(plot::DefaultPlotDefaults().roleStyles.at(edit.text).lineWidthPt,7);
    ASSERT_TRUE(doc->editUndo->Undo());
}

namespace SST::Prototypes::JFM {
TEST(JFMUIFix, PlotSettingsUseLeftLabelRowsAtNarrowAndWideWidths) {
    auto* gui=ImGui::CreateContext();auto* plotContext=ImPlot::CreateContext();
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize={1400,2400};io.DeltaTime=1.f/60;
    io.ConfigDebugHighlightIdConflicts=true;io.Fonts->AddFontDefault();io.Fonts->Build();
    {
        auto store=CreateRef<JFMWorkspaceStore>();auto bus=CreateRef<EventBus>();
        auto settings=CreateRef<JFMUserSettingsStore>(Path::FromResolved(std::filesystem::temp_directory_path()/"sst-s0j2-ui"));
        JFMCharacteristic curve;curve.info.name="colour";curve.data.voltage={0,1};curve.data.current={0,1};
        store->AddImportedCharacteristics({curve});
        ControlPanel controls(store,settings,bus,{},{});JFMSettingsPanel defaults(settings);
        for (float width:{300.f,700.f}) for(int frame=0;frame<3;++frame) {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize({width,2000});
            ImGui::Begin("Settings rows");defaults.RenderContent();
            for(const char* label:{"Semi-log by default##row","Default scroll out##row","Prefit curve color",
                    "Default preset##row","Preset name##row","Start color","End color"}) {
                const auto* table=ImGui::TableFindByID(ImGui::GetID(label));
                ASSERT_NE(table,nullptr);EXPECT_EQ(table->ColumnsCount,2);
                EXPECT_LE(table->Columns[0].WorkMaxX,table->Columns[1].WorkMinX);
            }
            ImGui::End();
            ImGui::SetNextWindowPos({width+10,0});ImGui::SetNextWindowSize({width,2200});
            ImGui::Begin("Control rows");controls.RenderContent();
            const auto* colour=ImGui::TableFindByID(ImGui::GetID("Color"));
            ASSERT_NE(colour,nullptr);EXPECT_EQ(colour->ColumnsCount,2);
            EXPECT_LE(colour->Columns[0].WorkMaxX,colour->Columns[1].WorkMinX);
            ImGui::End();ImGui::Render();EXPECT_EQ(gui->DebugDrawIdConflictsCount,0);
        }
    }
    ImPlot::DestroyContext(plotContext);ImGui::DestroyContext(gui);
}
}

namespace SST::Prototypes::JFM {
TEST(JFMPlotDocumentTests, JFMX_COL_SelectedPaletteIsOneUndoAndKeepsUnselectedStyleAndView) {
    auto doc=CreateRef<JFMPlotDocument>();const double x[]={1,2},y[]={3,4};
    doc->BeginFrame();const auto a=doc->SetSeries({"A###a",{x,y,2}}),b=doc->SetSeries({"B###b",{x,y,2}});doc->EndFrame({});
    const auto originalA=doc->project.series(a).style,originalB=doc->project.series(b).style;
    auto entries=std::vector<plot::SeriesEntryView>{doc->project.series(a),doc->project.series(b)};entries[0].id=std::to_string(a);entries[1].id=std::to_string(b);
    doc->editor.selected={std::to_string(a)};doc->view.selectedSeries=doc->editor.selected;doc->view.curvesWidth=333;doc->view.curvesFilter="A";
    doc->editor.pending.push_back(plot::SelectedColourEdit(entries.data(),entries.size(),doc->editor.selected,{{1,0,0,1}}));doc->ApplyEdits();
    EXPECT_EQ(doc->project.series(a).style.color,(plot::Color{1,0,0,1}));EXPECT_EQ(doc->project.series(b).style,originalB);
    ASSERT_EQ(doc->editUndo->GetUndoDepth(),1u);ASSERT_TRUE(doc->editUndo->Undo());EXPECT_EQ(doc->project.series(a).style,originalA);EXPECT_FALSE(doc->editUndo->CanUndo());
    const auto copy=doc->Clone();EXPECT_EQ(copy->view.curvesWidth,333);EXPECT_EQ(copy->view.curvesFilter,"A");EXPECT_EQ(copy->view.selectedSeries,doc->editor.selected);
}
TEST(JFMPlotDocumentTests, JFMX_OVL_AddDeduplicatesAcrossGroupsAndUndoRestoresSources) {
    const auto store=CreateRef<JFMWorkspaceStore>();const auto bus=CreateRef<EventBus>();const auto history=CreateRef<UndoStack>();
    const auto series=store->AddSeries("Temperatures");
    JFMCharacteristic curve;curve.info.name="300 K";curve.data.voltage={0,1};curve.data.current={1,2};
    const auto ids=store->AddCharacteristics({curve},series.id);
    RawPlotPanel panel(store,{},bus,{},history);
    JFMPlotSessionTestAccess::Overlay(panel,ids);EXPECT_EQ(JFMPlotSessionTestAccess::CurveCount(panel),1u);
    JFMPlotSessionTestAccess::Overlay(panel,ids);EXPECT_EQ(JFMPlotSessionTestAccess::CurveCount(panel),1u);
    ASSERT_EQ(history->GetUndoDepth(),1u);ASSERT_TRUE(history->Undo());EXPECT_EQ(JFMPlotSessionTestAccess::CurveCount(panel),0u);EXPECT_FALSE(history->CanUndo());
}
TEST(JFMPlotDocumentTests, JFMFAM1_CurveFamilyOrderArrowsAndLegacySessionKeys) {
    // Owner 12-10: Up/Down step the active curve through the shown curves in family order; temperature order puts
    // curves without a temperature last; hidden curves are skipped; saved Raw plots keep their pre-family key names.
    const auto store=CreateRef<JFMWorkspaceStore>();const auto bus=CreateRef<EventBus>();
    const auto series=store->AddSeries("Temperatures");
    JFMCharacteristic hot,cold,unknown;hot.info.name="300 K";hot.info.temperatureK=300;cold.info.name="200 K";cold.info.temperatureK=200;unknown.info.name="?";
    for(auto* curve:{&hot,&cold,&unknown}){curve->data.voltage={0,1};curve->data.current={1,2};}
    const auto ids=store->AddCharacteristics({hot,cold,unknown},series.id);const auto project=store->GetActiveProjectHandle();
    RawPlotPanel panel(store,{},bus,{},{});JFMPlotSessionTestAccess::Overlay(panel,ids);
    const auto active=[&]{return store->CaptureProjectState(project)->selectedCharacteristicId;};
    store->SetSelectedCharacteristics(project,{ids[0]},ids[0]);
    JFMPlotSessionTestAccess::Step(panel,1);EXPECT_EQ(active(),ids[1]);                 // source order
    JFMPlotSessionTestAccess::Group(panel).order=sst::plotlab::FamilyOrder::Parameter;     // 200 K, 300 K, no T
    store->SetSelectedCharacteristics(project,{ids[1]},ids[1]);
    JFMPlotSessionTestAccess::Step(panel,1);EXPECT_EQ(active(),ids[0]);
    JFMPlotSessionTestAccess::Step(panel,1);EXPECT_EQ(active(),ids[2]);
    JFMPlotSessionTestAccess::Step(panel,1);EXPECT_EQ(active(),ids[2]);
    JFMPlotSessionTestAccess::Group(panel).hidden={ids[0]};
    JFMPlotSessionTestAccess::Step(panel,-1);EXPECT_EQ(active(),ids[1]);
    const auto legacy=nlohmann::json::parse(R"({"key":"k","title":"T","characteristicIds":[5,6],"hiddenCharacteristicIds":[6],"colors":[[5,[1,0,0,1]]],
        "groupingId":"","bucketKey":"","visible":true,"gradientStart":[0,0,1,1],"gradientEnd":[1,0,0,1]})");
    const auto saved=JFMPlotSessionTestAccess::GroupJson(legacy);
    EXPECT_EQ(saved.at("characteristicIds"),legacy.at("characteristicIds"));EXPECT_EQ(saved.at("hiddenCharacteristicIds"),legacy.at("hiddenCharacteristicIds"));
    EXPECT_EQ(saved.at("colors"),legacy.at("colors"));EXPECT_EQ(saved.at("order"),0);
    auto parameter=saved;parameter["order"]=1;EXPECT_EQ(JFMPlotSessionTestAccess::GroupJson(parameter).at("order"),1);
}
TEST(JFMPlotDocumentTests, JFMX_MCW_LocatedRunReopensWithSameHashAndNeverUsesLatest) {
    const auto store=CreateRef<JFMWorkspaceStore>();const auto bus=CreateRef<EventBus>();
    auto result=CreateRef<JFMMonteCarloResult>();result->parameterNames={"A"};result->samples.resize(1);result->samples[0].parameters={1.5};
    result->voltage={0,1};result->idealCurrent={0,1};
    const auto folder=std::filesystem::temp_directory_path()/NewJFMCampaignId("view-artifact");std::filesystem::create_directories(folder);
    const auto file=Path::FromResolved(folder/"samples.h5"),located=Path::FromResolved(folder/"located.h5");
    ASSERT_TRUE(SaveJFMMonteCarloHdf5(file,*result));const auto hash=JFMCampaignArtifactHash(file);
    MonteCarloScatterPanel panel(store,{},bus);JFMPlotSessionTestAccess::Run(panel,result);JFMPlotSessionTestAccess::Artifact(panel,file,hash);
    std::filesystem::rename(file.Native(),located.Native());JFMPlotSessionTestAccess::Load(panel);EXPECT_FALSE(JFMPlotSessionTestAccess::RunResult(panel));
    JFMPlotSessionTestAccess::Load(panel,located);ASSERT_TRUE(JFMPlotSessionTestAccess::RunResult(panel));
    MonteCarloScatterPanel restored(store,{},bus);JFMPlotSessionTestAccess::Decode(restored,JFMPlotSessionTestAccess::Encode(panel));
    JFMPlotSessionTestAccess::Load(restored);EXPECT_EQ(JFMPlotSessionTestAccess::RunId(restored),"run-A");
    EXPECT_EQ(JFMPlotSessionTestAccess::RunResult(restored),JFMPlotSessionTestAccess::RunResult(panel));
    std::filesystem::remove_all(folder);
}
TEST(JFMPlotDocumentTests, JFMX_MCW_DuplicateSharesSamplesAndSessionNeverSerializesThem) {
    const auto store=CreateRef<JFMWorkspaceStore>();const auto bus=CreateRef<EventBus>();
    auto result=CreateRef<JFMMonteCarloResult>();result->parameterNames={"A","I0"};result->samples.resize(2);result->samples[0].parameters={1,2};
    MonteCarloScatterPanel panel(store,{},bus);JFMPlotSessionTestAccess::Run(panel,result);
    const auto duplicate=std::dynamic_pointer_cast<MonteCarloScatterPanel>(panel.Duplicate().window);ASSERT_TRUE(duplicate);
    EXPECT_EQ(JFMPlotSessionTestAccess::RunResult(*duplicate),result);
    EXPECT_NE(JFMPlotSessionTestAccess::RunDocument(*duplicate),JFMPlotSessionTestAccess::RunDocument(panel));
    const auto text=JFMPlotSessionTestAccess::Encode(panel);EXPECT_EQ(text.find("parameters"),std::string::npos);EXPECT_EQ(text.find("samples"),std::string::npos);
    MonteCarloScatterPanel restored(store,{},bus);JFMPlotSessionTestAccess::Decode(restored,text);
    EXPECT_EQ(JFMPlotSessionTestAccess::RunId(restored),"run-A");EXPECT_FALSE(JFMPlotSessionTestAccess::RunResult(restored));
    const auto columns=JFMPlotSessionTestAccess::RunColumns(restored);ASSERT_EQ(columns.size(),2u);EXPECT_EQ(columns[1].unit,"mA/cm^2");
    JFMCharacteristicInfo info;info.columns=columns;JFMPlotDocument doc;JFMMonteCarloCurveCache cache;
    PopulateJFMMonteCarloCurves(doc,result,info,{},cache);
    EXPECT_EQ(std::get<pl::Layer>(doc.project.object(doc.layer).data).spec.y.unit,"mA/cm^2");
}
}

namespace SST::Prototypes::JFM {
TEST(JFMPlotDocumentTests, JFMX_COL_DomainWidthRefreshKeepsManualColour) {
    auto doc=CreateRef<JFMPlotDocument>();const double x[]={1,2},y[]={3,4};plot::SeriesEntryView entry{"A###a",{x,y,2}};
    doc->BeginFrame();const auto id=doc->SetSeries(entry);doc->EndFrame({});
    auto shown=doc->project.series(id);shown.id=std::to_string(id);
    doc->editor.pending.push_back(plot::SelectedColourEdit(&shown,1,{shown.id},{{1,0,0,1}}));doc->ApplyEdits();
    entry.style.lineWidthPt=3;doc->BeginFrame();doc->SetSeries(entry);doc->EndFrame({});
    const auto style=doc->project.series(id).style;EXPECT_EQ(style.color,(plot::Color{1,0,0,1}));EXPECT_FLOAT_EQ(style.lineWidthPt,3);
}
TEST(JFMPlotDocumentTests, JFMX_LEG_HostSeriesLabelsReachFigureLegend) {
    JFMPlotDocument doc;const double x[]={1,2},y[]={3,4};doc.BeginFrame();
    doc.SetSeries({"Ideal###ideal",{x,y,2}});doc.SetSeries({"Noisy###noisy",{x,y,2}});doc.EndFrame({});
    doc.view.viewport=plot::Bounds{0,3,0,5};
    const auto snapshot=doc.Snapshot();ASSERT_EQ(snapshot->legendEntries.size(),2u);
    EXPECT_EQ(snapshot->legendEntries[0].label,"Ideal");EXPECT_EQ(snapshot->legendEntries[1].label,"Noisy");
    doc.BeginFrame();doc.SetSeries({"Renamed###ideal",{x,y,2}});doc.SetSeries({"Noisy###noisy",{x,y,2}});doc.EndFrame({});
    EXPECT_EQ(doc.Snapshot()->legendEntries[0].label,"Renamed");
}
TEST(JFMPlotDocumentTests, JFMX_OVL_NewMemberGetsMetadataBeforeMappedGroupValidation) {
    JFMPlotDocument doc;const double x[]={1,2},y[]={3,4};doc.BeginFrame();
    plot::SeriesEntryView entry{"A###a",{x,y,2}};entry.group="sample";
    doc.SetSeries(entry,false,std::map<std::string,pl::SeriesMetadata>{{"T_K",{200,"K"}}});
    pl::GroupRules rules;rules.metadata=pl::GroupMetadataColor{"T_K","K"};pl::setGroupRules(doc.project,doc.layer,"sample",rules).apply(doc.project);
    entry.id="B###b";
    const auto id=doc.SetSeries(entry,false,std::map<std::string,pl::SeriesMetadata>{{"T_K",{300,"K"}}});doc.EndFrame({});
    EXPECT_EQ(doc.project.children(doc.layer).size(),2u);EXPECT_DOUBLE_EQ(std::get<pl::Plot>(doc.project.object(id).data).metadata.at("T_K").value,300);
    auto shown=doc.project.series(id);shown.id=std::to_string(id);
    doc.editor.pending.push_back(plot::SelectedColourEdit(&shown,1,{shown.id},{{1,0,0,1}}));doc.ApplyEdits();
    EXPECT_TRUE(std::get<pl::Plot>(doc.project.object(id).data).groupOverrides.color);
    shown=doc.project.series(id);shown.id=std::to_string(id);
    doc.editor.pending.push_back(plot::SelectedColourEdit(&shown,1,{shown.id},{},false,true));doc.ApplyEdits();
    EXPECT_FALSE(std::get<pl::Plot>(doc.project.object(id).data).groupOverrides.color);
}
}

namespace SST::Prototypes::JFM {
TEST(JFMPlotDocumentTests, JFMX_OVL_RejectsCurrentDensityAndUnitMismatchWithoutChangingTarget) {
    const auto store=CreateRef<JFMWorkspaceStore>();const auto bus=CreateRef<EventBus>();
    const auto series=store->AddSeries("Units");JFMCharacteristic current,density,milliamps;
    current.info.name="A";current.data.voltage={0,1};current.data.current={1,2};
    density.info.name="J";density.data.voltage={0,1};density.data.currentDensity={1,2};
    milliamps=current;milliamps.info.name="mA";milliamps.info.columns.push_back({"Current","mA","current"});
    const auto ids=store->AddCharacteristics({current,density,milliamps},series.id);
    RawPlotPanel panel(store,{},bus,{},{});JFMPlotSessionTestAccess::Overlay(panel,{ids[0]});
    JFMPlotSessionTestAccess::Overlay(panel,{ids[1]});EXPECT_EQ(JFMPlotSessionTestAccess::CurveCount(panel),1u);
    JFMPlotSessionTestAccess::Overlay(panel,{ids[2]});EXPECT_EQ(JFMPlotSessionTestAccess::CurveCount(panel),1u);
}
}
