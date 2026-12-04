#pragma once
#include "Presentation/Panels/MonteCarloCurvesPanel.hpp"
#include "Presentation/Panels/HostedWindows.hpp"
#include "Presentation/JFMPlotSessionJson.hpp"

#include "App/JFMUserSettings.hpp"
#include "Core/EventSystem/BusEventSystem/EventBus.hpp"
#include "Core/EventSystem/BusEventSystem/EventReceiver.hpp"
#include "Events/JFMEvents.hpp"
#include "Presentation/JFMFitMonteCarloWidgets.hpp"
#include "Presentation/Panels/EditorWindow.hpp"
#include "Workspace/JFMWorkspaceStore.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace SST::Prototypes::JFM
{
	class MonteCarloScatterPanel final : public EditorWindow, public EventReceiver
	{
	public:
		MonteCarloScatterPanel(
			Ref<JFMWorkspaceStore> store,
			Ref<JFMUserSettingsStore> settings,
			Ref<EventBus> eventBus,
			std::string title = "Monte Carlo",
			bool visibleByDefault = false);

		[[nodiscard]] WindowDuplicate Duplicate() const override;
		void RenderContent() override;
        void OpenRunDocuments(ProjectHandle, const JFMRunRecord&);

	private:
        struct RunView {
            std::string runId, storageId, sampleFile, name, modelId;
            std::string contentHash;
            ProjectHandle project=InvalidProjectHandle;
            CharacteristicId characteristic=InvalidCharacteristicId;
            std::optional<double> temperatureK;
            std::vector<JFMColumn> columns;
            int kind=0, sampleCount=0, acceptedCount=0;
            bool summaryOnly=false;
            JFMMonteCarloCurveOptions curves;
            JFMMonteCarloScatterPlotOptions scatter;
            Ref<JFMPlotDocument> document=CreateRef<JFMPlotDocument>();
            Ref<const JFMMonteCarloResult> result;
            bool loadAttempted=false;
            std::string error;
            NLOHMANN_DEFINE_TYPE_INTRUSIVE_WITH_DEFAULT(RunView, runId, storageId, sampleFile, contentHash, name, modelId, characteristic, temperatureK, columns, kind, sampleCount, acceptedCount, summaryOnly, curves, scatter, document)
        };
        std::optional<RunView> m_RunView;
        JFMMonteCarloCurveCache m_RunCurveCache;
        void OpenRunDocuments(JFMCharacteristicRef);
        void OpenRunDocuments(JFMCharacteristicRef, const std::string& runId, const JFMCharacteristicInfo&,
            Ref<const JFMMonteCarloResult>, const Path& artifact = {}, const std::string& contentHash = {}, bool summaryOnly = false);
        void LoadRunView(const Path& artifact = {});
        void RenderRunView();
        void RenderScatterContent();
        friend struct JFMPlotSessionTestAccess;
        std::any CaptureViewState() const override;
        bool ProjectViewOnly() const override { return true; }
        bool ClearProjectViewSettings() override;
        bool RestoreViewState(const std::any&) override;
        std::string EncodeViewState(const std::any&) const override;
        std::any DecodeViewState(const std::string&) const override;
        HostedWindows m_Windows;
		struct PlotState
		{
			Ref<JFMPlotDocument> document = CreateRef<JFMPlotDocument>();
			std::uint64_t id = 0;
			JFMCharacteristicRef ref;
            std::string title;
			JFMMonteCarloScatterPlotOptions options;
			bool axesInitialized = false;
			bool open = true;
			bool remove = false;
			bool needsInitialPlacement = false;
			int initialPlacement = 0;
			bool needsDock = false;
			int dockSlot = -1;
            NLOHMANN_DEFINE_TYPE_INTRUSIVE(PlotState, document, id, title, options, axesInitialized, open)
		};

		struct PlotGroup
		{
			std::uint64_t id = 0;
			std::string title;
			std::vector<PlotState> plots;
            NLOHMANN_DEFINE_TYPE_INTRUSIVE(PlotGroup, id, title, plots)
		};
        struct ViewState {
            std::vector<PlotGroup> groups;
            std::vector<CharacteristicId> characteristics;
            std::size_t activeGroup = 0;
            std::uint64_t activePlot = 0;
            std::optional<RunView> run;
            NLOHMANN_DEFINE_TYPE_INTRUSIVE_WITH_DEFAULT(ViewState, groups, characteristics, activeGroup, activePlot, run)
        };

		void AddGroup(std::string title = {});
		void AddPlot(JFMCharacteristicRef ref);
		void AddPlot(JFMCharacteristicRef ref, int xParameter, int yParameter, int initialPlacement = -1, int dockSlot = -1, bool open = true);
		void AddPlots(ProjectHandle project, const std::vector<CharacteristicId> &ids);
		void AddDefaultPlotsForCharacteristic(ProjectHandle project, const JFMCharacteristicInfo &info, int &placement);
		void InitializeAxes(PlotState &plot, const JFMMonteCarloResult &result) const;
		[[nodiscard]] std::string PlotWindowTitle(const PlotState &plot, const JFMMonteCarloResult &result) const;
		[[nodiscard]] std::string PlotDataFileName(const PlotState &plot, const JFMMonteCarloResult &result, bool uncertaintyOnly) const;
		[[nodiscard]] bool ExportPlot(const PlotState &plot, bool uncertaintyOnly, std::optional<Path> directory = std::nullopt) const;
		[[nodiscard]] bool ExportPlotToFile(const PlotState &plot, bool uncertaintyOnly, const Path &path) const;
		[[nodiscard]] bool SavePlotImage(const PlotState &plot, std::optional<Path> outputPath = std::nullopt) const;
		[[nodiscard]] bool SaveAllPlotImages(const Path &directory);
		[[nodiscard]] Path OutputDirectory(JFMCharacteristicRef ref) const;
		[[nodiscard]] std::string LastSavePlotError() const;
		void RenderAddPlotControls(ProjectHandle project);
		void RenderDockspace();
		void RenderPlotWindow(PlotState &plot);
		void SetStatus(std::string action, int saved, int total);

		Ref<JFMWorkspaceStore> m_Store;
		Ref<JFMUserSettingsStore> m_Settings;
		Ref<EventBus> m_EventBus;
		std::vector<PlotGroup> m_Groups;
		std::size_t m_ActiveGroup = 0;
		std::uint64_t m_ActivePlot = 0;
		std::uint64_t m_NextGroupId = 1;
		std::uint64_t m_NextPlotId = 1;
		unsigned int m_DockspaceId = 0;
		unsigned int m_LeftDockId = 0;
		unsigned int m_RightDockId = 0;
		bool m_RebuildDockLayout = false;
		CharacteristicId m_AddPlotCharacteristic = InvalidCharacteristicId;
		int m_AddPlotPair = 0;
		mutable std::string m_LastSavePlotError;
		std::string m_Status;
	};
} // namespace SST::Prototypes::JFM
