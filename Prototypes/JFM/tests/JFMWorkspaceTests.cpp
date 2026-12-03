#include "Core/IO/RecentFiles.hpp"
#include <gtest/gtest.h>

#include "App/JFMCommands.hpp"
#include "Core/EventSystem/BusEventSystem/EventBus.hpp"
#include "Core/Input/KeymapResolver.hpp"
#include "Core/Commands/CommandRegistry.hpp"
#include "Core/Undo/UndoStack.hpp"
#include "Workspace/JFMWorkspaceStore.hpp"
#include "Analysis/JFMFitEngine.hpp"

namespace SST::Prototypes::JFM
{
    TEST(JFMWorkspaceStoreTests, TypedColourCommandCommitsOnceAndUndoRedoRestoresOptional) {
        auto store=CreateRef<JFMWorkspaceStore>();
        auto registry=CreateRef<CommandRegistry>();auto undo=CreateRef<UndoStack>();registry->SetUndoStack(undo);
        auto resolver=CreateRef<KeymapResolver>();auto bus=CreateRef<EventBus>();
        auto settings=CreateRef<JFMUserSettingsStore>(Path::FromResolved(std::filesystem::temp_directory_path()/"sst-s0j2-settings"));
        RegisterJFMCommands({bus,registry,resolver,store,settings,CreateRef<JFMImportDialogState>()});
        JFMCharacteristic curve;curve.info.name="colour";curve.data.voltage={0,1};curve.data.current={0,1};
        store->AddImportedCharacteristics({curve});
        const auto record=store->GetSelectedCharacteristic();ASSERT_TRUE(record);
        const auto id=record->info.id;const auto project=store->GetActiveProjectHandle();
        const auto raw=store->FindCharacteristicRecord({project,id})->data;
        auto execute=[&](auto color) {
            CommandContext context;context.Set("project",project);
            context.Set("characteristic_ids",std::vector<CharacteristicId>{id});context.Set("plot_color",color);
            return registry->Execute(CommandID{JFMSetPlotColorCommandId},std::move(context));
        };
        const std::optional<sst::ui::plot::Color> color=sst::ui::plot::Color{.25f,.5f,.75f,1};
        ASSERT_TRUE(execute(color));EXPECT_EQ(undo->GetUndoDepth(),1u);
        EXPECT_EQ(store->FindCharacteristic(id)->info.plotColor,color);
        EXPECT_FALSE(store->FindCharacteristic(id)->info.metadata.contains("plot_color"));
        EXPECT_EQ(store->FindCharacteristicRecord({project,id})->data,raw);
        ASSERT_TRUE(undo->Undo());EXPECT_FALSE(store->FindCharacteristic(id)->info.plotColor);
        ASSERT_TRUE(undo->Redo());EXPECT_EQ(store->FindCharacteristic(id)->info.plotColor,color);
        ASSERT_TRUE(execute(std::optional<sst::ui::plot::Color>{}));EXPECT_EQ(undo->GetUndoDepth(),2u);
        EXPECT_FALSE(store->FindCharacteristic(id)->info.plotColor);
        ASSERT_TRUE(undo->Undo());EXPECT_EQ(store->FindCharacteristic(id)->info.plotColor,color);
        const auto depth=undo->GetUndoDepth();
        EXPECT_FALSE(execute(std::string("1,0,0,1")));EXPECT_EQ(undo->GetUndoDepth(),depth);
        EXPECT_FALSE(execute(std::optional<sst::ui::plot::Color>{sst::ui::plot::Color{2,0,0,1}}));
        EXPECT_EQ(store->FindCharacteristic(id)->info.plotColor,color);
        EXPECT_FALSE(store->SetCharacteristicMetadata(project,{id},"plot_color","1,0,0,1"));
    }

    TEST(JFMWorkspaceStoreTests, OpeningReplacesPristineStartupAndKeepsPathClean)
    {
        JFMWorkspaceStore store;
        store.EnsureDefaultScripts(Path("scripts"));
        EXPECT_FALSE(store.IsDirty(store.GetActiveProjectHandle()));
        auto project = store.GetProjectSnapshot();
        project.characteristics.push_back(JFMCharacteristicInfo{1, "HZB"});
        const Path path("HZB.jfm.yaml");
        const auto handle = store.AttachProject(project, path);
        store.EnsureDefaultScripts(Path("scripts"));
        ASSERT_EQ(store.GetProjects().size(), 1);
        EXPECT_EQ(store.GetProjectSnapshot().name, "HZB.jfm.yaml");
        EXPECT_FALSE(store.IsDirty(handle));
        EXPECT_EQ(store.FindProjectByPath(path), handle);
        store.CreateProject("Work in progress");
        store.AddSeries("Keep me");
        store.AttachProject(project, Path("second.jfm.yaml"));
        EXPECT_EQ(store.GetProjects().size(), 3);
    }

	TEST(JFMWorkspaceStoreTests, CreatesDefaultProject)
	{
		JFMWorkspaceStore store;
		const JFMProject project = store.GetProjectSnapshot();

		EXPECT_EQ(project.name, "Untitled JFM Project");
		ASSERT_EQ(project.series.size(), 1);
		EXPECT_EQ(store.GetSelectedSeriesId(), project.series.front().id);
	}

	TEST(JFMWorkspaceStoreTests, AddsImportedCharacteristicAndSelectsIt)
	{
		JFMWorkspaceStore store;
		JFMCharacteristic characteristic;
		characteristic.info.name = "T300";
		characteristic.data.voltage = {0.0, 1.0};
		characteristic.data.current = {1.0e-6, 2.0e-6};

		store.AddImportedCharacteristics({characteristic});
		const auto selected = store.GetSelectedCharacteristic();

		ASSERT_TRUE(selected.has_value());
		EXPECT_EQ(selected->info.name, "T300");
		EXPECT_EQ(selected->data.voltage.size(), 2);
		EXPECT_NE(selected->info.id, InvalidCharacteristicId);
		EXPECT_EQ(store.GetProjectSnapshot().series.front().characteristicIds.front(), selected->info.id);
	}

	TEST(JFMWorkspaceStoreTests, UpdatesCharacteristicDataWithoutChangingTree)
	{
		JFMWorkspaceStore store;
		JFMProject project;
		project.id = "project";
		project.name = "Loaded";
		project.characteristics.push_back(JFMCharacteristicInfo{7, "Loaded Curve"});
		project.series.push_back(JFMSeries{"series-1", "Series", {}, {7}});
		store.ReplaceProject(project, std::nullopt);

		JFMCharacteristic materialized;
		materialized.info.id = 7;
		materialized.data.voltage = {0.0, 1.0};
		materialized.data.current = {2.0, 3.0};

		EXPECT_EQ(store.UpdateCharacteristicData({materialized}), 1);
		const auto characteristic = store.FindCharacteristic(7);

		ASSERT_TRUE(characteristic.has_value());
		EXPECT_EQ(characteristic->info.name, "Loaded Curve");
		EXPECT_EQ(characteristic->data.voltage.size(), 2);
		EXPECT_EQ(store.GetProjectSnapshot().series.front().characteristicIds.front(), 7);
	}

	TEST(JFMWorkspaceStoreTests, CreatesNestedGroupsAndSeries)
	{
		JFMWorkspaceStore store;
		const std::string groupId = store.FindOrCreateGroupPath({"root", "child"});
		const JFMSeries series = store.AddSeries("Imported Data", groupId);
		const JFMProject project = store.GetProjectSnapshot();

		ASSERT_EQ(project.groups.size(), 2);
		EXPECT_EQ(project.groups.front().name, "root");
		EXPECT_EQ(project.groups.back().name, "child");
		EXPECT_EQ(project.groups.back().parentId, project.groups.front().id);
		EXPECT_EQ(series.groupId, groupId);
	}

	TEST(JFMWorkspaceStoreTests, MultiSelectAndDeleteSeriesRemovesCharacteristics)
	{
		JFMWorkspaceStore store;
		const JFMSeries series = store.AddSeries("To delete");

		JFMCharacteristic first;
		first.info.name = "A";
		JFMCharacteristic second;
		second.info.name = "B";
		const std::vector<CharacteristicId> ids = store.AddCharacteristics({first, second}, series.id);

		ASSERT_EQ(ids.size(), 2);
		store.SetSelectedCharacteristics(ids, ids.front(), series.id);
		EXPECT_EQ(store.GetSelectedCharacteristicIds().size(), 2);

		EXPECT_TRUE(store.DeleteSeries(series.id));
		EXPECT_FALSE(store.FindCharacteristic(ids.front()).has_value());
		EXPECT_FALSE(store.FindCharacteristic(ids.back()).has_value());
	}

	TEST(JFMWorkspaceStoreTests, RegistersReloadsAndRemovesScripts)
	{
		JFMWorkspaceStore store;
		const JFMScriptInfo script = store.AddScript(Path::FromResolved("custom_parser.py"));

		JFMProject project = store.GetProjectSnapshot();
		ASSERT_EQ(project.scripts.size(), 1);
		EXPECT_EQ(project.scripts.front().name, "custom_parser.py");

		EXPECT_TRUE(store.ReloadScript(script.id));
		project = store.GetProjectSnapshot();
		EXPECT_EQ(project.scripts.front().reloadCount, 1);

		EXPECT_TRUE(store.RemoveScript(script.id));
		EXPECT_TRUE(store.GetProjectSnapshot().scripts.empty());
	}

	TEST(JFMWorkspaceStoreTests, RegistersDefaultImportScriptsOnce)
	{
		JFMWorkspaceStore store;
		const Path scripts = Path::FromResolved("python/jfm_import");

		store.EnsureDefaultScripts(scripts);
		store.EnsureDefaultScripts(scripts);

		const JFMProject project = store.GetProjectSnapshot();
		ASSERT_EQ(project.scripts.size(), 2);
		EXPECT_EQ(project.scripts.front().name, "dat_parser.py");
		EXPECT_EQ(project.scripts.back().name, "scaps_iv_parser.py");
	}

	TEST(JFMWorkspaceStoreTests, RenamesProjectTreeItems)
	{
		JFMWorkspaceStore store;
		const JFMGroup group = store.AddGroup("Group");
		const JFMSeries series = store.AddSeries("Series", group.id);
		JFMCharacteristic characteristic;
		characteristic.info.name = "Curve";
		const CharacteristicId id = store.AddCharacteristics({characteristic}, series.id).front();

		EXPECT_TRUE(store.RenameProject("Renamed Project"));
		EXPECT_TRUE(store.RenameGroup(group.id, "Renamed Group"));
		EXPECT_TRUE(store.RenameSeries(series.id, "Renamed Series"));
		EXPECT_TRUE(store.RenameCharacteristic(id, "Renamed Curve"));

		const JFMProject project = store.GetProjectSnapshot();
		EXPECT_EQ(project.name, "Renamed Project");
		EXPECT_EQ(project.groups.back().name, "Renamed Group");
		EXPECT_EQ(project.series.back().name, "Renamed Series");
		EXPECT_EQ(store.FindCharacteristic(id)->info.name, "Renamed Curve");
	}

	TEST(JFMWorkspaceStoreTests, StoresShortNamesForTreeItems)
	{
		JFMWorkspaceStore store;
		const JFMGroup group = store.AddGroup("Long Group");
		const JFMSeries series = store.AddSeries("Long Series", group.id);
		JFMCharacteristic characteristic;
		characteristic.info.name = "Long Characteristic";
		const CharacteristicId id = store.AddCharacteristics({characteristic}, series.id).front();

		EXPECT_TRUE(store.SetGroupShortName(group.id, "G1"));
		EXPECT_TRUE(store.SetSeriesShortName(series.id, "S1"));
		EXPECT_TRUE(store.SetCharacteristicShortName(id, "C1"));

		const JFMProject project = store.GetProjectSnapshot();
		EXPECT_EQ(project.groups.back().metadata.at("short_name"), "G1");
		EXPECT_EQ(project.series.back().metadata.at("short_name"), "S1");
		EXPECT_EQ(store.FindCharacteristic(id)->info.metadata.at("short_name"), "C1");
	}

	TEST(JFMWorkspaceStoreTests, IsolatesEqualCharacteristicIdsAcrossProjects)
	{
		JFMWorkspaceStore store;
		const ProjectHandle firstProject = store.GetActiveProjectHandle();
		JFMCharacteristic first;
		first.info.id = 1;
		first.info.name = "First";
		first.data.voltage = {1.0};
		(void)store.AddCharacteristics(firstProject, {first}, store.GetProjectSnapshot(firstProject).series.front().id);

		JFMProject secondSnapshot;
		secondSnapshot.id = "second";
		secondSnapshot.name = "Second project";
		secondSnapshot.characteristics.push_back(JFMCharacteristicInfo{1, "Second"});
		secondSnapshot.series.push_back(JFMSeries{"series-2", "Series", {}, {1}});
		const ProjectHandle secondProject = store.AttachProject(std::move(secondSnapshot), std::nullopt);
		JFMCharacteristic second;
		second.info.id = 1;
		second.data.voltage = {2.0};
		EXPECT_EQ(store.UpdateCharacteristicData(secondProject, {second}), 1);

		const auto firstResult = store.FindCharacteristic({firstProject, 1});
		const auto secondResult = store.FindCharacteristic({secondProject, 1});
		ASSERT_TRUE(firstResult);
		ASSERT_TRUE(secondResult);
		EXPECT_EQ(firstResult->info.name, "First");
		EXPECT_EQ(secondResult->info.name, "Second");
		EXPECT_DOUBLE_EQ(firstResult->data.voltage.front(), 1.0);
		EXPECT_DOUBLE_EQ(secondResult->data.voltage.front(), 2.0);
	}

	TEST(JFMWorkspaceStoreTests, TransientProjectsStayHiddenAndDoNotActivate)
	{
		JFMWorkspaceStore store;
		const ProjectHandle visibleProject = store.GetActiveProjectHandle();
		const ProjectHandle transient = store.CreateTransientProject("Import staging");

		EXPECT_EQ(store.GetActiveProjectHandle(), visibleProject);
		ASSERT_EQ(store.GetProjects().size(), 1);
		EXPECT_EQ(store.GetProjects().front().handle, visibleProject);

		const JFMSeries series = store.AddSeries(transient, "Staged");
		JFMCharacteristic characteristic;
		characteristic.info.name = "Staged curve";
		const CharacteristicId id = store.AddCharacteristics(transient, {characteristic}, series.id).front();
		ASSERT_TRUE(store.FindCharacteristicRecord({transient, id}));

		const auto snapshot = store.CaptureProjectState(transient);
		ASSERT_TRUE(snapshot);
		ASSERT_TRUE(store.RestoreProjectState(transient, *snapshot));
		EXPECT_EQ(store.GetActiveProjectHandle(), visibleProject);
	}

	TEST(JFMWorkspaceStoreTests, ResolvesDynamicNumericExactAndMissingGroupingBuckets)
	{
		JFMWorkspaceStore store;
		const ProjectHandle project = store.GetActiveProjectHandle();
		const JFMSeries source = store.AddSeries(project, "Source");
		const JFMSeries ignored = store.AddSeries(project, "Ignored");

		JFMCharacteristic low;
		low.info.name = "Low";
		low.info.temperatureK = 300.2;
		low.info.parser = "dat";
		JFMCharacteristic high;
		high.info.name = "High";
		high.info.temperatureK = 300.7;
		high.info.parser = "dat";
		JFMCharacteristic missing;
		missing.info.name = "Missing";
		missing.info.parser = "scaps";
		(void)store.AddCharacteristics(project, {low, high, missing}, source.id);
		JFMCharacteristic outside;
		outside.info.name = "Outside";
		outside.info.temperatureK = 300.2;
		(void)store.AddCharacteristics(project, {outside}, ignored.id);

		JFMGroupingDefinition numeric;
		numeric.name = "Temperature";
		numeric.sourceSeriesIds = {source.id};
		numeric.metadataKey = "temperature_K";
		numeric.mode = JFMGroupingMode::NumericStep;
		numeric.numericStep = 1.0;
		numeric.includeMissing = true;
		const JFMGroupingDefinition storedNumeric = store.AddGrouping(project, numeric);
		auto buckets = store.ResolveGrouping(project, storedNumeric.id);
		ASSERT_EQ(buckets.size(), 3);
		EXPECT_EQ(buckets[0].label, "300 K");
		EXPECT_EQ(buckets[1].label, "301 K");
		EXPECT_EQ(buckets[2].key, "missing");

		JFMCharacteristic added;
		added.info.name = "Added";
		added.info.temperatureK = 300.1;
		(void)store.AddCharacteristics(project, {added}, source.id);
		buckets = store.ResolveGrouping(project, storedNumeric.id);
		ASSERT_EQ(buckets.front().characteristicIds.size(), 2);

		JFMGroupingDefinition exact;
		exact.name = "Parser";
		exact.sourceSeriesIds = {source.id};
		exact.metadataKey = "parser";
		exact.mode = JFMGroupingMode::Exact;
		exact.includeMissing = false;
		const auto exactBuckets = store.ResolveGrouping(project, exact);
		ASSERT_EQ(exactBuckets.size(), 2);
		EXPECT_EQ(exactBuckets.front().label, "dat");
		EXPECT_EQ(exactBuckets.back().label, "scaps");
	}

	TEST(JFMWorkspaceStoreTests, ProjectStateSnapshotsRestoreStructureAndSharedRawData)
	{
		JFMWorkspaceStore store;
		const ProjectHandle project = store.GetActiveProjectHandle();
		const std::string seriesId = store.GetProjectSnapshot(project).series.front().id;
		JFMCharacteristic characteristic;
		characteristic.info.name = "Original";
		characteristic.data.voltage = {0.0, 1.0};
		const CharacteristicId id = store.AddCharacteristics(project, {characteristic}, seriesId).front();
		const auto before = store.CaptureProjectState(project);
		ASSERT_TRUE(before);

		EXPECT_TRUE(store.RenameCharacteristic(project, id, "Changed"));
		EXPECT_TRUE(store.DeleteCharacteristic(project, id));
		ASSERT_TRUE(store.RestoreProjectState(project, *before));

		const auto restored = store.FindCharacteristic({project, id});
		ASSERT_TRUE(restored);
		EXPECT_EQ(restored->info.name, "Original");
		EXPECT_EQ(restored->data.voltage, (std::vector<double>{0.0, 1.0}));
	}

	TEST(JFMWorkspaceStoreTests, SaveCompletionKeepsLaterEditsDirty)
	{
		JFMWorkspaceStore store;
		const ProjectHandle project = store.GetActiveProjectHandle();
		(void)store.AddSeries(project, "Before Save");
		const std::uint64_t savedRevision = store.GetProjectRevision(project);
		(void)store.AddGroup(project, "Edited During Save");

		store.MarkProjectSaved(project, Path::FromResolved("project.jfm.yaml"), savedRevision);

		EXPECT_TRUE(store.IsDirty(project));
	}

	TEST(JFMWorkspaceStoreTests, StoresPrefitConfigurationAndRejectsStaleResults)
	{
		JFMWorkspaceStore store;
		const ProjectHandle project = store.GetActiveProjectHandle();
		JFMCharacteristic characteristic;
		characteristic.info.name = "Curve";
		characteristic.info.temperatureK = 300.0;
		const CharacteristicId id = store.AddCharacteristics(project, {characteristic}, store.GetSelectedSeriesId()).front();

		EXPECT_TRUE(store.SetManualFitRange(project, id, 0.1, 0.8));
		const std::uint64_t staleGeneration = store.BeginPrefit({project, id});
		EXPECT_TRUE(store.SetPrefitModel(project, {id}, "SD-RsRsh-alpha-Rsh2"));
		JFMPrefitState stale;
		stale.modelId = "SD-RsRsh";
		EXPECT_FALSE(store.ApplyPrefitResult({project, id}, staleGeneration, stale, {}));

		const std::uint64_t generation = store.BeginPrefit({project, id});
		JFMPrefitState result;
		result.modelId = "SD-RsRsh-alpha-Rsh2";
		result.fitRange = {2, 20, 0.1, 0.8, "manual"};
		result.parameters["A"] = JFMParameterEstimate{1.5, std::nullopt, "semilog_block", {}};
		EXPECT_TRUE(store.ApplyPrefitResult({project, id}, generation, result, {{0.1, 0.8}, {1.0, 2.0}}));

		const auto state = store.GetPrefitState({project, id});
		ASSERT_TRUE(state);
		EXPECT_EQ(state->status, "completed");
		EXPECT_EQ(state->modelId, "SD-RsRsh-alpha-Rsh2");
		EXPECT_DOUBLE_EQ(*state->manualLowerVoltage, 0.1);
		ASSERT_TRUE(store.GetPrefitCurve({project, id}));
	}

	TEST(JFMWorkspaceStoreTests, StoresTypedPlotColorForManyCharacteristics)
	{
		JFMWorkspaceStore store;
		const ProjectHandle project = store.GetActiveProjectHandle();
		JFMCharacteristic first;
		first.info.name = "A";
		JFMCharacteristic second;
		second.info.name = "B";
		const std::vector<CharacteristicId> ids = store.AddCharacteristics(project, {first, second}, store.GetSelectedSeriesId());

		ASSERT_TRUE(store.SetCharacteristicPlotColor(project, ids, sst::ui::plot::Color{1,0,0,1}));
		for (CharacteristicId id : ids)
		{
			const auto record = store.FindCharacteristicRecord({project, id});
			ASSERT_TRUE(record);
			EXPECT_EQ(record->info.plotColor,(std::optional<sst::ui::plot::Color>{{1,0,0,1}}));
            EXPECT_FALSE(record->info.metadata.contains("plot_color"));
		}

		ASSERT_TRUE(store.SetCharacteristicPlotColor(project, ids, {}));
		for (CharacteristicId id : ids)
		{
			const auto record = store.FindCharacteristicRecord({project, id});
			ASSERT_TRUE(record);
			EXPECT_FALSE(record->info.metadata.contains("plot_color"));
            EXPECT_FALSE(record->info.plotColor);
		}
	}

	TEST(JFMWorkspaceStoreTests, ProjectEditCommandRunsThroughRegistryUndoAndRedo)
	{
		auto store = CreateRef<JFMWorkspaceStore>();
		auto undoStack = CreateRef<UndoStack>();
		CommandRegistry registry;
		registry.SetUndoStack(undoStack);
		const ProjectHandle editedProject = store->GetActiveProjectHandle();
		const ProjectHandle otherProject = store->CreateProject("Other");
		ASSERT_TRUE(registry.Register(
			CommandMeta{CommandID{"test.jfm.rename"}, "Rename", "Test", {}, {}, CommandFlags::Undoable},
			[store, editedProject](CommandContext &) {
				return CreateJFMProjectEditCommand(store, JFMProjectEditRequest{
					editedProject,
					"Rename project",
					[](JFMWorkspaceStore &workspace, ProjectHandle project) {
						(void)workspace.RenameProject(project, "Renamed");
						return Result<void>{};
					}});
			}));

		auto outcome = registry.Execute(CommandID{"test.jfm.rename"});
		ASSERT_TRUE(outcome) << outcome.Error().technicalDetails;
		EXPECT_TRUE(outcome->pushedToUndoStack);
		EXPECT_EQ(undoStack->GetUndoDepth(), 1);
		EXPECT_EQ(store->GetProjectSnapshot(editedProject).name, "Renamed");
		EXPECT_EQ(store->GetActiveProjectHandle(), otherProject);
		ASSERT_TRUE(undoStack->Undo());
		EXPECT_EQ(store->GetProjectSnapshot(editedProject).name, "Untitled JFM Project");
		EXPECT_EQ(store->GetActiveProjectHandle(), editedProject);
		ASSERT_TRUE(store->SetActiveProject(otherProject));
		ASSERT_TRUE(undoStack->Redo());
		EXPECT_EQ(store->GetProjectSnapshot(editedProject).name, "Renamed");
		EXPECT_EQ(store->GetActiveProjectHandle(), editedProject);
	}

	TEST(JFMWorkspaceStoreTests, UndoRedoKeepsSharedRawDataPayload)
	{
		auto store = CreateRef<JFMWorkspaceStore>();
		auto undoStack = CreateRef<UndoStack>();
		CommandRegistry registry;
		registry.SetUndoStack(undoStack);
		const ProjectHandle project = store->GetActiveProjectHandle();
		const std::string seriesId = store->AddSeries(project, "Series").id;
		auto data = CreateRef<const JFMCharacteristicData>(JFMCharacteristicData{{0.0, 1.0}, {1.0, 2.0}, {}});
		JFMCharacteristicInfo sourceInfo;
		sourceInfo.name = "Source";
		const CharacteristicId sourceId = store->AddCharacteristicRecords(project, {{sourceInfo, data}}, seriesId).front();

		ASSERT_TRUE(registry.Register(
			CommandMeta{CommandID{"test.jfm.duplicate"}, "Duplicate", "Test", {}, {}, CommandFlags::Undoable},
			[store, project, seriesId, sourceId](CommandContext &) {
				return CreateJFMProjectEditCommand(store, JFMProjectEditRequest{
					project,
					"Duplicate characteristic",
					[seriesId, sourceId](JFMWorkspaceStore &workspace, ProjectHandle handle) {
						auto source = workspace.FindCharacteristicRecord({handle, sourceId});
						if (!source)
							return Result<void>{};
						source->info.id = InvalidCharacteristicId;
						source->info.name = "Copy";
						(void)workspace.AddCharacteristicRecords(handle, {std::move(*source)}, seriesId);
						return Result<void>{};
					}});
			}));

		ASSERT_TRUE(registry.Execute(CommandID{"test.jfm.duplicate"}));
		auto copy = store->FindCharacteristicByName("Copy");
		ASSERT_TRUE(copy);
		auto copyRecord = store->FindCharacteristicRecord({project, copy->info.id});
		ASSERT_TRUE(copyRecord);
		EXPECT_EQ(copyRecord->data.get(), data.get());
		ASSERT_TRUE(undoStack->Undo());
		EXPECT_FALSE(store->FindCharacteristicByName("Copy"));
		ASSERT_TRUE(undoStack->Redo());
		copy = store->FindCharacteristicByName("Copy");
		ASSERT_TRUE(copy);
		copyRecord = store->FindCharacteristicRecord({project, copy->info.id});
		ASSERT_TRUE(copyRecord);
		EXPECT_EQ(copyRecord->data.get(), data.get());
	}

	TEST(JFMWorkspaceStoreTests, FitAndMonteCarloResultsRejectStaleGenerationsAndInvalidateWithRange)
	{
		JFMWorkspaceStore store;
		const ProjectHandle project = store.GetActiveProjectHandle();
		JFMCharacteristic characteristic;
		characteristic.info.name = "Fit source";
		characteristic.info.temperatureK = 300.0;
		characteristic.data.voltage = {0.0, 0.5, 1.0};
		characteristic.data.current = {0.0, 1.0, 2.0};
		const CharacteristicId id = store.AddCharacteristics(project, {std::move(characteristic)}).front();
		const JFMCharacteristicRef ref{project, id};
		ASSERT_TRUE(store.SetPrefitModel(project, {id}, "SD-0"));

		const std::uint64_t prefitGeneration = store.BeginPrefit(ref);
		JFMPrefitState prefit;
		prefit.modelId = "SD-0";
		prefit.fitRange = {0, 3, 0.0, 1.0, "test"};
		ASSERT_TRUE(store.ApplyPrefitResult(ref, prefitGeneration, prefit, {{0.0, 1.0}, {0.0, 2.0}}));
		const std::uint64_t fitGeneration = store.BeginFit(ref);
		JFMFitState fit;
		fit.modelId = "SD-0";
		fit.fitRange = prefit.fitRange;
		ASSERT_TRUE(store.ApplyFitResult(ref, fitGeneration, fit, {{0.0, 1.0}, {0.0, 2.0}}));
		EXPECT_FALSE(store.ApplyFitResult(ref, fitGeneration - 1, fit, {}));
		const std::uint64_t mcGeneration = store.BeginMonteCarlo(ref);
		JFMMonteCarloState monteCarlo;
		monteCarlo.modelId = "SD-0";
        monteCarlo.acceptedCount = 2;
        monteCarlo.convergedCount = 1;
		ASSERT_TRUE(store.ApplyMonteCarloResult(ref, mcGeneration, monteCarlo, CreateRef<const JFMMonteCarloResult>(JFMMonteCarloResult{{"I0", "A"}, {}})));
		EXPECT_NE(store.GetFitCurve(ref), nullptr);
		EXPECT_NE(store.GetMonteCarloResult(ref), nullptr);
		const auto shared=store.GetMonteCarloResult(ref);
		for(int run=0;run<300;++run)ASSERT_TRUE(store.ApplyMonteCarloResult(ref,store.BeginMonteCarlo(ref),monteCarlo,shared));
		EXPECT_EQ(store.GetMonteCarloResult(ref),shared);
		EXPECT_EQ(store.GetProjectSnapshot().monteCarloRuns.size(),256);
		ASSERT_TRUE(store.ClearMonteCarloResults(project, {id}));
		EXPECT_FALSE(store.GetMonteCarloState(ref).has_value());
		EXPECT_EQ(store.GetMonteCarloResult(ref), nullptr);
		const std::uint64_t rerunGeneration = store.BeginMonteCarlo(ref);
        EXPECT_EQ(store.GetMonteCarloState(ref)->acceptedCount,0);
        EXPECT_EQ(store.GetMonteCarloState(ref)->convergedCount,0);
		ASSERT_TRUE(store.ApplyMonteCarloResult(ref, rerunGeneration, monteCarlo, CreateRef<const JFMMonteCarloResult>(JFMMonteCarloResult{{"I0", "A"}, {}})));

        fit.accepted = fit.converged = true; fit.fitMethod = "LM"; fit.stopReason = "converged";
        ASSERT_TRUE(store.ApplyFitResult(ref,store.BeginFit(ref),fit,{}));
        const auto newFit = store.BeginFit(ref);
        EXPECT_FALSE(store.GetFitState(ref)->accepted); EXPECT_FALSE(store.GetFitState(ref)->converged);
        EXPECT_EQ(store.GetFitState(ref)->stopReason,"running");
        ASSERT_TRUE(store.FailFit(ref,newFit,"invalid data"));
        EXPECT_FALSE(store.GetFitState(ref)->accepted); EXPECT_FALSE(store.GetFitState(ref)->converged);
        EXPECT_EQ(store.GetFitState(ref)->stopReason,"failed");

		ASSERT_TRUE(store.SetManualFitRange(project, id, 0.0, 0.5));
		EXPECT_FALSE(store.GetFitState(ref).has_value());
		EXPECT_FALSE(store.GetMonteCarloState(ref).has_value());
		EXPECT_EQ(store.GetFitCurve(ref), nullptr);
		EXPECT_EQ(store.GetMonteCarloResult(ref), nullptr);
	}
    TEST(JFMWorkspaceStoreTests, RestoresSavedPrefitAndFitCurvesWithoutRefittingOrDirtyingProject)
    {
        JFMWorkspaceStore store;
        auto project = store.GetProjectSnapshot();
        JFMCharacteristicInfo info; info.id = 77; info.temperatureK = 181;
        info.prefit = JFMPrefitState{}; info.prefit->modelId = "SD-0"; info.prefit->status = "completed";
        info.prefit->parameters["I0"].value = 1e-12; info.prefit->parameters["A"].value = 1.7;
        info.fit = JFMFitState{}; info.fit->modelId = "SD-0"; info.fit->status = "completed";
        info.fit->parameters = info.prefit->parameters; info.fit->parameters["A"].value = 1.8;
        project.characteristics.push_back(info);
        auto data = CreateRef<JFMCharacteristicData>(); data->voltage = {.1,.2,.3}; data->current = {1e-8,2e-8,3e-8};
        JFMProjectBundleSnapshot saved; saved.project = project; saved.characteristics.push_back({info,data});
        const auto handle = store.AttachProjectBundle(std::move(saved), std::nullopt);
        const JFMCharacteristicRef ref{handle,77}; const auto revision = store.GetProjectRevision(handle);
        const auto pre = store.GetPrefitCurve(ref); const auto fit = store.GetFitCurve(ref);
        ASSERT_TRUE(pre); ASSERT_TRUE(fit); EXPECT_EQ(pre->voltage, data->voltage);
        EXPECT_DOUBLE_EQ(pre->current[1], EvaluateJFMCurrent("SD-0",.2,181,{{"I0",1e-12},{"A",1.7}}));
        EXPECT_NE(pre->current[1], fit->current[1]);
        EXPECT_EQ(pre,store.GetPrefitCurve(ref)); EXPECT_EQ(fit,store.GetFitCurve(ref));
        EXPECT_EQ(revision,store.GetProjectRevision(handle)); EXPECT_FALSE(store.IsDirty(handle));
        EXPECT_EQ(store.GetFitState(ref)->converged, info.fit->converged);
    }

} // namespace SST::Prototypes::JFM

TEST(SharedDocumentLifecycle, WorkspaceAndRecentFiles) {
    struct Document : SST::DocumentState { std::uint64_t handle = 0; int value = 0; };
    SST::ProjectWorkspace<Document> workspace;
    const auto first=workspace.Open(Document{}); auto *stable=workspace.Find(first); stable->value=42;
    const auto second=workspace.Open(Document{}); EXPECT_EQ(stable,workspace.Find(first));
    stable->revision=2; stable->MarkSaved(SST::Path{"shared-project.json"},1); EXPECT_TRUE(stable->IsDirty());
    stable->MarkSaved(*stable->path,2); EXPECT_FALSE(stable->IsDirty());
    EXPECT_EQ(workspace.FindByPath(SST::Path{"./shared-project.json"}),first);
    EXPECT_TRUE(workspace.Activate(first)); EXPECT_FALSE(workspace.Close(999)); EXPECT_TRUE(workspace.Close(first));
    EXPECT_EQ(workspace.active,second); EXPECT_EQ(workspace.Find(first),nullptr);
    std::vector<std::string> recent;
    for (int i=0;i<15;++i) SST::TouchRecent(recent,std::to_string(i));
    EXPECT_EQ(recent.size(),10); SST::TouchRecent(recent,recent.back()); EXPECT_EQ(recent.front(),"5");
    SST::TouchRecent(recent,std::string{}); EXPECT_EQ(recent.size(),10);
}
