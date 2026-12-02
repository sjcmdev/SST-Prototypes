#include "../../../tools/PerformanceGuard.hpp"
#include "Presentation/SunsVocPanel.hpp"
#include <algorithm>
#include <filesystem>
#include <gtest/gtest.h>
#include <imgui_internal.h>
#include <implot_internal.h>

namespace SST::Prototypes::SunsVocLab {
	struct SunsVocTestAccess {
		static void RangePlot(SunsVocPanel &p, const Measurement &m)
		{
			p.Plot("range", {{"Data", {m.data->suns.data(), m.data->voltage_V.data(), m.data->suns.size()}}}, "Suns",
			       "Voc (V)", true, &m);
		}
		static void TogglePreview(SunsVocPanel &p, size_t i)
		{
			p.enabled[i] = !p.enabled[i];
		}
	};
	class SunsVocUi : public testing::Test {
	protected:
		Ref<JobSystem> jobs = CreateRef<JobSystem>(nullptr, 1);
		Ref<CommandRegistry> commands = CreateRef<CommandRegistry>();
		Ref<UndoStack> undo = CreateRef<UndoStack>();
		Workflow workflow{jobs, commands, undo};
		void SetUp() override
		{
			commands->SetUndoStack(undo);
			workflow.RegisterCommands();
			workflow.live = false;
			ImGui::CreateContext();
			ImPlot::CreateContext();
			auto &io = ImGui::GetIO();
			io.IniFilename = nullptr;
			io.DisplaySize = {1600, 1800};
			io.DeltaTime = 1.f / 60;
			io.ConfigDebugHighlightIdConflicts = true;
			io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
			auto d = std::make_shared<Data>(importSinton(std::string(SUNSVOC_EXAMPLES) + "/Og002/Og002-001-SunsVoc"));
			auto p = std::make_shared<Project>();
			p->samples.push_back({"s1", "Og002", {}});
			p->measurements.push_back({"m1", "Og002-001", "s1", d, {}});
			p->selected = "m1";
			workflow.project = p;
			workflow.results["m1"] = {std::make_shared<const Result>(analyze(*d, {})), "OK", 0};
		}
		void TearDown() override
		{
			ImPlot::DestroyContext();
			ImGui::DestroyContext();
		}
		void Frame(const std::function<void()> &render)
		{
			ImGui::NewFrame();
			ImGui::SetNextWindowPos({0, 0});
			ImGui::SetNextWindowSize({1500, 1700});
			ImGui::Begin("SunsVoc UI test");
			render();
			ImGui::End();
			ImGui::Render();
			EXPECT_EQ(GImGui->DebugDrawIdConflictsCount, 0);
		}
	};
	TEST_F(SunsVocUi, SelectingEveryExampleKeepsProjectTreeAlive)
	{
		std::vector<std::filesystem::path> files;
		for (auto &file : std::filesystem::recursive_directory_iterator(SUNSVOC_EXAMPLES))
			if (file.is_regular_file())
				files.push_back(file.path());
		std::sort(files.begin(), files.end());
		ASSERT_EQ(files.size(), 12u);
		auto project = std::make_shared<Project>();
		for (auto &file : files) {
			auto sample = file.parent_path().filename().string();
			if (project->samples.empty() || project->samples.back().id != sample)
				project->samples.push_back({sample, sample, {}});
			auto name = file.filename().string();
			project->measurements.push_back(
			    {name, name, sample, std::make_shared<const Data>(importSinton(Path::FromResolved(file).Utf8())), {}});
		}
		project->selected = project->measurements.back().id;
		// Selection must release the old project, just as after opening a saved project with no undo history.
		workflow.project = std::move(project);
		SunsVocPanel panel(&workflow, SunsVocPanel::View::Project);
		ImVec2 start;
		auto frame = [&] {
			Frame([&] {
				start = ImGui::GetCursorScreenPos();
				panel.RenderContent();
			});
		};
		frame();
		frame();
		for (size_t i = 0; i < files.size(); ++i) {
			auto id = files[i].filename().string();
			auto sample = files[i].parent_path().filename().string();
			SCOPED_TRACE(id);
			auto data = workflow.project->measurements[i].data;
			auto version = workflow.documentVersion;
			auto &io = ImGui::GetIO();
			io.AddMousePosEvent(start.x + 60,
			                    start.y + (2 + i + i / 3) * ImGui::GetTextLineHeightWithSpacing() + 5);
			frame();
			io.AddMouseButtonEvent(0, true);
			frame();
			io.AddMouseButtonEvent(0, false);
			frame();
			ASSERT_EQ(workflow.project->selected, id);
			EXPECT_EQ(workflow.selectedSample, sample);
			EXPECT_EQ(workflow.documentVersion, version + 1);
			EXPECT_EQ(workflow.project->measurements[i].data, data);
			EXPECT_TRUE(workflow.dirty);
			EXPECT_EQ(undo->GetUndoDepth(), 0u);
			frame();
		}
	}
	TEST_F(SunsVocUi, PreviewDoesNotAddUntilConfirmationAndBatchTableRenders)
	{
		auto d = workflow.project->measurements[0].data;
		workflow.preview.push_back({{Path(d->source), Path(SUNSVOC_EXAMPLES)}, *d, {}});
		SunsVocPanel preview(&workflow, SunsVocPanel::View::Import);
		for (int i = 0; i < 3; ++i)
			Frame([&] { preview.RenderContent(); });
		EXPECT_EQ(workflow.project->measurements.size(), 1u);
		SunsVocTestAccess::TogglePreview(preview, 0);
		workflow.AcceptPreview({false});
		EXPECT_EQ(workflow.project->measurements.size(), 1u);
		workflow.preview.push_back({{Path(d->source), Path(SUNSVOC_EXAMPLES)}, *d, {}});
		workflow.AcceptPreview({true});
		EXPECT_EQ(workflow.project->measurements.size(), 2u);
		ASSERT_TRUE(undo->Undo());
		EXPECT_EQ(workflow.project->measurements.size(), 1u);
		SunsVocPanel batch(&workflow, SunsVocPanel::View::Batch);
		for (int i = 0; i < 3; ++i)
			Frame([&] { batch.RenderContent(); });
		EXPECT_GT(ImGui::GetDrawData()->TotalVtxCount, 500);
	}
	TEST_F(SunsVocUi, DraggingEitherAutomaticMarkerMakesManualOverrideAndOneUndoStep)
	{
		SunsVocPanel curves(&workflow, SunsVocPanel::View::Curves);
		for (bool upper : {false, true}) {
			ImVec2 marker;
			auto frame = [&] {
				Frame([&] {
					auto m = workflow.project->measurements.front();
					SunsVocTestAccess::RangePlot(curves, m);
					auto *plot = ImPlot::GetPlot("range");
					ASSERT_NE(plot, nullptr);
					double x = upper ? (m.inputs.automatic ? m.data->suns[workflow.results["m1"].result->range.end - 1]
					                                       : m.inputs.upper_suns)
					                 : (m.inputs.automatic ? m.data->suns.front() : m.inputs.lower_suns);
					marker = {plot->Axes[ImAxis_X1].PlotToPixels(x), plot->PlotRect.GetCenter().y};
				});
			};
			frame();
			frame();
			auto start = marker;
			float direction = upper ? -1.f : 1.f;
			auto &io = ImGui::GetIO();
			io.AddMousePosEvent(start.x, start.y);
			frame();
			io.AddMouseButtonEvent(0, true);
			frame();
			io.AddMousePosEvent(start.x + direction * 80, start.y);
			frame();
			io.AddMousePosEvent(start.x + direction * 90, start.y);
			frame();
			io.AddMouseButtonEvent(0, false);
			frame();
			EXPECT_FALSE(workflow.project->measurements.front().inputs.automatic);
			if (upper)
				EXPECT_LT(
				    workflow.project->measurements.front().inputs.upper_suns,
				    workflow.project->measurements.front().data->suns[workflow.results["m1"].result->range.end - 1]);
			else
				EXPECT_GT(workflow.project->measurements.front().inputs.lower_suns,
				          workflow.project->measurements.front().data->suns.front());
			EXPECT_EQ(undo->GetUndoDepth(), 1u);
			ASSERT_TRUE(undo->Undo());
			EXPECT_TRUE(workflow.project->measurements.front().inputs.automatic);
			undo->Clear();
		}
	}
	TEST_F(SunsVocUi, AllPanelsRenderAndKeepStaleCurveDuringEdit)
	{
		for (auto v : {SunsVocPanel::View::Project, SunsVocPanel::View::Analysis, SunsVocPanel::View::Curves,
		               SunsVocPanel::View::Import, SunsVocPanel::View::Batch}) {
			SunsVocPanel panel(&workflow, v);
			for (int i = 0; i < 3; ++i)
				Frame([&] { panel.RenderContent(); });
		}
		auto result = workflow.results["m1"].result;
		auto input = workflow.project->measurements[0].inputs;
		input.temperature_K = 310;
		workflow.ChangeInputs("m1", input);
		SunsVocPanel panel(&workflow, SunsVocPanel::View::Curves);
		Frame([&] { panel.RenderContent(); });
		EXPECT_EQ(workflow.results["m1"].result, result);
		EXPECT_NE(workflow.results["m1"].revision, workflow.revision);
	}
	TEST_F(SunsVocUi, PerfguardPanelsAndSharedDataRetention)
	{
		SunsVocPanel panel(&workflow, SunsVocPanel::View::Batch);
		auto original = workflow.project->measurements[0].data;
		perfguard::Frames("SunsVocLab.summary", [&] { Frame([&] { panel.RenderContent(); }); }, 50);
		for (int i = 0; i < 20; ++i) {
			auto in = workflow.project->measurements[0].inputs;
			in.temperature_K += .1;
			workflow.ChangeInputs("m1", in, 123);
			EXPECT_EQ(workflow.project->measurements[0].data, original);
		}
		EXPECT_EQ(undo->GetUndoDepth(), 1u);
	}
} // namespace SST::Prototypes::SunsVocLab
