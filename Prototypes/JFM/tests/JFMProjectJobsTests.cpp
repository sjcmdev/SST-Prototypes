#include "Presentation/Panels/JFMImportDialogPanel.hpp"
#include <gtest/gtest.h>
#include <yaml-cpp/yaml.h>
#include "JFMRealData.hpp"
#include <sst/physics/constants.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <future>
#include <optional>
#include <thread>
#include <chrono>
#include "Core/IO/TextFileIO.hpp"
#include "Core/IO/ProjectRecovery.hpp"
#ifdef _WIN32
#include <Windows.h>
#endif

#include "Core/EventSystem/BusEventSystem/EventBus.hpp"
#include "Core/IO/TextFileIO.hpp"
#include <sstream>
#include "Core/JobSystem/JobContext.hpp"
#include "Core/JobSystem/JobEvents.hpp"
#include "Core/Utils/Memory.hpp"
#include "Events/JFMEvents.hpp"
#include "IO/JFMExportRawTsvJob.hpp"
#include "IO/JFMPlotExport.hpp"
#include "IO/JFMFitJobs.hpp"
#include "Analysis/JFMFitEngine.hpp"
#include "Presentation/JFMPlotDocument.hpp"
#include "IO/JFMImportJob.hpp"
#include "IO/JFMImportPreviewJob.hpp"
#include "IO/JFMImportPaths.hpp"
#include "IO/JFMPrefitJob.hpp"
#include "IO/JFMProjectJobs.hpp"
#include "IO/JFMProjectYamlSerializer.hpp"
#include "IO/JFMIORegistration.hpp"
#include "Core/IO/IOLayer.hpp"
#include "Workspace/JFMWorkspaceStore.hpp"
#include "IO/JFMPythonBindings.hpp"
#include "IO/JFMPythonImportBridge.hpp"
#include "IO/JFMPythonPrefitBridge.hpp"
#include "ScientificRuntime/Python/PythonBridgeBuildConfig.hpp"
#include "ScientificRuntime/Python/PythonInterpreter.hpp"
#include "ScientificRuntime/Python/PythonGilScope.hpp"
#include "Core/App/Managers/ConfigManager.hpp"
#include "Core/App/Managers/ConfigProfileStore.hpp"
#include "Core/App/Serialization/YamlConfigSerializer.hpp"
#include "Core/Platform/PlatformFontDiscovery.hpp"
#include "Core/Logging/Logger.hpp"
#include "IO/JFMProjectBundleSerializer.hpp"
#include "IO/JFMMonteCarloStorage.hpp"
#include "IO/JFMPythonRuntime.hpp"
#include "Vendor/ImGui/imgui.h"
#if DS_PYTHON_CAPI_AVAILABLE
#include <nanobind/nanobind.h>
#include <nanobind/stl/string.h>
#endif

namespace SST::Prototypes::JFM
{
	namespace
	{
		JobContext MakeTestJobContext()
		{
			return JobContext(
				[](float, float) {},
				[](const std::string &) {},
				[](const std::string &) {},
				[](JobLogLevel, const std::string &) {},
				[] { return false; });
		}

#if DS_PYTHON_CAPI_AVAILABLE
		Result<void> EnsurePythonRuntimeForBridgeTests()
		{
			static PythonInterpreter interpreter;
			static bool started = false;
			if (started)
				return {};

			RegisterJFMPythonBindings();
			auto result = interpreter.Start();
			if (!result)
				return result;
			started = true;
			return {};
		}
#endif
	}

	TEST(JFMProjectJobsTests, SaveAndLoadPublishCompletionEvents)
	{
		auto bus = CreateRef<EventBus>();
		Path path = Path::FromResolved(FileSystem::TempDirectoryPath() / "sst-jfm-project-job-test.jfm.yaml");
		(void)FileSystem::Remove(path.Native());

		JFMProject project;
		project.id = "project";
		project.name = "Job Project";
		project.series.push_back(JFMSeries{"series-1", "Series", {}, {}});

		bool saveCompleted = false;
		bool loadCompleted = false;
		ProjectHandle savedProject = InvalidProjectHandle;
		JFMOperationId saveOperation = InvalidJFMOperationId;
		std::uint64_t saveRevision = 0;
		JFMOperationId loadOperation = InvalidJFMOperationId;
		JFMProject loadedProject;
		auto saveSub = bus->Subscribe<ProjectSaveCompleted>([&](const ProjectSaveCompleted &event) {
			saveCompleted = true;
			savedProject = event.project;
			saveOperation = event.operation;
			saveRevision = event.revision;
		});
		auto loadSub = bus->Subscribe<ProjectLoadCompleted>([&](const ProjectLoadCompleted &event) {
			loadCompleted = true;
			loadedProject = event.project;
			loadOperation = event.operation;
		});

		JobContext context = MakeTestJobContext();
		SaveProjectJob saveJob(bus, path, project, 7, 11, 23);
		saveJob.Execute(context);
		bus->ProcessQueue();

		ASSERT_TRUE(saveCompleted);
		ASSERT_TRUE(FileSystem::Exists(path.Native()));
		EXPECT_EQ(savedProject, 7);
		EXPECT_EQ(saveOperation, 11);
		EXPECT_EQ(saveRevision, 23);

		LoadProjectJob loadJob(bus, path, 12);
		loadJob.Execute(context);
		bus->ProcessQueue();

		ASSERT_TRUE(loadCompleted);
		EXPECT_EQ(loadedProject.name, "Job Project");
		EXPECT_EQ(loadOperation, 12);
		(void)saveSub;
		(void)loadSub;
		(void)FileSystem::Remove(path.Native());
	}

    TEST(JFMProjectJobsTests, CompletedFitAndMonteCarloHistorySurvivesSaveReopenAndRerun)
    {
        auto bus = CreateRef<EventBus>();
        auto store = CreateRef<JFMWorkspaceStore>();
        const auto project = store->GetActiveProjectHandle();
        JFMCharacteristicRecord record;
        record.info.name = "History source";
        record.info.temperatureK = 300.;
        record.info.prefit = JFMPrefitState{};
        auto &prefit = *record.info.prefit;
        prefit.modelId = "SD-0"; prefit.status = "completed";
        prefit.fitRange = {0, 24, .02, .60, "test"};
        prefit.parameters = {{"I0", {1e-10}}, {"A", {1.5}}};
        auto data = CreateRef<JFMCharacteristicData>();
        for (int i = 0; i < 24; ++i) {
            const double voltage = .02 + .58 * i / 23.;
            data->voltage.push_back(voltage);
            data->current.push_back(EvaluateJFMCurrent("SD-0", voltage, 300., {{"I0", 1e-10}, {"A", 1.5}}));
        }
        record.data = data;
        const auto id = store->AddCharacteristicRecords(project, {record}).front();
        const JFMCharacteristicRef ref{project, id};
        IOLayer io(bus);
        RegisterJFMIOHandlers(io, {bus, store});
        JFMFitMonteCarloSettings settings;
        settings.preferGpu = false; settings.saveSamples = true;
        settings.monteCarloSamples = 4; settings.monteCarloMaxIterations = 100;
        settings.parameters = {{"I0", {1e-15, 1e-5, true}}, {"A", {.5, 3., true}}};
        auto context = MakeTestJobContext();
        auto fitQueue = CreateRef<JFMFitWorkQueue>();
        const auto fitGeneration = store->BeginFit(ref);
        ASSERT_TRUE(fitQueue->Enqueue({{ref, fitGeneration, *store->FindCharacteristicRecord(ref), settings}}));
        JFMFitJob fitJob(bus, store, fitQueue);
        fitJob.Execute(context); bus->ProcessQueue();
        ASSERT_EQ(store->GetProjectSnapshot().fitRuns.size(), 1);
        auto mcQueue = CreateRef<JFMMonteCarloWorkQueue>();
        const auto root = Path::FromResolved(FileSystem::TempDirectoryPath() / "jfmui2-history");
        const auto mcGeneration = store->BeginMonteCarlo(ref);
        ASSERT_TRUE(mcQueue->Enqueue({{ref, mcGeneration, *store->FindCharacteristicRecord(ref), prefit, *store->GetFitState(ref), settings, root}}));
        JFMMonteCarloJob mcJob(bus, store, mcQueue);
        Ref<IJob> pendingSave;
        auto saveRequested=bus->Subscribe<JobSubmitRequested>([&](const auto& event) { pendingSave=event.job; });
        mcJob.Execute(context); bus->ProcessQueue();
        ASSERT_TRUE(pendingSave);
        ASSERT_EQ(store->GetMonteCarloState(ref)->sampleSaveStatus,"pending");
        ASSERT_TRUE(store->GetMonteCarloResult(ref));
        pendingSave->Execute(context); bus->ProcessQueue();
        EXPECT_EQ(store->GetMonteCarloState(ref)->sampleSaveStatus,"saved");
        const auto mc = store->GetMonteCarloResult(ref);
        ASSERT_TRUE(mc);
        auto binary=ReadJFMMonteCarloHdf5(store->GetMonteCarloState(ref)->outputPath/Path("samples.h5"));
        ASSERT_TRUE(binary) << binary.Error().technicalDetails;
        EXPECT_EQ(binary->samples.size(),mc->samples.size());
        for (std::size_t i=0;i<mc->samples.size();++i) {
            EXPECT_EQ(binary->samples[i].parameters,mc->samples[i].parameters);
            EXPECT_EQ(JFMMonteCarloNoisyCurve(*binary,i),JFMMonteCarloNoisyCurve(*mc,i));
        }
        EXPECT_FALSE(FileSystem::Exists((store->GetMonteCarloState(ref)->outputPath/Path("noise.tsv")).Native()));
        ASSERT_TRUE(ExportJFMMonteCarloTsv(root/Path("export"),*mc,settings.monteCarloNoisePercent));
        std::string savedNoise, readError;
        ASSERT_TRUE(TextFileIO::Load(root / Path("export/noise.tsv"), savedNoise, readError)) << readError;
        std::istringstream rows(savedNoise);
        std::string header;
        std::getline(rows, header);
        if (!header.empty() && header.back() == '\r') header.pop_back();
        EXPECT_EQ(header, "sample\tvoltage\tideal_current\tnoisy_current\tnoise\tsigma");
        for (std::size_t sample = 0; sample < mc->samples.size(); ++sample) {
            const auto noisyCurve = JFMMonteCarloNoisyCurve(*mc, sample);
            for (std::size_t point = 0; point < mc->voltage.size(); ++point) {
                std::size_t savedSample;
                double voltage, ideal, noisy, noise, sigma;
                ASSERT_TRUE(rows >> savedSample >> voltage >> ideal >> noisy >> noise >> sigma);
                EXPECT_EQ(savedSample, sample);
                EXPECT_EQ(voltage, mc->voltage[point]);
                EXPECT_EQ(ideal, mc->idealCurrent[point]);
                EXPECT_EQ(noisy, noisyCurve[point]);
                EXPECT_EQ(noise, noisyCurve[point] - mc->idealCurrent[point]);
                EXPECT_EQ(sigma, mc->currentSigma[point]);
            }
        }
        std::string extra;
        EXPECT_FALSE(rows >> extra);
        const auto snapshot = store->GetProjectSnapshot();
        ASSERT_EQ(snapshot.monteCarloRuns.size(), 1);
        EXPECT_FALSE(store->ApplyFitResult(ref, fitGeneration, *store->GetFitState(ref), {}));
        EXPECT_FALSE(store->ApplyMonteCarloResult(ref, mcGeneration, *store->GetMonteCarloState(ref), {}));
        const auto path = root / "history.jfm.yaml";
        SaveProjectJob save(bus, path, snapshot); save.Execute(context); bus->ProcessQueue();
        auto reopened = CreateRef<JFMWorkspaceStore>();
        bool loaded = false;
        auto subscription = bus->Subscribe<ProjectLoadCompleted>([&](const auto &event) {
            reopened->ReplaceProject(event.project, path); loaded = true;
        });
        LoadProjectJob load(bus, path); load.Execute(context); bus->ProcessQueue();
        ASSERT_TRUE(loaded);
        const auto restored = reopened->GetProjectSnapshot();
        ASSERT_EQ(restored.fitRuns.size(), 1); ASSERT_EQ(restored.monteCarloRuns.size(), 1);
        EXPECT_EQ(restored.fitRuns.front().id, snapshot.fitRuns.front().id);
        EXPECT_EQ(restored.monteCarloRuns.front().id, snapshot.monteCarloRuns.front().id);
        EXPECT_EQ(restored.fitRuns.front().status, "completed");
        EXPECT_EQ(restored.monteCarloRuns.front().status, "completed");
        const JFMCharacteristicRef next{reopened->GetActiveProjectHandle(), id};
        ASSERT_TRUE(reopened->ApplyFitResult(next, reopened->BeginFit(next), *restored.characteristics.front().fit, {}));
        ASSERT_TRUE(reopened->ApplyMonteCarloResult(next, reopened->BeginMonteCarlo(next), *restored.characteristics.front().monteCarlo, CreateRef<const JFMMonteCarloResult>()));
        const auto rerun = reopened->GetProjectSnapshot();
        ASSERT_EQ(rerun.fitRuns.size(), 2); ASSERT_EQ(rerun.monteCarloRuns.size(), 2);
        EXPECT_NE(rerun.fitRuns.front().id, rerun.fitRuns.back().id);
        EXPECT_NE(rerun.monteCarloRuns.front().id, rerun.monteCarloRuns.back().id);
        auto imported = CreateRef<JFMWorkspaceStore>();
        record.info = snapshot.characteristics.front(); record.info.id = InvalidCharacteristicId;
        imported->AddCharacteristicRecords(imported->GetActiveProjectHandle(), {record});
        EXPECT_EQ(imported->GetProjectSnapshot().fitRuns.size(), 1);
        EXPECT_EQ(imported->GetProjectSnapshot().monteCarloRuns.size(), 1);
    }

#ifdef _WIN32
    TEST(JFMProjectJobsTests, FailedReplacementPreservesProjectAndDoesNotPublishCompletion)
    {
        const Path path = Path::FromResolved(FileSystem::TempDirectoryPath() / L"sst-zapis-\u017c\u00f3\u0142\u0107.jfm.yaml");
        std::string error, text;
        ASSERT_TRUE(TextFileIO::Save(path, "old project", error)) << error;
        HANDLE locked = CreateFileW(path.Native().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        ASSERT_NE(locked, INVALID_HANDLE_VALUE);
        auto bus = CreateRef<EventBus>();
        bool completed = false, failed = false;
        auto completedSub = bus->Subscribe<ProjectSaveCompleted>([&](const auto &) { completed = true; });
        auto failedSub = bus->Subscribe<ProjectSaveFailed>([&](const auto &event) { failed = !event.error.empty(); });
        JFMProject project;
        project.id = "project";
        project.name = "New project";
        auto context = MakeTestJobContext();
        SaveProjectJob job(bus, path, project, 7, 11, 23);
        job.Execute(context);
        bus->ProcessQueue();
        EXPECT_FALSE(completed);
        EXPECT_TRUE(failed);
        EXPECT_FALSE(TextFileIO::Save(path, "replacement", error));
        EXPECT_FALSE(error.empty());
        EXPECT_TRUE(TextFileIO::Load(path, text, error));
        EXPECT_EQ(text, "old project");
        CloseHandle(locked);
        EXPECT_TRUE(TextFileIO::Save(path, "replacement", error));
        EXPECT_TRUE(TextFileIO::Load(path, text, error));
        EXPECT_EQ(text, "replacement");
        (void)FileSystem::Remove(path.Native());
    }
#endif

    TEST(JFMProjectJobsTests, TemporaryFileCreationFailurePreservesExistingFile)
    {
        const Path path = Path::FromResolved(FileSystem::TempDirectoryPath() / "sst-save-parent-file");
        std::string error, text;
        ASSERT_TRUE(TextFileIO::Save(path, "old contents", error));
        EXPECT_FALSE(TextFileIO::Save(path / std::filesystem::path("child"), "new", error));
        EXPECT_FALSE(error.empty());
        EXPECT_TRUE(TextFileIO::Load(path, text, error));
        EXPECT_EQ(text, "old contents");
        (void)FileSystem::Remove(path.Native());
    }

	TEST(JFMProjectJobsTests, PrefitWorkQueueKeepsOnlyLatestGeneration)
	{
		auto queue = CreateRef<JFMPrefitWorkQueue>();
		JFMPrefitWorkItem first;
		first.ref = {4, 7};
		first.generation = 1;
		JFMPrefitWorkItem latest = first;
		latest.generation = 2;

		EXPECT_TRUE(queue->Enqueue({first}));
		EXPECT_FALSE(queue->Enqueue({latest}));
		auto batch = queue->TakeNext();
		ASSERT_TRUE(batch);
		ASSERT_EQ(batch->size(), 1);
		EXPECT_EQ(batch->front().generation, 2);
		EXPECT_FALSE(queue->TakeNext());
		EXPECT_TRUE(queue->Enqueue({first}));
		queue->Reset();
		EXPECT_TRUE(queue->Enqueue({latest}));
	}

	TEST(JFMProjectJobsTests, ImportJobPublishesProgressAndTerminalEvent)
	{
		auto bus = CreateRef<EventBus>();
		bool sawProgress = false;
		bool sawTerminalEvent = false;
		bool routingMatches = true;
		auto progressSub = bus->Subscribe<ImportProgress>([&](const ImportProgress &event) {
			sawProgress = true;
			routingMatches = routingMatches && event.project == 8 && event.operation == 13;
		});
		auto failedSub = bus->Subscribe<ImportFailed>([&](const ImportFailed &event) {
			sawTerminalEvent = true;
			routingMatches = routingMatches && event.project == 8 && event.operation == 13;
		});
		auto completedSub = bus->Subscribe<ImportCompleted>([&](const ImportCompleted &event) {
			sawTerminalEvent = true;
			routingMatches = routingMatches && event.project == 8 && event.operation == 13;
		});

		JobContext context = MakeTestJobContext();
		JFMImportJob job(bus, std::vector<Path>{Path::FromResolved("missing.dat")}, Path::FromResolved("missing-python-root"), {}, 8, 13);
		job.Execute(context);
		bus->ProcessQueue();

		EXPECT_TRUE(sawProgress);
		EXPECT_TRUE(sawTerminalEvent);
		EXPECT_TRUE(routingMatches);
		(void)progressSub;
		(void)failedSub;
		(void)completedSub;
	}

	TEST(JFMProjectJobsTests, MaterializeProjectDataWarnsForMissingSource)
	{
		auto bus = CreateRef<EventBus>();
		bool completed = false;
		ProjectHandle completedProject = InvalidProjectHandle;
		JFMOperationId completedOperation = InvalidJFMOperationId;
		std::vector<JFMCharacteristicRecord> characteristics;
		std::vector<std::string> warnings;
		auto completedSub = bus->Subscribe<ProjectDataMaterializationCompleted>([&](const ProjectDataMaterializationCompleted &event) {
			completed = true;
			completedProject = event.project;
			completedOperation = event.operation;
			characteristics = event.characteristics;
			warnings = event.warnings;
		});

		JFMProject project;
		project.id = "project";
		project.name = "Missing Source Project";
		project.characteristics.push_back(JFMCharacteristicInfo{
			42,
			"Missing Source",
			"IV",
			Path::FromResolved(FileSystem::TempDirectoryPath() / "sst-jfm-missing-source.dat")});
		project.series.push_back(JFMSeries{"series-1", "Series", {}, {42}});

		JobContext context = MakeTestJobContext();
		MaterializeProjectDataJob job(bus, project, Path::FromResolved("missing-python-root"), 9, 14);
		job.Execute(context);
		bus->ProcessQueue();

		ASSERT_TRUE(completed);
		EXPECT_TRUE(characteristics.empty());
		ASSERT_FALSE(warnings.empty());
		EXPECT_NE(warnings.front().find("Source file missing"), std::string::npos);
		EXPECT_EQ(completedProject, 9);
		EXPECT_EQ(completedOperation, 14);
		(void)completedSub;
	}

	TEST(JFMProjectJobsTests, BatchExportSkipsMissingRawArraysAndPublishesWarning)
	{
		auto bus = CreateRef<EventBus>();
		bool completed = false;
		ProjectHandle completedProject = InvalidProjectHandle;
		JFMOperationId completedOperation = InvalidJFMOperationId;
		std::vector<std::string> warnings;
		auto completedSub = bus->Subscribe<ExportRawTsvBatchCompleted>([&](const ExportRawTsvBatchCompleted &event) {
			completed = true;
			completedProject = event.project;
			completedOperation = event.operation;
			warnings = event.warnings;
		});

		JFMCharacteristicInfo validInfo;
		validInfo.name = "valid";
		auto validData = CreateRef<const JFMCharacteristicData>(JFMCharacteristicData{{0.0, 1.0}, {1.0, 2.0}, {}});
		JFMCharacteristicInfo missingInfo;
		missingInfo.name = "missing";

		const Path output = Path::FromResolved(FileSystem::TempDirectoryPath() / "sst-jfm-batch-export");
		(void)FileSystem::RemoveAll(output.Native());

		JobContext context = MakeTestJobContext();
		JFMExportRawTsvBatchJob job(
			bus,
			output,
			{
				JFMExportItem{Path("series") / Path("valid.tsv"), {std::move(validInfo), std::move(validData)}},
				JFMExportItem{Path("series") / Path("missing.tsv"), {std::move(missingInfo), nullptr}},
			},
			17,
			19);
		job.Execute(context);
		bus->ProcessQueue();

		ASSERT_TRUE(completed);
		ASSERT_FALSE(warnings.empty());
		EXPECT_EQ(completedProject, 17);
		EXPECT_EQ(completedOperation, 19);
		EXPECT_TRUE(FileSystem::Exists((output / Path("series") / Path("valid.tsv")).Native()));
		(void)FileSystem::RemoveAll(output.Native());
		(void)completedSub;
	}

	TEST(JFMProjectJobsTests, PythonRootResolverCoversBundleAndRepoLayouts)
	{
		const Path repoRoot = Path::FromResolved(FileSystem::CurrentPath());
		const Path repoPython = repoRoot / Path("Prototypes") / Path("JFM") / Path("python");
		ASSERT_TRUE(FileSystem::Exists(repoPython.Native())) << repoPython.Utf8();

		ApplicationConfig config;
		config.paths.installRoot = repoRoot / Path("build") / Path("bin") / Path("Debug-windows-x86_64") / Path("JFM") / Path("install");
		const std::vector<Path> candidates = BuildJFMPythonRootCandidates(config, repoRoot);

		ASSERT_GE(candidates.size(), 2);
		EXPECT_EQ(candidates.front(), config.paths.installRoot.parent_path() / Path("python"));
		EXPECT_NE(std::find(candidates.begin(), candidates.end(), repoPython), candidates.end());
		EXPECT_FALSE(ResolveJFMPythonRoot(ApplicationConfig{}, repoRoot).Empty());
	}

	TEST(JFMProjectJobsTests, PythonImportBridgeImportsDatCharacteristic)
	{
		if (!JFMPythonImportBridge::IsAvailable())
			GTEST_SKIP() << "Embedded Python is unavailable in this build.";

		const Path repoRoot = Path::FromResolved(FileSystem::CurrentPath());
		const Path pythonRoot = ResolveJFMPythonRoot(ApplicationConfig{}, repoRoot);
		const Path dataPath = RealDataPath("C002/IVT C002_Z015_6/IV_C002_Z015_6_300,0K.dat");
		if (!FileSystem::Exists(dataPath.Native()))
			GTEST_SKIP() << "JFM real-measurement file missing: " << dataPath.Utf8() << "; set SST_JFM_REAL_DATA to the data root";
		ASSERT_TRUE(FileSystem::Exists(pythonRoot.Native())) << pythonRoot.Utf8();
		ASSERT_TRUE(FileSystem::Exists(dataPath.Native())) << dataPath.Utf8();

#if DS_PYTHON_CAPI_AVAILABLE
		auto runtime = EnsurePythonRuntimeForBridgeTests();
		ASSERT_TRUE(runtime) << runtime.Error().technicalDetails;
		std::optional<PythonGilAcquireScope> gil{std::in_place};
		ASSERT_TRUE(PyGILState_Check());

		JFMPythonImportBridge bridge(pythonRoot);
		Result<JFMImportBatchResult> result = bridge.ImportFiles({dataPath}, {});
		gil.reset();

		ASSERT_TRUE(result) << result.Error().technicalDetails;
		ASSERT_FALSE(result->characteristics.empty());
		const JFMCharacteristic &characteristic = result->characteristics.front();
		EXPECT_EQ(characteristic.info.parser, "dat");
		EXPECT_FALSE(characteristic.info.sourceRecordKey.empty());
		EXPECT_FALSE(characteristic.data.voltage.empty());
		EXPECT_FALSE(characteristic.data.current.empty());
		EXPECT_TRUE(characteristic.info.temperatureK.has_value());
#endif
	}

	TEST(JFMProjectJobsTests, PythonImportBridgeCanImportAgainFromWorkerThread)
	{
		if (!JFMPythonImportBridge::IsAvailable())
			GTEST_SKIP() << "Embedded Python is unavailable in this build.";

		const Path repoRoot = Path::FromResolved(FileSystem::CurrentPath());
		const Path pythonRoot = ResolveJFMPythonRoot(ApplicationConfig{}, repoRoot);
		const Path dataPath = RealDataPath("C002/IVT C002_Z015_6/IV_C002_Z015_6_300,0K.dat");
		if (!FileSystem::Exists(dataPath.Native()))
			GTEST_SKIP() << "JFM real-measurement file missing: " << dataPath.Utf8() << "; set SST_JFM_REAL_DATA to the data root";

#if DS_PYTHON_CAPI_AVAILABLE
		auto runtime = EnsurePythonRuntimeForBridgeTests();
		ASSERT_TRUE(runtime) << runtime.Error().technicalDetails;

		JFMPythonImportBridge firstBridge(pythonRoot);
		{
			std::optional<PythonGilAcquireScope> gil{std::in_place};
			ASSERT_TRUE(PyGILState_Check());
			ASSERT_TRUE(firstBridge.ImportFiles({dataPath}, {}));
			gil.reset();
		}

		auto workerResult = std::async(std::launch::async, [pythonRoot, dataPath] {
			std::optional<PythonGilAcquireScope> gil{std::in_place};
			JFMPythonImportBridge bridge(pythonRoot);
			Result<JFMImportBatchResult> result = bridge.ImportFiles({dataPath}, {});
			gil.reset();
			return result;
		});

		Result<JFMImportBatchResult> result = workerResult.get();
		ASSERT_TRUE(result) << result.Error().technicalDetails;
		ASSERT_FALSE(result->characteristics.empty());
#endif
	}

	TEST(JFMProjectJobsTests, PythonPrefitBridgeReturnsManualRangeParametersAndCurve)
	{
#if DS_PYTHON_CAPI_AVAILABLE
		const Path repoRoot = Path::FromResolved(FileSystem::CurrentPath());
		const Path pythonRoot = ResolveJFMPythonRoot(ApplicationConfig{}, repoRoot);
		auto runtime = EnsurePythonRuntimeForBridgeTests();
		ASSERT_TRUE(runtime) << runtime.Error().technicalDetails;

		auto data = CreateRef<JFMCharacteristicData>();
		constexpr std::size_t pointCount = 180;
		data->voltage.reserve(pointCount);
		data->current.reserve(pointCount);
		for (std::size_t index = 0; index < pointCount; ++index)
		{
			const double voltage = -0.1 + static_cast<double>(index) / static_cast<double>(pointCount - 1);
			data->voltage.push_back(voltage);
			data->current.push_back(2.0e-9 * std::expm1(voltage / (1.6 * sst::physics::k_B_over_q * 300.0)) + voltage / 2.0e4);
		}
		JFMCharacteristicRecord characteristic;
		characteristic.info.id = 1;
		characteristic.info.name = "Synthetic diode";
		characteristic.info.temperatureK = 300.0;
		characteristic.info.prefit = JFMPrefitState{};
		characteristic.info.prefit->modelId = "SD-RsRsh";
		characteristic.info.prefit->manualLowerVoltage = 0.2;
		characteristic.info.prefit->manualUpperVoltage = 0.65;
		characteristic.data = data;

		std::optional<PythonGilAcquireScope> gil{std::in_place};
		JFMPythonPrefitBridge bridge(pythonRoot);
		auto result = bridge.Run(characteristic);
		gil.reset();

		ASSERT_TRUE(result) << result.Error().technicalDetails;
		EXPECT_EQ(result->state.fitRange.reason, "manual");
		EXPECT_GE(result->state.fitRange.lowerVoltage, 0.19);
		EXPECT_LE(result->state.fitRange.upperVoltage, 0.66);
		EXPECT_TRUE(result->state.parameters.contains("I0"));
		EXPECT_TRUE(result->state.parameters.contains("A"));
		EXPECT_EQ(result->curve.voltage.size(), result->curve.current.size());
		ASSERT_FALSE(result->curve.current.empty());
		EXPECT_TRUE(std::all_of(result->curve.current.begin(), result->curve.current.end(), [](double value) {
			return std::isfinite(value);
		}));

        gil.emplace();
        ASSERT_EQ(PyRun_SimpleString(R"PY(
import jfm_prefit.cpp_adapter as bridge_adapter
_bridge_original=bridge_adapter.prefit_characteristic_native
_bridge_held=None
def _bridge_capture(voltage,current,*args):
    global _bridge_held
    import numpy as np
    assert isinstance(voltage,np.ndarray) and isinstance(current,np.ndarray)
    assert not voltage.flags.writeable and not current.flags.writeable
    _bridge_held=(voltage,current)
    return _bridge_original(voltage,current,*args)
bridge_adapter.prefit_characteristic_native=_bridge_capture
)PY"),0);
        auto retained=bridge.Run(characteristic);
        ASSERT_EQ(PyRun_SimpleString("bridge_adapter.prefit_characteristic_native=_bridge_original"),0);
        ASSERT_TRUE(retained) << retained.Error().technicalDetails;
        characteristic.data.reset();data.reset();
        ASSERT_EQ(PyRun_SimpleString(R"PY(
import gc
gc.collect()
assert _bridge_held[0].shape==(180,) and _bridge_held[0][0]==-.1
assert _bridge_held[1].shape==(180,)
del _bridge_held,_bridge_original,_bridge_capture
)PY"),0);
        gil.reset();
#else
		GTEST_SKIP() << "Embedded Python is unavailable in this build.";
#endif
	}

	TEST(JFMProjectJobsTests, ImportPreviewMatchesRealImportMetadata)
	{
		if (!JFMPythonImportBridge::IsAvailable())
			GTEST_SKIP() << "Embedded Python is unavailable in this build.";

#if DS_PYTHON_CAPI_AVAILABLE
		const Path repoRoot = Path::FromResolved(FileSystem::CurrentPath());
		const Path pythonRoot = ResolveJFMPythonRoot(ApplicationConfig{}, repoRoot);
		const Path dataPath = RealDataPath("C002/IVT C002_Z015_6/IV_C002_Z015_6_300,0K.dat");
		if (!FileSystem::Exists(dataPath.Native()))
			GTEST_SKIP() << "JFM real-measurement file missing: " << dataPath.Utf8() << "; set SST_JFM_REAL_DATA to the data root";
		auto runtime = EnsurePythonRuntimeForBridgeTests();
		ASSERT_TRUE(runtime) << runtime.Error().technicalDetails;

		auto bus = CreateRef<EventBus>();
		Ref<const JFMImportPreviewPayload> preview;
		auto subscription = bus->Subscribe<ImportPreviewCompleted>([&](const ImportPreviewCompleted &event) {
			preview = event.payload;
		});
		std::optional<PythonGilAcquireScope> gil{std::in_place};
		JFMPythonImportBridge bridge(pythonRoot);
		auto imported = bridge.ImportFiles({dataPath}, {});
		JFMImportPreviewJob previewJob(bus, 3, {dataPath}, false, pythonRoot, {});
		JobContext context = MakeTestJobContext();
		previewJob.Execute(context);
		gil.reset();
		bus->ProcessQueue();

		ASSERT_TRUE(imported) << imported.Error().technicalDetails;
		ASSERT_TRUE(preview);
		ASSERT_EQ(preview->items.size(), 1);
		ASSERT_FALSE(preview->items.front().characteristics.empty());
		const auto &previewInfo = preview->items.front().characteristics.front().info;
		const auto &importedInfo = imported->characteristics.front().info;
		EXPECT_EQ(previewInfo.name, importedInfo.name);
		EXPECT_EQ(previewInfo.sourceRecordKey, importedInfo.sourceRecordKey);
		EXPECT_EQ(previewInfo.temperatureK, importedInfo.temperatureK);
		(void)subscription;
#endif
	}

    TEST(JFMProjectJobsTests, SelectedHzbCharacteristicHasVisibleSemilogPoints)
    {
#if DS_PYTHON_CAPI_AVAILABLE
        const Path root = Path::FromResolved(FileSystem::CurrentPath());
        auto runtime = EnsurePythonRuntimeForBridgeTests();
        ASSERT_TRUE(runtime) << runtime.Error().technicalDetails;
        std::string text, error;
        ASSERT_TRUE(TextFileIO::Load(root / Path("Prototypes/JFM/JFM-projects/HZB-project.yaml.jfm.yaml"), text, error)) << error;
        auto loaded = JFMProjectYamlSerializer::Deserialize(text);
        ASSERT_TRUE(loaded);
        for (auto &characteristic : loaded->characteristics) {
            characteristic.sourcePath = RealDataPath(("dat/" + characteristic.name + ".dat").c_str());
            if (!FileSystem::Exists(characteristic.sourcePath.Native()))
                GTEST_SKIP() << "JFM real-measurement file missing: " << characteristic.sourcePath.Utf8() << "; set SST_JFM_REAL_DATA to the data root";
        }
        auto store = CreateRef<JFMWorkspaceStore>();
        auto handle = store->AttachProject(loaded.Value(), Path("HZB.jfm.yaml"));
        auto bus = CreateRef<EventBus>();
        IOLayer io(bus);
        RegisterJFMIOHandlers(io, {bus, store, {}, {}, {}, ResolveJFMPythonRoot(ApplicationConfig{}, root)});
        std::optional<PlotRequested> plotted;
        auto subscription = bus->Subscribe<PlotRequested>([&](const auto &event) { plotted = event; });
        MaterializeProjectDataJob job(bus, loaded.Value(), ResolveJFMPythonRoot(ApplicationConfig{}, root), handle);
        auto context = MakeTestJobContext();
        std::optional<PythonGilAcquireScope> gil{std::in_place};
        job.Execute(context);
        gil.reset();
        bus->ProcessQueue();
        bus->ProcessQueue();
        ASSERT_TRUE(plotted);
        EXPECT_EQ(plotted->project, handle);
        ASSERT_EQ(plotted->groups.size(), 1);
        EXPECT_EQ(plotted->groups.front().ids, (std::vector<CharacteristicId>{1}));
        EXPECT_FALSE(store->IsDirty(handle));
        const auto selected = store->GetSelectedCharacteristic();
        ASSERT_TRUE(selected);
        EXPECT_EQ(selected->info.name, "ivd_HZB25_T181_L0");
        JFMPlotDocument doc;
        const auto &data = selected->data;
        doc.BeginFrame();
        auto id = doc.SetSeries({"HZB###selected", {data.voltage.data(), data.current.data(), data.current.size()}}, true);
        sst::ui::plot::PlotSpec spec; spec.y.scale = sst::ui::plot::AxisScale::Log10;
        doc.EndFrame(spec);
        const auto series = doc.project.series(id);
        ASSERT_GT(series.data.count, 100);
        double minY = 1, maxY = 0;
        for (std::size_t i = 0; i < series.data.count; ++i) {
            ASSERT_TRUE(std::isfinite(series.data.y[i]));
            ASSERT_GT(series.data.y[i], 0);
            minY = (std::min)(minY, series.data.y[i]); maxY = (std::max)(maxY, series.data.y[i]);
        }
        EXPECT_GE(minY / 1.32, 1e-12); EXPECT_LE(maxY * 1.32, 1e-1);
        EXPECT_LT(minY, maxY);
        doc.view.viewport = sst::ui::plot::Bounds{-0.1, 3.1, minY / 1.32, maxY * 1.32};
        ASSERT_EQ(doc.Snapshot()->series.size(), 1);
#endif
    }

	TEST(JFMProjectJobsTests, MaterializationUsesSourceRecordKeyAndFullImportOptions)
	{
		if (!JFMPythonImportBridge::IsAvailable())
			GTEST_SKIP() << "Embedded Python is unavailable in this build.";

#if DS_PYTHON_CAPI_AVAILABLE
		const Path repoRoot = Path::FromResolved(FileSystem::CurrentPath());
		const Path pythonRoot = ResolveJFMPythonRoot(ApplicationConfig{}, repoRoot);
		const Path dataPath = repoRoot / Path("Prototypes") / Path("JFM") / Path("example-data") / Path("scaps-batch-file.iv");
		auto runtime = EnsurePythonRuntimeForBridgeTests();
		ASSERT_TRUE(runtime) << runtime.Error().technicalDetails;

		JFMCharacteristicInfo valid;
		valid.id = 1;
		valid.name = "Renamed after import";
		valid.sourcePath = dataPath;
		valid.sourceRecordKey = "0";
		valid.importOptions.parser = "scaps_iv";
		JFMCharacteristicInfo invalid = valid;
		invalid.id = 2;
		invalid.name = "Different options";
		invalid.importOptions.parser = "custom";
		invalid.importOptions.customScriptPath = "missing-parser.py";

		JFMProject project;
		project.characteristics = {valid, invalid};
		project.series.push_back(JFMSeries{"series", "Series", {}, {1, 2}});
		auto bus = CreateRef<EventBus>();
		std::vector<JFMCharacteristicRecord> materialized;
		std::vector<std::string> warnings;
		auto subscription = bus->Subscribe<ProjectDataMaterializationCompleted>([&](const ProjectDataMaterializationCompleted &event) {
			materialized = event.characteristics;
			warnings = event.warnings;
		});

		std::optional<PythonGilAcquireScope> gil{std::in_place};
		MaterializeProjectDataJob job(bus, project, pythonRoot, 4, 5);
		JobContext context = MakeTestJobContext();
		job.Execute(context);
		gil.reset();
		bus->ProcessQueue();

		ASSERT_EQ(materialized.size(), 1);
		EXPECT_EQ(materialized.front().info.id, 1);
		EXPECT_EQ(materialized.front().info.name, "Renamed after import");
		ASSERT_TRUE(materialized.front().data);
		EXPECT_FALSE(materialized.front().data->voltage.empty());
		EXPECT_FALSE(warnings.empty());
		(void)subscription;
#endif
	}

    TEST(JFMProjectJobsTests, EnginePlotExportsAllPublicationFormatsThroughNanobind)
    {
#if DS_PYTHON_CAPI_AVAILABLE
        auto runtime = EnsurePythonRuntimeForBridgeTests();
        ASSERT_TRUE(runtime) << runtime.Error().technicalDetails;
        JFMPlotDocument doc;
        const double x[] = {0,1,2}, y[] = {1,2,3};
        doc.BeginFrame();
        doc.SetSeries({"Measurement###raw", {x,y,3}});
        doc.SetSeries({"Fit###fit", {x,y,3}});
        doc.EndFrame({});
        for (const char *format : {"svg", "pdf", "png", "eps", "jpeg", "tiff", "bmp", "webp"}) {
            auto destination = FileSystem::TempDirectoryPath() / (std::string("sst-jfm-j2.") + format);
            nlohmann::json request = {{"operation","export"},{"project",nlohmann::json::parse(doc.project.toJson())},
                {"graph_id",doc.graph},{"ranges",{-1,3,0,4}},{"width_mm",80},{"height_mm",60},
                {"dpi",150},{"format",format},{"path",Path::FromResolved(destination).Utf8()}};
            nlohmann::json result;
            {
            PythonGilAcquireScope scriptGuard; // Reproduce the PythonScriptJob guard around the binding.
            ASSERT_TRUE(scriptGuard.IsActive());
            std::optional<PythonGilAcquireScope> gil{std::in_place};
            auto *json = PyImport_ImportModule("json");
            auto *module = PyImport_ImportModule("sst_jfm");
            ASSERT_NE(json, nullptr); ASSERT_NE(module, nullptr);
            auto *input = PyObject_CallMethod(json, "loads", "s", request.dump().c_str());
            auto *output = PyObject_CallMethod(module, "plot", "O", input);
            if (!output) PyErr_Print();
            ASSERT_NE(output, nullptr);
            auto *encoded = PyObject_CallMethod(json, "dumps", "O", output);
            result = nlohmann::json::parse(PyUnicode_AsUTF8(encoded));
            Py_DECREF(encoded); Py_DECREF(output); Py_DECREF(input); Py_DECREF(module); Py_DECREF(json);
            gil.reset();
            }
            ASSERT_EQ(result.at("ok"), true) << result.dump();
            const auto id = result.at("job_id");
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
            do {
                const auto job = JFMPlotExportStatus(id.get<JobId>());
                ASSERT_TRUE(job);
                if (job->status != JobStatus::Queued && job->status != JobStatus::Running) {
                    ASSERT_EQ(job->status, JobStatus::Completed) << job->errorMessage;
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            } while (std::chrono::steady_clock::now() < deadline);
            ASSERT_EQ(JFMPlotExportStatus(id.get<JobId>())->status, JobStatus::Completed);
            EXPECT_GT(std::filesystem::file_size(destination), 500);
            if(const auto* directory=std::getenv("SST_PLOT_EXPORT_ARTIFACT_DIR"))
                std::filesystem::copy_file(destination,std::filesystem::path(directory)/(std::string("jfm.")+format),std::filesystem::copy_options::overwrite_existing);
            std::filesystem::remove(destination);
        }
#else
        FAIL() << "Embedded Python is required for publication exports";
#endif
    }

    TEST(JFMProjectJobsTests, HzbProjectOpensWithoutRewritingTheSource)
    {
        const Path path("Prototypes/JFM/JFM-projects/HZB-project.yaml.jfm.yaml");
        std::string original, after, error;
        ASSERT_TRUE(TextFileIO::Load(path, original, error)) << error;
        auto bus = CreateRef<EventBus>();
        std::optional<JFMProject> loaded;
        auto subscription = bus->Subscribe<ProjectLoadCompleted>([&](const ProjectLoadCompleted &e) { loaded = e.project; });
        auto context = MakeTestJobContext();
        LoadProjectJob job(bus, path);
        job.Execute(context); bus->ProcessQueue();
        ASSERT_TRUE(loaded.has_value());
        EXPECT_GT(loaded->characteristics.size(), 10);
        EXPECT_EQ(loaded->characteristics.front().name, "ivd_HZB25_T181_L0");
        EXPECT_TRUE(loaded->characteristics.front().prefit.has_value());
        EXPECT_TRUE(loaded->characteristics.front().fit.has_value());
        ASSERT_TRUE(TextFileIO::Load(path, after, error)) << error;
        EXPECT_EQ(original, after);
    }
} // namespace SST::Prototypes::JFM




namespace SST::Prototypes::JFM {
class UnicodePaths : public testing::Test {
protected:
    const std::filesystem::path name = std::filesystem::u8path(u8"Za\u017c\u00f3\u0142\u0107_\u65e5\u672c_\U0001f600");
    Path root;
    void SetUp() override {
        root = Path::FromResolved(FileSystem::TempDirectoryPath() / "sst-au2-jfm" / name);
        FileSystem::CreateDirectories(root.Native());
    }
    void TearDown() override {
        std::error_code ec;
        FileSystem::RemoveAll(root.Native(), ec);
    }
};
TEST_F(UnicodePaths, CoreConfigAndLayoutRoundtrip) {
    const Path configPath = root / "install/app/config";
    auto manager = CreateRef<ConfigManager>(configPath);
    std::string error, text;
    ASSERT_TRUE(manager->Initialize(error)) << error;
    auto config = manager->GetConfig();
    config.log.filePath = root / name / "log.txt";
    config.ui.fontPath = (root / name / "font.ttf").Utf8();
    ASSERT_TRUE(TextFileIO::Save(Path::FromResolved(std::filesystem::u8path(config.ui.fontPath)), "font", error));
    YamlConfigSerializer codec;
    ASSERT_TRUE(codec.SerializeDefaultConfig(config, text, error)) << error;
    ASSERT_TRUE(TextFileIO::Save(ConfigManager::GetDefaultConfigPath(configPath), text, error)) << error;
    // The per-user layer intentionally overrides packaged defaults, including log paths.
    ASSERT_TRUE(codec.SerializeUserSettings(config, text, error)) << error;
    ASSERT_TRUE(TextFileIO::Save(ConfigManager::GetUserSettingsPath(configPath), text, error)) << error;
    ConfigManager reopened(configPath);
    ASSERT_TRUE(reopened.Initialize(error)) << error;
    EXPECT_EQ(reopened.GetConfig().log.filePath, config.log.filePath);
    const auto layout = Path::FromResolved(std::filesystem::u8path(reopened.GetConfig().layout.imGuiIniPath));
    ASSERT_TRUE(TextFileIO::Save(layout, "[Window][Unicode]\nPos=4,5\n", error)) << error;
    ASSERT_TRUE(TextFileIO::Load(layout, text, error)) << error;
    EXPECT_EQ(text, "[Window][Unicode]\nPos=4,5\n");
    EXPECT_EQ(reopened.ListIniFiles(layout.parent_path()), (std::vector<Path>{layout}));
    ConfigProfileStore profiles(manager);
    ASSERT_TRUE(profiles.Save(root.filename().Utf8(), config, error)) << error;
    ASSERT_EQ(profiles.Refresh().size(), 1);
    EXPECT_EQ(profiles.Entries()[0].name, root.filename().Utf8());
    ApplicationConfig loaded = config;
    ASSERT_TRUE(profiles.Load(profiles.Entries()[0].path, loaded, error)) << error;
    EXPECT_EQ(loaded.log.filePath, config.log.filePath);
    EXPECT_EQ(loaded.ui.fontPath, config.ui.fontPath);
}
TEST_F(UnicodePaths, CoreFontFileAndLogFile) {
    const auto source = FileSystem::CurrentPath() / "Prototypes/JFM/install/app/assets/fonts/DejaVuSans.ttf";
    ASSERT_TRUE(FileSystem::Exists(source));
    const auto font = root / (name.native() + std::filesystem::path(".ttf").native());
    std::filesystem::copy_file(source, font.Native(), std::filesystem::copy_options::overwrite_existing);
    const auto fonts = Platform::GetFontsFromDirectory(root, "Regression");
    ASSERT_EQ(fonts.size(), 1);
    EXPECT_EQ(fonts[0].path, font.Utf8());
    auto *context = ImGui::CreateContext();
    EXPECT_NE(ImGui::GetIO().Fonts->AddFontFromFileTTF(fonts[0].path.c_str(), 16), nullptr);
    ImGui::DestroyContext(context);
    LoggerOptions options;
    options.logToFile = true;
    options.logFilePath = root / (name.native() + std::filesystem::path(".log").native());
    Logger::Initialize(options);
    DS_LOG_INFO("au2-unicode-log-marker");
    Logger::Flush();
    const auto sessionLog = Logger::SessionDirectory() / "application.log";
    EXPECT_EQ(sessionLog.parent_path().parent_path().parent_path(), root);
    Logger::Shutdown();
    std::string text, error;
    ASSERT_TRUE(TextFileIO::Load(sessionLog, text, error)) << error;
    EXPECT_NE(text.find("au2-unicode-log-marker"), std::string::npos);
}
TEST_F(UnicodePaths, JFMProjectAndBundleRoundtrip) {
    auto bus = CreateRef<EventBus>();
    JFMProject project;
    project.id = "unicode-project";
    project.name = root.filename().Utf8();
    JFMCharacteristicInfo info;
    info.id = 1; info.name = "curve";
    info.plotColor=sst::ui::plot::Color{.25f,.5f,.75f,1};
    info.sourcePath = root / name / "source.dat";
    info.monteCarlo = JFMMonteCarloState{};
    info.monteCarlo->objective={"signed_sigma","A",0.,1e-5,.01,3.,2,0};
    info.monteCarlo->outputPath = root / name / "output";
    project.characteristics.push_back(info);
    project.scripts.push_back({"script", "custom", root / name / "custom.py", true, 0});
    const auto path = root / (name.native() + std::filesystem::path(".jfm.yaml").native());
    JFMProject loaded;
    bool completed = false;
    auto sub = bus->Subscribe<ProjectLoadCompleted>([&](const auto &event) { loaded = event.project; completed = true; });
    auto ctx = MakeTestJobContext();
    SaveProjectJob save(bus, path, project); save.Execute(ctx); bus->ProcessQueue();
    LoadProjectJob load(bus, path); load.Execute(ctx); bus->ProcessQueue();
    ASSERT_TRUE(completed);
    ASSERT_EQ(loaded.characteristics.size(), 1);
    EXPECT_EQ(loaded.characteristics[0].sourcePath, info.sourcePath);
    EXPECT_EQ(loaded.characteristics[0].monteCarlo->outputPath, info.monteCarlo->outputPath);
    EXPECT_EQ(loaded.scripts[0].path, project.scripts[0].path);
    JFMProjectBundleSnapshot snapshot; snapshot.project = project;
    JFMMonteCarloResult mc; mc.parameterNames = {"I0","A"}; mc.freeParameterCount = 2; mc.confidenceAvailable = false;
    JFMMonteCarloSample sample; sample.parameters = {1e-10,1.5}; sample.accepted = sample.converged = true;
    sample.solverConverged = false; sample.stopReason = "max_iter"; sample.fitMethod = "LMÃƒÆ’Ã‚Â¢ÃƒÂ¢Ã¢â€šÂ¬Ã‚Â ÃƒÂ¢Ã¢â€šÂ¬Ã¢â€žÂ¢NM";
    sample.lmStatus = 0; sample.restartCount=6; sample.flatDirections = true; sample.objectiveChiSquared = .125; mc.samples.push_back(sample);
    mc.voltage={0.,.1};mc.idealCurrent={-.03,.02};mc.currentSigma={.00123,.0006};mc.noisyCurrent={-.029,.021};
    snapshot.monteCarloResults.push_back({1,CreateRef<const JFMMonteCarloResult>(mc)});
    const auto bundle = root / "bundle.jfm";
    auto saved = JFMProjectBundleSerializer::Save(bundle, snapshot);
    ASSERT_TRUE(saved) << saved.Error().technicalDetails;
    ASSERT_TRUE(ExportJFMMonteCarloTsv(bundle/Path("mc/1"),mc,0.));
    std::string exported, exportError;
    ASSERT_TRUE(TextFileIO::Load(bundle / Path("mc/1/parameters.tsv"), exported, exportError)) << exportError;
    // Columns: iterations, accepted_legacy, accepted, solver_converged (jfmmc2 layout).
    EXPECT_NE(exported.find("\t0\t1\t1\t0\tmax_iter\t"), std::string::npos);
    auto opened = JFMProjectBundleSerializer::Load(bundle);
    ASSERT_TRUE(opened) << opened.Error().technicalDetails;
    EXPECT_EQ(opened->snapshot.project.characteristics[0].monteCarlo->outputPath, bundle / Path("mc/1"));
    EXPECT_EQ(opened->snapshot.project.characteristics[0].plotColor,info.plotColor);
    EXPECT_FALSE(opened->snapshot.project.characteristics[0].metadata.contains("plot_color"));
    ASSERT_EQ(opened->snapshot.monteCarloResults.size(),1);
    ASSERT_TRUE(opened->snapshot.monteCarloResults.front().result);
    const auto &roundtrip = *opened->snapshot.monteCarloResults.front().result;
    EXPECT_EQ(roundtrip.currentSigma,mc.currentSigma); EXPECT_EQ(roundtrip.idealCurrent,mc.idealCurrent);
    EXPECT_EQ(opened->snapshot.project.characteristics[0].monteCarlo->objective.mode,"signed_sigma");
    EXPECT_DOUBLE_EQ(opened->snapshot.project.characteristics[0].monteCarlo->objective.sigmaAbsolute,1e-5);
    EXPECT_FALSE(roundtrip.confidenceAvailable); ASSERT_EQ(roundtrip.samples.size(),1);
    EXPECT_TRUE(roundtrip.samples.front().accepted); EXPECT_FALSE(roundtrip.samples.front().solverConverged);
    EXPECT_EQ(roundtrip.samples.front().restartCount,6);
    EXPECT_EQ(roundtrip.samples.front().stopReason,"max_iter");
    EXPECT_EQ(roundtrip.samples.front().fitMethod,"LMÃƒÆ’Ã‚Â¢ÃƒÂ¢Ã¢â€šÂ¬Ã‚Â ÃƒÂ¢Ã¢â€šÂ¬Ã¢â€žÂ¢NM"); EXPECT_EQ(roundtrip.samples.front().lmStatus,0);
    EXPECT_TRUE(roundtrip.samples.front().flatDirections); EXPECT_DOUBLE_EQ(roundtrip.samples.front().objectiveChiSquared,.125);
    EXPECT_EQ(roundtrip.noisyCurrent,mc.noisyCurrent);
    std::string fitting;
    ASSERT_TRUE(TextFileIO::Load(bundle/Path("analysis/fitting.yaml"),fitting,exportError));
    auto legacy=YAML::Load(fitting);
    auto files=legacy["characteristics"][0]["monte_carlo_files"];
    files.remove("hdf5"); files["parameters"]="mc/1/parameters.tsv"; files["noise"]="mc/1/noise.tsv";
    std::ostringstream yaml; yaml << legacy;
    ASSERT_TRUE(TextFileIO::Save(bundle/Path("analysis/fitting.yaml"),yaml.str(),exportError));
    auto migrated=JFMProjectBundleSerializer::Load(bundle); ASSERT_TRUE(migrated);
    ASSERT_EQ(migrated->snapshot.monteCarloResults.size(),1);
    EXPECT_EQ(migrated->snapshot.monteCarloResults[0].result->samples[0].parameters,mc.samples[0].parameters);
    ASSERT_TRUE(JFMProjectBundleSerializer::Save(bundle,migrated->snapshot));
    auto reopened=JFMProjectBundleSerializer::Load(bundle); ASSERT_TRUE(reopened);
    EXPECT_EQ(reopened->snapshot.monteCarloResults[0].result->noisyCurrent,mc.noisyCurrent);
}
TEST(JFMProjectJobsTests, NanobindColourKeepsLegacyMetadataAtBindingEdge) {
#if DS_PYTHON_CAPI_AVAILABLE
    auto runtime=EnsurePythonRuntimeForBridgeTests();ASSERT_TRUE(runtime);
    PythonGilAcquireScope gil;ASSERT_TRUE(gil.IsActive());
    namespace nb=nanobind;
    auto info=nb::module_::import_("sst_jfm").attr("JFMCharacteristicInfo")();
    nb::dict metadata;metadata["plot_color"]="0.25,0.5,0.75,1";metadata["sample"]="A";
    info.attr("metadata")=metadata;
    const auto& typed=nb::cast<JFMCharacteristicInfo&>(info);
    EXPECT_EQ(typed.plotColor,(std::optional<sst::ui::plot::Color>{{.25f,.5f,.75f,1}}));
    EXPECT_FALSE(typed.metadata.contains("plot_color"));EXPECT_EQ(typed.metadata.at("sample"),"A");
    EXPECT_EQ(nb::cast<std::string>(info.attr("metadata")["plot_color"]),"0.25,0.5,0.75,1");
    info.attr("plot_color")=nb::none();EXPECT_FALSE(typed.plotColor);
    EXPECT_FALSE(nb::cast<nb::dict>(info.attr("metadata")).contains("plot_color"));
#endif
}

TEST_F(UnicodePaths, EmbeddedPythonPathAndImport) {
#if DS_PYTHON_CAPI_AVAILABLE
    auto runtime = EnsurePythonRuntimeForBridgeTests();
    ASSERT_TRUE(runtime) << runtime.Error().technicalDetails;
    const auto moduleRoot = root / name;
    std::string error;
    ASSERT_TRUE(TextFileIO::Save(moduleRoot / "au2_unicode_module.py", "value = 42\n", error)) << error;
    const auto source = RealDataPath("C002/IVT C002_Z015_6/IV_C002_Z015_6_300,0K.dat");
    if (!FileSystem::Exists(source.Native()))
        GTEST_SKIP() << "JFM real-measurement file missing: " << source.Utf8() << "; set SST_JFM_REAL_DATA to the data root";
    const auto target = root / (name.native() + std::filesystem::path("_300K.dat").native());
    std::filesystem::copy_file(source.Native(), target.Native(), std::filesystem::copy_options::overwrite_existing);
    PythonGilAcquireScope gil;
    ASSERT_TRUE(gil.IsActive());
    {
        ASSERT_TRUE(ConfigureJFMPythonPaths(moduleRoot));
        EXPECT_EQ(nanobind::cast<int>(nanobind::module_::import_("au2_unicode_module").attr("value")), 42);
        auto info = nanobind::module_::import_("sst_jfm").attr("JFMCharacteristicInfo")();
        info.attr("source_path") = nanobind::str(target.Utf8().c_str());
        EXPECT_EQ(nanobind::cast<JFMCharacteristicInfo &>(info).sourcePath, target);
        EXPECT_EQ(nanobind::cast<std::string>(info.attr("source_path")), target.Utf8());
        JFMPythonImportBridge bridge(ResolveJFMPythonRoot(ApplicationConfig{}, Path::FromResolved(FileSystem::CurrentPath())));
        auto result = bridge.ImportFiles({target}, {});
        EXPECT_TRUE(result) << (result ? "" : result.Error().technicalDetails);
        if (result) {
            ASSERT_FALSE(result->characteristics.empty());
            EXPECT_EQ(result->characteristics[0].info.sourcePath, target);
        }
    }
#else
    GTEST_SKIP() << "Embedded Python unavailable";
#endif
}
    TEST(JFMProjectJobsTests, NanobindFitAcceptsJsonAndMethodKeyword)
    {
#if DS_PYTHON_CAPI_AVAILABLE
        const auto start = std::chrono::steady_clock::now();
        auto runtime=EnsurePythonRuntimeForBridgeTests(); ASSERT_TRUE(runtime);
        std::cout << "JFM timing runtime_start_ms="
                  << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now()-start).count()
                  << std::endl;
        if (const auto* portable = std::getenv("SST_PORTABLE_ROOT"); portable &&
            FileSystem::Exists((Path(portable) / "python/jfm_import/__init__.py").Native()))
            EXPECT_EQ(ResolveJFMPythonRoot(ApplicationConfig{}), Path(portable) / "python");
        std::optional<PythonGilAcquireScope> gil{std::in_place};
        const int status=PyRun_SimpleString(R"PY(
import time
_import_start = time.perf_counter()
import json, math, sst_jfm
import numpy as np
print(f"JFM timing imports_ms={(time.perf_counter()-_import_start)*1000:.3f}", flush=True)
def timed_fit(request, **kwargs):
    start = time.perf_counter()
    result = sst_jfm.fit(request, **kwargs)
    elapsed = time.perf_counter() - start
    print(f"JFM timing fit method={kwargs.get('method', 'lm')} samples={request.get('samples', 0)} "
          f"objective={request.get('objective_mode', 'auto')} ms={elapsed*1000:.3f}", flush=True)
    assert elapsed < 2., f"Tiny JFM fit took {elapsed:.3f}s"
    return result
q = dict(voltage_V=[.1+i*.02 for i in range(30)], temperature_K=300.,
         model_id="SD-0", parameters=dict(I0_A=1e-10,ideality_factor=1.5))
q["current_A"]=[1e-10*math.exp(v/(1.5*1.380649e-23/1.602176634e-19*300.)) for v in q["voltage_V"]]
for method in ("lm", "nm"):
    r=timed_fit(q,method=method)
    assert r["ok"], r
    assert r["fit_method"] in (("LM", "LM\u2192NM") if method == "lm" else ("NM",)), r
    assert "I0_A" in r["parameters"] and "ideality_factor" in r["parameters"], r
    json.dumps(r,allow_nan=False,default=lambda a:a.tolist())

mc=timed_fit(dict(q,samples=2,noise_percent=0.,start_perturbation_percent=0.,
                   fixed_parameters=["I0_A"],bounds={"ideality_factor":[.5,3.]}),method="lm")
assert mc["ok"], mc
assert mc["parameter_names"] == ["I0_A","ideality_factor"], mc
assert all(sample["accepted"] for sample in mc["samples"]), mc
for mode in ("signed_sigma","isc_shift"):
    light=dict(q,model_id="SD-0-I_ph",parameters=dict(I0_A=1e-10,ideality_factor=1.5,Iph_A=.03),objective_mode=mode,sigma_abs_A=1e-5)
    light["voltage_V"]=[-.1+i*.02 for i in range(45)]
    light["current_A"]=[1e-10*math.exp(v/(1.5*1.380649e-23/1.602176634e-19*300.))-.03 for v in light["voltage_V"]]
    r=timed_fit(light)
    assert r["ok"], r
    assert r["objective"]["mode"]==mode and r["objective"]["sigma_abs_A"]==1e-5, r
    json.dumps(r,allow_nan=False,default=lambda a:a.tolist())
json.dumps(mc,allow_nan=False,default=lambda a:a.tolist())
# Native MC uses the same command/job implementation and returns typed quality and NumPy bulk data.
import numpy as np
settings=sst_jfm.FitSettings()
settings.samples=8; settings.save_samples=False; settings.prefer_gpu=False
settings.objective="signed_sigma";settings.sigma_abs_A=1e-8
settings.mc_iterations=40;settings.recovery="hybrid_v1"
native=sst_jfm.fit_native(np.asarray(q["voltage_V"]),np.asarray(q["current_A"]),300.,"SD-0",dict(I0=1e-10,A=1.5),settings)
assert native.job_id>0
native_mc=native.monte_carlo
assert len(native_mc.uncertainty)==2
assert native.fit.minimum_status != sst_jfm.MinimumStatus.unchecked
for quality in native_mc.uncertainty:
    assert quality.minimum_status == native.fit.minimum_status
    if native.fit.minimum_status == sst_jfm.MinimumStatus.failed:
        assert quality.interval68 is None and quality.interval95 is None
        assert quality.interval_unavailable_reason == "point_minimum_check_failed"
    if quality.interval68 is None:
        assert quality.interval95 is None and quality.interval_unavailable_reason
    else:
        if not quality.profile_likelihood:
            assert quality.interval68 == [quality.quantiles[1], quality.quantiles[3]]
            assert quality.interval95 == [quality.quantiles[0], quality.quantiles[4]]
        assert quality.interval_unavailable_reason == ""

assert all(quality.draws==8 and quality.finite_count==8 for quality in native_mc.uncertainty)
matrix=native_mc.parameters
assert isinstance(matrix,np.ndarray) and matrix.shape==(8,2) and matrix.dtype==np.float64 and not matrix.flags.writeable
saved_matrix=matrix.copy()
del native_mc,native
import gc;gc.collect()
np.testing.assert_array_equal(matrix,saved_matrix)
try:
    sst_jfm.fit_native(np.array([.1]),np.array([.1,.2]),300.,"SD-0",dict(I0=1e-10,A=1.5),settings)
    raise AssertionError("mismatched arrays accepted")
except ValueError as error:
    assert "jfm.fit.validation" in str(error)

import pathlib, tempfile
with tempfile.TemporaryDirectory(prefix="jfm-speed1-") as folder:
    stored=timed_fit(dict(q,samples=2,save_samples=True,output_directory=folder,
        export_samples_tsv_directory=str(pathlib.Path(folder)/"export")))
    assert stored["ok"] and stored["sample_save_status"]=="saved", stored
    assert (pathlib.Path(stored["sample_directory"])/"samples.h5").is_file(), stored
    assert (pathlib.Path(folder)/"export/parameters.tsv").is_file()
    assert (pathlib.Path(folder)/"export/noise.tsv").is_file()
    json.dumps(stored,allow_nan=False,default=lambda a:a.tolist())
    assert stored["export_ok"], stored
    assert timed_fit(dict(q,export_samples_tsv_directory=folder))["error"]["code"]=="jfm.fit.validation"
    bad=pathlib.Path(folder)/"file"; bad.write_text("keep")
    failed_export=timed_fit(dict(q,samples=2,export_samples_tsv_directory=str(bad)))
    assert failed_export["ok"] and not failed_export["export_ok"], failed_export
    assert len(failed_export["samples"])==2 and failed_export["sample_export_error"]["code"]=="jfm.mc.export", failed_export
density_q=dict(q,parameters=dict(I0_A_per_cm2=1e-10,ideality_factor=1.5))
density_q["current_density_A_per_cm2"]=density_q.pop("current_A")
wrong_units=timed_fit(dict(density_q,sigma_abs_A=1e-6))
assert not wrong_units["ok"] and wrong_units["error"]["code"]=="jfm.fit.validation", wrong_units
floor_density=timed_fit(dict(density_q,objective_mode="signed_sigma",sigma_abs_A_per_cm2=1e-6))
assert floor_density["ok"] and floor_density["objective"]["sigma_abs_A_per_cm2"]==1e-6, floor_density
json.dumps(floor_density,allow_nan=False,default=lambda a:a.tolist())
density=timed_fit(dict(density_q,samples=2,noise_percent=0.,start_perturbation_percent=0.))
assert density["ok"], density
assert density["parameter_names"] == ["I0_A_per_cm2","ideality_factor"], density
np.testing.assert_array_equal(density["ideal_current_density_A_per_cm2"],mc["ideal_current_A"])
assert "current_A" not in density and "noisy_current_A" not in density, density
json.dumps(density,allow_nan=False,default=lambda a:a.tolist())

assert timed_fit(q,method="invalid")["error"]["code"] == "jfm.fit.validation"
bad=dict(q,parameters=dict(I0=1e-10,A=1.5))
assert timed_fit(bad)["error"]["code"] == "jfm.fit.validation"

# Campaign dict entry reaches the same typed Core command/job as the panel.
curve=dict(voltage_V=q["voltage_V"],current_A=q["current_A"],temperature_K=300.,model_id="SD-0",
           initial_parameters=dict(I0=1e-10,A=1.5),fit_range_V=[.1,.68])
plan=sst_jfm.campaign(dict(operation="create",curves=[curve],models=["SD-0","SD-Rs"],noise_percent=[1.,2.],
                        sample_counts=[4],seeds=[42],chunk_size=1,fit_max_iterations=30,mc_max_iterations=30))
assert plan["ok"] and len(plan["cells"])==4, plan
queued=sst_jfm.campaign(dict(operation="submit",project_id=plan["project_id"],campaign_id=plan["campaign_id"]))
assert queued["ok"] and len(set(queued["run_ids"]))==4, queued
end=time.monotonic()+30
while True:
    state=sst_jfm.campaign(dict(operation="status",project_id=plan["project_id"],campaign_id=plan["campaign_id"]))
    if all(r["status"] in ("completed","failed","cancelled") for r in state["runs"]): break
    assert time.monotonic()<end, state
    time.sleep(.005)
assert all(r["status"]=="completed" and r["durable"]==4 for r in state["runs"]), state
result=sst_jfm.campaign(dict(operation="results",project_id=plan["project_id"],run_id=queued["run_ids"][0],include_samples=True))
assert result["ok"] and len(result["samples"])==4, result
json.dumps(result,allow_nan=False,default=lambda a:a.tolist())
# JFMX-CMP-C2-Python: real nanobind dict calls verify multi-chunk persistence and exact cache.
assert all(r["committed_chunks"]==4 and r["running"]==0 for r in state["runs"]), state
cached=sst_jfm.campaign(dict(operation="submit",project_id=plan["project_id"],campaign_id=plan["campaign_id"],cell_ids=[plan["cells"][0]["cell_id"]]))
assert cached["ok"], cached
end=time.monotonic()+30
while True:
    state=sst_jfm.campaign(dict(operation="status",project_id=plan["project_id"]))
    hit=next(r for r in state["runs"] if r["run_id"]==cached["run_ids"][0])
    if hit["status"] in ("completed","failed"): break
    assert time.monotonic()<end, state
    time.sleep(.005)
assert hit["status"]=="completed" and hit["reused_population_run_id"]==queued["run_ids"][0], hit
copy=sst_jfm.campaign(dict(operation="results",project_id=plan["project_id"],run_id=hit["run_id"],include_samples=True))
for a,b in zip(copy["samples"],result["samples"],strict=True):
    np.testing.assert_array_equal(a["parameters"],b["parameters"])
    assert {k:v for k,v in a.items() if k!="parameters"}=={k:v for k,v in b.items() if k!="parameters"}
assert sst_jfm.campaign(dict(operation="purge_cache",project_id=plan["project_id"],campaign_id=plan["campaign_id"]))["ok"]
assert not sst_jfm.campaign(dict(operation="resume",project_id=plan["project_id"],run_ids=[hit["run_id"]]))["ok"]

# Runtime fit/campaign adapters must work with all text codecs disabled.
def forbidden_codec(*args,**kwargs):
    raise AssertionError("in-process JSON/text codec called")
old_dumps,old_loads=json.dumps,json.loads
json.dumps=json.loads=forbidden_codec
try:
    direct=sst_jfm.fit(dict(q,samples=2,include_noisy_current=False,noise_percent=0.,start_perturbation_percent=0.))
    assert direct["ok"] and "noisy_current_A" not in direct,direct
    assert isinstance(direct["voltage_V"],np.ndarray) and not direct["voltage_V"].flags.writeable
    draws=direct["samples"][0]["parameters"];saved=draws.copy();del direct
    gc.collect();np.testing.assert_array_equal(draws,saved)
    try:
        draws.flags.writeable=True
    except ValueError:
        pass
    else:
        raise AssertionError("immutable owner allowed a writable view")
    assert sst_jfm.campaign(dict(operation="status",project_id=plan["project_id"]))["ok"]
    native_request=sst_jfm.CampaignRequest();native_request.project_id=plan["project_id"]
    native_request.operation=sst_jfm.CampaignOperation.create
    definition=sst_jfm.CampaignDefinition();definition.curves=[plan["cells"][0]["curve_id"]]
    model=sst_jfm.ModelPlan();model.model_id="SD-0";definition.models=[model]
    definition.noise_percent=[1.];definition.sample_counts=[4];definition.seeds=[42];definition.chunk_size=2
    campaign_settings=sst_jfm.FitSettings();campaign_settings.fit_iterations=30;campaign_settings.mc_iterations=30;campaign_settings.sigma_absolute=0.
    definition.settings=campaign_settings;native_request.definition=definition
    native_plan=sst_jfm.campaign_native(native_request)
    native_request.operation=sst_jfm.CampaignOperation.submit;native_request.campaign_id=native_plan.campaign_id
    native_queued=sst_jfm.campaign_native(native_request)
    end=time.monotonic()+30
    while True:
        records=sst_jfm.campaign_runs(native_request.project_id)
        run=next(r for r in records if r.run_id==native_queued.run_ids[0])
        if run.status in (sst_jfm.RunStatus.completed,sst_jfm.RunStatus.failed):break
        assert time.monotonic()<end;time.sleep(.002)
    assert run.status==sst_jfm.RunStatus.completed,run.error
    samples=sst_jfm.campaign_samples(native_request.project_id,run.run_id)
    assert samples.sample_count==4 and samples.current_unit=="A"
    amp_matrix=samples.parameters
    view=samples.sample(0).parameters;saved=view.copy();del samples,records,run,native_plan
    gc.collect();np.testing.assert_array_equal(view,saved)
    density_curve=dict(curve,current_density_A_per_cm2=curve["current_A"])
    del density_curve["current_A"]
    density_plan=sst_jfm.campaign(dict(operation="create",curves=[density_curve],models=["SD-0"],noise_percent=[1.],
        sample_counts=[4],seeds=[42],chunk_size=2,fit_max_iterations=30,mc_max_iterations=30))
    assert density_plan["ok"],density_plan
    density_request=sst_jfm.CampaignRequest();density_request.operation=sst_jfm.CampaignOperation.submit
    density_request.project_id=density_plan["project_id"];density_request.campaign_id=density_plan["campaign_id"]
    density_queued=sst_jfm.campaign_native(density_request)
    end=time.monotonic()+30
    while True:
        density_run=next(r for r in sst_jfm.campaign_runs(density_request.project_id) if r.run_id==density_queued.run_ids[0])
        if density_run.status in (sst_jfm.RunStatus.completed,sst_jfm.RunStatus.failed):break
        assert time.monotonic()<end;time.sleep(.002)
    assert density_run.status==sst_jfm.RunStatus.completed,density_run.error
    density_samples=sst_jfm.campaign_samples(density_request.project_id,density_run.run_id)
    assert density_samples.current_unit=="A/cm2"
    assert density_samples.parameter_fields==["I0_A_per_cm2","ideality_factor"]
    np.testing.assert_array_equal(density_samples.parameters,amp_matrix)
finally:
    json.dumps,json.loads=old_dumps,old_loads
for bad in (dict(q,seed=-1),dict(q,seed=2**32),dict(q,seed=1.5),dict(q,max_iterations=1.5),
            dict(q,current_A=[float("nan")]*30),dict(q,fit_range_V=[.6,.1]),dict(q,temperature_K=True),dict(q,noise_percent=True),
            dict(q,current_A=np.ones(30,dtype=np.complex128)),dict(q,voltage_V=np.ones(30,dtype=bool)),
            dict(q,current_A=[True]+q["current_A"][1:]),dict(q,current_A=["1"]*30),dict(q,voltage_V=.1,current_A=.1,fit_range_V=[.1,.2])):
    failure=sst_jfm.fit(bad)
    assert not failure["ok"] and failure["error"]["code"]=="jfm.fit.validation",failure
try:
    sst_jfm.fit_native(np.ones(30,dtype=np.complex128),np.ones(30),300.,"SD-0",dict(I0=1e-10,A=1.5),settings)
except TypeError:
    pass
else:
    raise AssertionError("complex input silently cast to real")


)PY");
        EXPECT_EQ(status,0);
        if (std::getenv("SST_RUN_PYTEST"))
            EXPECT_EQ(PyRun_SimpleString(
                "import json, os, sys\n"
                "sys.path.extend(json.loads(os.environ['SST_ROOT_PYTHON_PATHS']))\n"
                "import pytest\n"
                "pytest_result = pytest.main([os.environ['SST_RUN_PYTEST'], '-q', '-p', 'no:cacheprovider', '--durations=20'])\n"
                "sys.stdout.flush(); sys.stderr.flush()\n"
                "assert pytest_result == 0\n"), 0);
        gil.reset();
#endif
    }

    TEST(JFMProjectJobsTests, ReleasedGilAllowsAnotherPythonSection)
    {
#if DS_PYTHON_CAPI_AVAILABLE
        auto runtime = EnsurePythonRuntimeForBridgeTests();
        ASSERT_TRUE(runtime) << runtime.Error().technicalDetails;
        std::promise<void> released, acquired;
        auto ready = released.get_future(), entered = acquired.get_future();
        std::atomic<bool> overlapped = false;
        std::thread first([&] {
            PythonGilAcquireScope gil;
            auto *state = PyEval_SaveThread();
            released.set_value();
            overlapped = entered.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
            PyEval_RestoreThread(state);
        });
        std::thread second([&] { ready.wait(); PythonGilAcquireScope gil; acquired.set_value(); });
        first.join(); second.join();
        EXPECT_TRUE(overlapped);
#endif
    }


    TEST(JFMRecoveryProcess, KillDuringImportKeepsDirtyDocument)
    {
        const char* mode=std::getenv("SST_JFM_RECOVERY_TEST_MODE");
        if(!mode) return;
        const auto root=Path::FromResolved(std::filesystem::current_path());
        const auto original=root/"original.jfmb";
        const auto recoveryRoot=root/"recovery";
        auto workspace=CreateRef<JFMWorkspaceStore>();
        if(std::string(mode)=="write") {
            const auto handle=workspace->CreateProject("Original on disk");
            ASSERT_TRUE(JFMProjectBundleSerializer::Save(original,*workspace->CaptureProjectBundle(handle)));
            ASSERT_TRUE(workspace->RenameProject(handle,"Unsaved before import"));
            ProjectRecovery recovery(recoveryRoot);
            const auto checkpoint=[&] {
                ProjectRecoveryPlan plan(recovery); PrepareJFMRecovery(workspace,plan);
                ASSERT_EQ(plan.writes.size(),1u);
                recovery.Begin();
                for(const auto& item:plan.writes)
                    recovery.Save(item.key,item.revision,item.original,item.extension.c_str(),item.write);
                recovery.End();
            };
            checkpoint();
            ASSERT_FALSE(::testing::Test::HasFatalFailure());
            const auto input=root/"import.dat";
            std::string error;
            ASSERT_TRUE(TextFileIO::Save(input,"0 0\n1 1\n",error)) << error;
            auto bus=CreateRef<EventBus>();
            JFMImportJob importer(bus,{input},Path{},JFMImportOptions{},handle);
            workspace->SetImportRunning(handle,true);
            std::promise<void> entered;
            auto importing=entered.get_future();
            std::promise<void> release;
            auto gate=release.get_future().share();
            std::jthread worker([&] {
                JobContext context({},[&](const std::string& stage) {
                    if(stage=="Python import") { entered.set_value(); gate.wait(); }
                },{},{},[]{return false;});
                importer.Execute(context);
            });
            struct Release { std::promise<void>& signal; ~Release(){signal.set_value();} } unblock{release};
            ASSERT_EQ(importing.wait_for(std::chrono::seconds(10)),std::future_status::ready);
            ASSERT_TRUE(workspace->IsImportRunning(handle));
            checkpoint();
            ASSERT_FALSE(::testing::Test::HasFatalFailure()); // Unchanged dirty revision must still be visited during import.
            ASSERT_TRUE(workspace->RenameProject(handle,"Unsaved during import"));
            checkpoint();
            ASSERT_FALSE(::testing::Test::HasFatalFailure()); // A new revision must also be captured while the import job is active.
            ASSERT_TRUE(TextFileIO::Save(root/"kill-ready","import active; checkpoints complete",error)) << error;
            gate.wait(); // The process harness kills this writer before import completion.
        } else {
            const auto candidates=ProjectRecovery::Candidates(recoveryRoot);
            ASSERT_EQ(candidates.size(),1u);
            auto restored=JFMProjectBundleSerializer::Load(candidates.front().snapshot);
            ASSERT_TRUE(restored);
            EXPECT_EQ(restored->snapshot.project.name,"Unsaved during import");
            auto disk=JFMProjectBundleSerializer::Load(original);
            ASSERT_TRUE(disk); EXPECT_EQ(disk->snapshot.project.name,"Original on disk");
            const auto handle=workspace->AttachProjectBundle(std::move(restored->snapshot),{},true,true);
            EXPECT_TRUE(workspace->IsDirty(handle));
            EXPECT_FALSE(workspace->GetProjectPath(handle).has_value());
            ASSERT_TRUE(JFMProjectBundleSerializer::Save(root/"restored-copy.jfmb",*workspace->CaptureProjectBundle(handle)));
            disk=JFMProjectBundleSerializer::Load(original);
            ASSERT_TRUE(disk); EXPECT_EQ(disk->snapshot.project.name,"Original on disk");
            ProjectRecovery::Discard(candidates.front());
            EXPECT_TRUE(ProjectRecovery::Candidates(recoveryRoot).empty());
        }
    }

}

#include "Presentation/Panels/ImportStatusPanel.hpp"
#include "Core/Notifications/NotificationEvents.hpp"
namespace SST::Prototypes::JFM {
TEST(JFMUIFix, FailedReloadNamesEveryCurveOpensStatusAndNotifies) {
    auto bus=CreateRef<EventBus>();auto store=CreateRef<JFMWorkspaceStore>();IOLayer io(bus);
    const auto project=store->GetActiveProjectHandle();
    RegisterJFMIOHandlers(io,{bus,store,{},{},{},Path{"missing-python"}});
    ImportStatusPanel panel(store,"Import Status",false,bus);
    JFMProject source;
    for (int i=1;i<=2;++i) {JFMCharacteristicInfo info;info.id=i;info.name="Curve "+std::to_string(i);info.sourcePath=Path{"missing-shared-source.dat"};source.characteristics.push_back(info);}
    std::vector<std::string> warnings;
    auto warningSubscription=bus->Subscribe<ProjectDataMaterializationCompleted>([&](const auto& event){warnings=event.warnings;});
    int notifications=0;auto notificationSubscription=bus->Subscribe<NotificationRequestedEvent>([&](const auto& event){++notifications;EXPECT_NE(event.notification.message.find("Fix:"),std::string::npos);});
    MaterializeProjectDataJob job(bus,source,Path{"missing-python"},project);
    auto context=MakeTestJobContext();job.Execute(context);bus->ProcessQueue();bus->ProcessQueue();
    ASSERT_EQ(warnings.size(),2u);EXPECT_NE(warnings[0].find("Curve 1"),std::string::npos);EXPECT_NE(warnings[1].find("Curve 2"),std::string::npos);
    EXPECT_NE(warnings[0].find("Fix:"),std::string::npos);EXPECT_TRUE(panel.IsVisible());EXPECT_EQ(notifications,1);
    EXPECT_EQ(store->GetLastImportWarnings().size(),2u);
}
TEST(JFMUIFix, OwnerProjectMaterializesAllNumericDataWithoutPython) {
    const Path path("Prototypes/JFM/JFM-projects/HZB-project.yaml.jfm.yaml");
    std::string text,error;ASSERT_TRUE(TextFileIO::Load(path,text,error));auto project=JFMProjectYamlSerializer::Deserialize(text);ASSERT_TRUE(project);
    if (std::getenv("SST_JFM_REAL_DATA"))
        for (auto& info:project->characteristics) info.sourcePath=RealDataPath(("dat/" + info.sourcePath.filename().Utf8()).c_str());
    if (!FileSystem::Exists(project->characteristics.front().sourcePath.Native())) GTEST_SKIP() << "Set SST_JFM_REAL_DATA to the measurement root.";
    auto bus=CreateRef<EventBus>();std::vector<JFMCharacteristicRecord> records;std::vector<std::string> warnings;
    auto subscription=bus->Subscribe<ProjectDataMaterializationCompleted>([&](const auto& event){records=event.characteristics;warnings=event.warnings;});
    auto context=MakeTestJobContext();MaterializeProjectDataJob job(bus,project.Value(),Path{"missing-python-root"});job.Execute(context);bus->ProcessQueue();
    EXPECT_EQ(records.size(),project->characteristics.size());EXPECT_TRUE(warnings.empty());
    for (const auto& curve:records) {ASSERT_TRUE(curve.data);EXPECT_GT(curve.data->voltage.size(),10u);}
}
}

#include "IO/JFMRefresh.hpp"
#include "App/JFMCommands.hpp"
#include <fstream>
namespace SST::Prototypes::JFM {
namespace {
struct RefreshTestDirectory {
    std::filesystem::path root = FileSystem::TempDirectoryPath() / ("sst-jfm-refresh-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    RefreshTestDirectory() {
        while (!std::filesystem::create_directory(root)) root += "-";
    }
    ~RefreshTestDirectory() {
        std::error_code error;
        std::filesystem::remove_all(root, error);
        EXPECT_FALSE(error) << "Cannot clean refresh fixtures: " << error.message();
    }
};
Path RefreshTestFile(const char* name) {
    static const RefreshTestDirectory directory;
    return Path::FromResolved(directory.root) / Path(name);
}
void WriteRefreshData(const Path& path,double scale=1) {
    std::ofstream out(path.Native()); out<<"Voltage Current\n";
    for (int i=0;i<48;++i) { const double v=0.02+0.7*i/47.; out<<v<<' '<<scale*EvaluateJFMCurrent("SD-0",v,300,{{"I0",1e-10},{"A",1.5}})<<'\n'; }
}
RefreshCompleted RefreshForTest(JFMProjectStateSnapshot state,bool force=false,std::vector<CharacteristicId> ids={}) {
    auto bus=CreateRef<EventBus>(); RefreshCompleted result;
    auto subscription=bus->Subscribe<RefreshCompleted>([&](const auto& event) { result=event; });
    auto context=MakeTestJobContext();
    JFMRefreshJob job(bus,1,std::move(state),std::move(ids),force,Path("Prototypes/JFM/python"));
    job.Execute(context); bus->ProcessQueue(); return result;
}
JFMProjectStateSnapshot RefreshState(const Path& path) {
    JFMPythonImportBridge importer(Path("Prototypes/JFM/python"));
    auto data=importer.ImportFiles({path},{},{});
    EXPECT_TRUE(data) << (data ? "" : data.Error().technicalDetails); if (!data || data->characteristics.empty()) return {};
    auto c=std::move(data->characteristics.front()); c.info.id=1;
    c.info.sourceFingerprint=ReadJFMSourceFingerprint(path);
    JFMProjectStateSnapshot state; state.project.characteristics.push_back(c.info);
    state.characteristicData[1]=CreateRef<const JFMCharacteristicData>(std::move(c.data)); return state;
}
}
TEST(JFMRefreshTests, TemporaryDirectoriesArePrivateAndCleanedUp) {
    std::filesystem::path firstRoot, secondRoot;
    {
        const RefreshTestDirectory first, second;
        firstRoot = first.root; secondRoot = second.root;
        EXPECT_NE(firstRoot, secondRoot);
        EXPECT_TRUE(std::filesystem::equivalent(firstRoot.parent_path(), FileSystem::TempDirectoryPath()));
        EXPECT_TRUE(std::filesystem::is_directory(secondRoot));
        WriteRefreshData(Path::FromResolved(firstRoot / "cleanup.dat"));
        EXPECT_TRUE(std::filesystem::is_regular_file(firstRoot / "cleanup.dat"));
    }
    EXPECT_FALSE(std::filesystem::exists(firstRoot));
    EXPECT_FALSE(std::filesystem::exists(secondRoot));
}
TEST(JFMRefreshTests, SkipsUnchangedUnlessForcedAndDetectsSameSizeSameTimeEdit) {
    auto path=RefreshTestFile("refresh_300K.dat"); WriteRefreshData(path);
    auto state=RefreshState(path); ASSERT_EQ(state.project.characteristics.size(),1u);
    auto skipped=RefreshForTest(state); EXPECT_EQ(skipped.skipped,1u); EXPECT_EQ(skipped.refreshed,0u);
    auto forced=RefreshForTest(state,true); EXPECT_EQ(forced.refreshed,1u); EXPECT_TRUE(forced.warnings.empty());
    const auto time=std::filesystem::last_write_time(path.Native());
    std::string text,error; ASSERT_TRUE(TextFileIO::Load(path,text,error));
    auto pos=text.find("e-"); ASSERT_NE(pos,std::string::npos); text[pos-1]=text[pos-1]=='1'?'2':'1';
    ASSERT_TRUE(TextFileIO::Save(path,text,error)); std::filesystem::last_write_time(path.Native(),time);
    auto changed=RefreshForTest(state); EXPECT_EQ(changed.refreshed,1u); EXPECT_EQ(changed.skipped,0u);
}
TEST(JFMRefreshTests, MultiSeriesKeepsSplitKeysAndPerSeriesState) {
    const auto path=RefreshTestFile("multi_300K.dat");std::string error;
    ASSERT_TRUE(TextFileIO::Save(path,"V;I_300K;I_310K\n0;1;2\n1;3;4\n",error));
    JFMPythonImportBridge bridge(Path("Prototypes/JFM/python"));
    auto imported=bridge.ImportFiles({path},{},{});ASSERT_TRUE(imported);ASSERT_EQ(imported->characteristics.size(),2u);
    JFMProjectStateSnapshot state;
    for(std::size_t i=0;i<2;++i) {
        auto& c=imported->characteristics[i];c.info.id=i+1;
        c.info.temperatureK=350+i;c.info.temperatureSource="manual";c.info.name="custom "+std::to_string(i);
        state.project.characteristics.push_back(c.info);
        state.characteristicData[i+1]=CreateRef<const JFMCharacteristicData>(std::move(c.data));
    }
    ASSERT_TRUE(TextFileIO::Save(path,"V;I_300K;I_310K\n0;5;6\n1;7;8\n",error));
    auto refreshed=RefreshForTest(state,true);ASSERT_TRUE(refreshed.snapshot);EXPECT_EQ(refreshed.refreshed,2u);
    EXPECT_EQ(refreshed.snapshot->characteristicData[1]->current,(std::vector<double>{5,7}));
    EXPECT_EQ(refreshed.snapshot->characteristicData[2]->current,(std::vector<double>{6,8}));
    for(std::size_t i=0;i<2;++i) {
        const auto& c=refreshed.snapshot->project.characteristics[i];
        EXPECT_EQ(c.sourceRecordKey,state.project.characteristics[i].sourceRecordKey);
        EXPECT_EQ(c.temperatureK,350+i);EXPECT_EQ(c.name,"custom "+std::to_string(i));
        EXPECT_EQ(c.importOptions.seriesLayout,"wide");
    }
}
TEST(JFMRefreshTests, MissingAndChangedColumnsKeepOldDataWhileOthersContinue) {
    auto good=RefreshTestFile("good_300K.dat"),missing=RefreshTestFile("missing_300K.dat");
    WriteRefreshData(good); WriteRefreshData(missing);
    auto state=RefreshState(good),other=RefreshState(missing); ASSERT_EQ(state.project.characteristics.size(),1u); ASSERT_EQ(other.project.characteristics.size(),1u);
    other.project.characteristics.front().id=2;
    state.project.characteristics.push_back(other.project.characteristics.front()); state.characteristicData[2]=other.characteristicData[1];
    std::filesystem::remove(missing.Native()); WriteRefreshData(good,2);
    auto result=RefreshForTest(state); ASSERT_TRUE(result.snapshot); EXPECT_EQ(result.refreshed,1u); ASSERT_EQ(result.warnings.size(),1u);
    EXPECT_EQ(result.snapshot->characteristicData[2],state.characteristicData[2]);
    EXPECT_FALSE(result.snapshot->project.characteristics[1].refreshWarning.empty());
    std::ofstream out(good.Native()); out<<"Voltage [V]\tCurrent [A]\tExtra\n0 1 2\n1 2 3\n"; out.close();
    auto layout=RefreshForTest(state,true,{1}); EXPECT_EQ(layout.refreshed,0u); EXPECT_EQ(layout.warnings.size(),1u);
    EXPECT_EQ(layout.snapshot->characteristicData[1],state.characteristicData[1]);
}
TEST(JFMRefreshTests, DebounceRestartsForPartialWrites) {
    auto path=RefreshTestFile("debounce.dat"); WriteRefreshData(path);
    JFMFileDebounce watch; const auto now=JFMFileDebounce::Clock::now();
    EXPECT_FALSE(watch.Poll(path,now)); EXPECT_FALSE(watch.Poll(path,now+std::chrono::milliseconds(900)));
    WriteRefreshData(path,2); EXPECT_FALSE(watch.Poll(path,now+std::chrono::milliseconds(950)));
    EXPECT_FALSE(watch.Poll(path,now+std::chrono::milliseconds(1500)));
    EXPECT_TRUE(watch.Poll(path,now+std::chrono::milliseconds(1950)));
    EXPECT_FALSE(watch.Poll(path,now+std::chrono::seconds(3)));
}
TEST(JFMRefreshTests, RefitPreservesModelRangeTemperatureAndExclusionsAndUndo) {
#if DS_PYTHON_CAPI_AVAILABLE
    auto runtime=EnsurePythonRuntimeForBridgeTests(); ASSERT_TRUE(runtime)<<runtime.Error().technicalDetails;
    auto path=RefreshTestFile("fit_300K.dat"); WriteRefreshData(path);
    auto state=RefreshState(path); ASSERT_EQ(state.project.characteristics.size(),1u);
    auto& info=state.project.characteristics.front();
    info.name="User name"; info.temperatureK=310; info.temperatureSource="manual"; info.metadata["arrhenius_excluded"]="true";
    info.prefit=JFMPrefitState{}; info.prefit->modelId="SD-0"; info.prefit->status="completed";
    info.prefit->manualLowerVoltage=0.1; info.prefit->manualUpperVoltage=0.6;
    info.prefit->fitRange={0,40,0.1,0.6,"manual"}; info.fit=JFMFitState{}; info.fit->modelId="SD-0"; info.fit->status="completed"; info.fit->fitRange=info.prefit->fitRange;
    info.lastFitSettings=JFMFitMonteCarloSettings{}; info.lastFitSettings->preferGpu=false;
    state.fitCurves[1]=CreateRef<const JFMFitCurve>(JFMFitCurve{{0.1,0.6},{1,2}});
    auto store=CreateRef<JFMWorkspaceStore>(); auto project=store->GetActiveProjectHandle();
    ASSERT_TRUE(store->RestoreProjectState(project,state));
    WriteRefreshData(path,2); auto result=RefreshForTest(state); ASSERT_TRUE(result.snapshot); ASSERT_EQ(result.refreshed,1u)<< (result.warnings.empty()?"":result.warnings.front());
    const auto& updated=result.snapshot->project.characteristics.front();
    EXPECT_EQ(updated.prefit->modelId,"SD-0"); EXPECT_EQ(updated.temperatureK,310); EXPECT_EQ(updated.temperatureSource,"manual");
    EXPECT_EQ(updated.name,"User name"); EXPECT_EQ(updated.metadata.at("arrhenius_excluded"),"true");
    EXPECT_DOUBLE_EQ(updated.fit->fitRange.lowerVoltage,0.1); EXPECT_DOUBLE_EQ(updated.fit->fitRange.upperVoltage,0.6);
    EXPECT_NE(result.snapshot->fitCurves[1],state.fitCurves[1]);
    auto command=CreateJFMProjectEditCommand(store,{project,"Refresh 1 characteristics",[snapshot=result.snapshot](JFMWorkspaceStore& target,ProjectHandle handle)->Result<void>{target.RestoreProjectState(handle,*snapshot);return {};},{}});
    CommandContext ctx; ASSERT_TRUE(command->Execute(ctx)); ASSERT_TRUE(command->Undo(ctx));
    EXPECT_EQ(store->FindCharacteristicRecord({project,1})->data,state.characteristicData[1]); EXPECT_EQ(store->GetFitCurve({project,1}),state.fitCurves[1]);
    ASSERT_TRUE(command->Redo(ctx)); EXPECT_EQ(store->GetFitCurve({project,1}),result.snapshot->fitCurves[1]);
    state.project.metadata["auto_refresh"]="true";
    auto yaml=JFMProjectYamlSerializer::Serialize(state.project); ASSERT_TRUE(yaml);
    auto loaded=JFMProjectYamlSerializer::Deserialize(*yaml); ASSERT_TRUE(loaded);
    EXPECT_EQ(loaded->metadata.at("auto_refresh"),"true"); ASSERT_TRUE(loaded->characteristics.front().lastFitSettings);
    EXPECT_FALSE(loaded->characteristics.front().lastFitSettings->preferGpu);
    auto legacy=state;
    legacy.project.characteristics.front().lastFitSettings.reset();
    auto legacyResult=RefreshForTest(legacy,true);
    EXPECT_EQ(legacyResult.refreshed,1u);
    auto& mcInfo=state.project.characteristics.front();
    mcInfo.monteCarlo=JFMMonteCarloState{}; mcInfo.monteCarlo->status="completed";
    mcInfo.lastMonteCarloSettings=*mcInfo.lastFitSettings;
    mcInfo.lastMonteCarloSettings->monteCarloSamples=8;
    mcInfo.lastMonteCarloSettings->saveSamples=false;
    auto mcResult=RefreshForTest(state,true);
    ASSERT_EQ(mcResult.refreshed,1u)<<(mcResult.warnings.empty()?"":mcResult.warnings.front());
    ASSERT_TRUE(mcResult.snapshot->monteCarloResults.contains(1));
    EXPECT_EQ(mcResult.snapshot->monteCarloResults.at(1)->samples.size(),8u);
#else
    GTEST_SKIP()<<"Python unavailable";
#endif
}
}

#include "Core/Input/KeymapResolver.hpp"
#include "Core/Input/ContextManager.hpp"
#include "Core/Commands/CommandRegistry.hpp"
namespace SST::Prototypes::JFM {
TEST(JFMRefreshTests, RegisteredF5HasNoConflictsAndPythonUsesSameCommand) {
    auto bus=CreateRef<EventBus>(); auto store=CreateRef<JFMWorkspaceStore>(); auto commands=CreateRef<CommandRegistry>();
    auto keys=CreateRef<KeymapResolver>(); auto settings=CreateRef<JFMUserSettingsStore>(RefreshTestFile("settings"));
    auto dialog=CreateRef<JFMImportDialogState>();
    RegisterJFMRefreshCommands({bus,commands,keys,store,settings,dialog});
    EXPECT_TRUE(keys->GetConflicts().empty());
    ContextManager contexts; auto binding=keys->Resolve({KeyCode::F5,KeyModifiers::None},contexts);
    ASSERT_TRUE(binding); EXPECT_EQ(binding->commandId,CommandID{JFMRefreshCommandId});
    std::vector<RefreshRequested> requests; auto subscription=bus->Subscribe<RefreshRequested>([&](const auto& event){requests.push_back(event);});
    CommandContext ctx;ctx.Set("characteristic_ids",std::vector<CharacteristicId>{42});ctx.Set("force",true);
    ASSERT_TRUE(commands->Execute(CommandID{JFMRefreshCommandId},std::move(ctx)));bus->ProcessQueue();
    ASSERT_EQ(requests.size(),1u);EXPECT_EQ(requests.front().ids,std::vector<CharacteristicId>{42});EXPECT_TRUE(requests.front().force);
#if DS_PYTHON_CAPI_AVAILABLE
    auto runtime=EnsurePythonRuntimeForBridgeTests();ASSERT_TRUE(runtime);
    ConfigureJFMFitServices(commands,{});
    {
        PythonGilAcquireScope gil;
        auto module=nanobind::module_::import_("sst_jfm");
        auto result=module.attr("refresh")(nanobind::none(),true);
        EXPECT_TRUE(nanobind::cast<bool>(result["ok"]));
    }
    bus->ProcessQueue();EXPECT_EQ(requests.size(),2u);
    ConfigureJFMFitServices({},{});
#endif
}
TEST(JFMRefreshTests, CancellationPublishesNothing) {
    auto path=RefreshTestFile("cancel_300K.dat");WriteRefreshData(path);auto state=RefreshState(path);
    auto bus=CreateRef<EventBus>();bool published=false;
    auto subscription=bus->Subscribe<RefreshCompleted>([&](const auto&){published=true;});
    JobContext ctx([](float,float){},[](const std::string&){},[](const std::string&){},[](JobLogLevel,const std::string&){},[]{return true;});
    JFMRefreshJob job(bus,1,state,{},true,Path("Prototypes/JFM/python"));EXPECT_ANY_THROW(job.Execute(ctx));bus->ProcessQueue();EXPECT_FALSE(published);
}
TEST(JFMRefreshTests, PythonDetectAndImportSeriesUseSharedJob) {
#if DS_PYTHON_CAPI_AVAILABLE
    auto runtime=EnsurePythonRuntimeForBridgeTests();ASSERT_TRUE(runtime);
    const auto path=RefreshTestFile("python_300K.dat");std::string error;
    ASSERT_TRUE(TextFileIO::Save(path,"V;I_300K;I_310K\n0;1;2\n1;3;4\n",error));
    PythonGilAcquireScope gil;
    auto module=nanobind::module_::import_("sst_jfm");
    auto detected=module.attr("detect_series")(path.Utf8());
    EXPECT_EQ(nanobind::cast<std::string>(detected["layout"]),"wide");
    auto imported=module.attr("import_series")(path.Utf8(),"wide",false,nanobind::dict{});
    EXPECT_TRUE(nanobind::cast<bool>(imported["ok"]));
    EXPECT_EQ(nanobind::len(nanobind::cast<nanobind::list>(imported["series"])),2u);
#else
    GTEST_SKIP()<<"Python unavailable";
#endif
}
}

#include "Core/Presentation/Panels/WindowWorkspace.hpp"
#include "Core/Input/KeyBinding.hpp"
#include <sst/plotlab/host/HostServices.hpp>
#include "Core/Presentation/EditorLayer.hpp"
namespace SST::Prototypes::JFM {
TEST(JFMDockTests, JFMBindingsCoexistWithCoreSequencesAndKeepF5) {
    PanelRegistry panels;
    auto commands=CreateRef<CommandRegistry>(); auto keys=CreateRef<KeymapResolver>();
    auto windows=CreateRef<WindowWorkspace>(panels);
    ASSERT_TRUE(windows->Bind(commands,keys));
    auto bus=CreateRef<EventBus>(); auto store=CreateRef<JFMWorkspaceStore>();
    auto settings=CreateRef<JFMUserSettingsStore>(RefreshTestFile("dock-settings"));
    auto dialog=CreateRef<JFMImportDialogState>();
    RegisterJFMCommands({bus,commands,keys,store,settings,dialog});
    auto jobs=CreateRef<JobSystem>(bus,1);EditorLayer editor;
    ConfigurePlotHost(editor,{RefreshTestFile("plot-host").Native(),commands,{},jobs,keys,[]{return false;},[]{return false;}},bus);
    ASSERT_TRUE(keys->RegisterBinding({"python.console.show",*ParseKeyChord("Ctrl+`"),CommandID{"python.console.show"}}));
    EXPECT_TRUE(keys->GetConflicts().empty());
    ContextManager contexts;
    auto refresh=keys->Resolve(*ParseKeyChord("F5"),contexts);
    ASSERT_TRUE(refresh); EXPECT_EQ(refresh->commandId,CommandID{JFMRefreshCommandId});
    EXPECT_TRUE(keys->Resolve(*ParseKeyChord("Ctrl+N, Ctrl+P"),contexts));
    EXPECT_TRUE(keys->Resolve(*ParseKeyChord("Ctrl+Shift+S, Ctrl+S"),contexts));
    for(const auto* chord:{"Ctrl+E, Ctrl+N","Ctrl+E, Ctrl+P","Ctrl+1","Ctrl+9","Ctrl+J","Ctrl+Alt+J","Ctrl+Shift+J","Ctrl+`"}) EXPECT_TRUE(keys->Resolve(*ParseKeyChord(chord),contexts))<<chord;
}
}

namespace SST::Prototypes::JFM {
TEST(JFMDockTests, ConsoleRetainsVariablesAndCapturesErrorsThroughBinding) {
#if DS_PYTHON_CAPI_AVAILABLE
    ASSERT_TRUE(EnsurePythonRuntimeForBridgeTests());
    nanobind::gil_scoped_acquire gil;
    auto module=nanobind::module_::import_("sst_jfm");
    module.attr("console")("jfmdock_value=40");
    EXPECT_EQ(nanobind::cast<std::string>(module.attr("console")("jfmdock_value+2")),"42\n");
    EXPECT_NE(nanobind::cast<std::string>(module.attr("console")("1/0")).find("ZeroDivisionError"),std::string::npos);
#else
    GTEST_SKIP()<<"Python embedding unavailable";
#endif
}
    TEST(JFMProjectJobsTests, MonteCarloRepeatsFullCurvePrefitAndWindowOnCpuAndCuda) {
#if DS_PYTHON_CAPI_AVAILABLE
        ASSERT_TRUE(EnsurePythonRuntimeForBridgeTests());
        const auto root=ResolveJFMPythonRoot(ApplicationConfig{},Path::FromResolved(FileSystem::CurrentPath()));
        JFMPythonPrefitBridge bridge(root);JFMCharacteristicRecord record;record.info.temperatureK=300.;record.info.prefit=JFMPrefitState{};
        record.info.prefit->modelId="SD-RsRsh-alpha-Rsh2-I_ph";
        const std::unordered_map<std::string,double> values{{"I0",1e-10},{"A",1.5},{"Rs",10},{"Rsh",1e5},{"alpha",2},{"Rsh2",1e5},{"I_ph",1e-5}};
        auto data=CreateRef<JFMCharacteristicData>();
        for(int i=0;i<84;++i){const double v=.02+.83*i/83.;data->voltage.push_back(v);data->current.push_back(EvaluateJFMCurrent(record.info.prefit->modelId,v,300,values));}
        record.data=data;auto pre=bridge.Run(record);ASSERT_TRUE(pre)<<pre.Error().technicalDetails;record.info.prefit=pre->state;record.info.prefit->status="completed";
        EXPECT_FALSE(pre->state.recomputeForMonteCarlo);record.info.prefit->recomputeForMonteCarlo=true; // this test covers the opt-in per-draw path
        JFMFitMonteCarloSettings settings;settings.preferGpu=false;settings.objectiveMode="signed_sigma";settings.sigmaAbsolute=1e-9;settings.monteCarloSamples=4;settings.monteCarloNoisePercent=5;
        auto point=RunJFMSimplexFit(record,settings);ASSERT_TRUE(point);
        auto cpu=RunJFMMonteCarlo(record,*record.info.prefit,point->state,settings);ASSERT_TRUE(cpu)<<cpu.Error().technicalDetails;
        EXPECT_EQ(cpu->result.voltage,data->voltage);EXPECT_EQ(cpu->result.samples.size(),4);
        for(std::size_t draw=0;draw<cpu->result.samples.size();++draw) {
            auto full=CreateRef<JFMCharacteristicData>();full->voltage=data->voltage;full->current=JFMMonteCarloNoisyCurve(cpu->result,draw);auto noisy=record;noisy.data=full;
            auto fresh=bridge.Run(noisy);ASSERT_TRUE(fresh);noisy.info.prefit=fresh->state;noisy.info.prefit->status="completed";
            auto expected=RunJFMSimplexFit(noisy,settings);ASSERT_TRUE(expected);
            EXPECT_DOUBLE_EQ(cpu->result.samples[draw].objectiveChiSquared,expected->state.chiSquared);
            for(std::size_t j=0;j<cpu->result.parameterNames.size();++j)EXPECT_DOUBLE_EQ(cpu->result.samples[draw].parameters[j],expected->state.parameters.at(cpu->result.parameterNames[j]).value);
        }
        ASSERT_TRUE(JFMGpuAvailable());settings.preferGpu=true;
        auto cuda=RunJFMMonteCarlo(record,*record.info.prefit,point->state,settings);ASSERT_TRUE(cuda);ASSERT_EQ(cuda->state.backend,"cuda");
        for(std::size_t i=0;i<4;++i){EXPECT_EQ(cuda->result.samples[i].parameters,cpu->result.samples[i].parameters);EXPECT_DOUBLE_EQ(cuda->result.samples[i].objectiveChiSquared,cpu->result.samples[i].objectiveChiSquared);EXPECT_EQ(cuda->result.samples[i].minimumStatus,cpu->result.samples[i].minimumStatus);}
#endif
    }

    TEST(JFMProjectJobsTests, MonteCarloReusesMeasuredPrefitByDefault) {
#if DS_PYTHON_CAPI_AVAILABLE
        ASSERT_TRUE(EnsurePythonRuntimeForBridgeTests());
        const auto root=ResolveJFMPythonRoot(ApplicationConfig{},Path::FromResolved(FileSystem::CurrentPath()));
        JFMPythonPrefitBridge bridge(root);JFMCharacteristicRecord record;record.info.temperatureK=300.;record.info.prefit=JFMPrefitState{};
        record.info.prefit->modelId="SD-RsRsh-alpha-Rsh2-I_ph";
        const std::unordered_map<std::string,double> values{{"I0",1e-10},{"A",1.5},{"Rs",10},{"Rsh",1e5},{"alpha",2},{"Rsh2",1e5},{"I_ph",1e-5}};
        auto data=CreateRef<JFMCharacteristicData>();
        for(int i=0;i<84;++i){const double v=.02+.83*i/83.;data->voltage.push_back(v);data->current.push_back(EvaluateJFMCurrent(record.info.prefit->modelId,v,300,values));}
        record.data=data;auto pre=bridge.Run(record);ASSERT_TRUE(pre)<<pre.Error().technicalDetails;record.info.prefit=pre->state;record.info.prefit->status="completed";
        JFMFitMonteCarloSettings settings;settings.preferGpu=false;settings.objectiveMode="signed_sigma";settings.sigmaAbsolute=1e-9;settings.monteCarloSamples=4;settings.monteCarloNoisePercent=5;
        auto point=RunJFMSimplexFit(record,settings);ASSERT_TRUE(point);
        auto cpu=RunJFMMonteCarlo(record,*record.info.prefit,point->state,settings);ASSERT_TRUE(cpu)<<cpu.Error().technicalDetails;
        EXPECT_EQ(cpu->result.samples.size(),4u);
#else
        GTEST_SKIP()<<"Python embedding unavailable";
#endif
    }

}
