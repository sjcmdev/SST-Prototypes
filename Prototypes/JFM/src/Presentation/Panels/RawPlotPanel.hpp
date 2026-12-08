#pragma once
#include "Presentation/Panels/HostedWindows.hpp"
#include <sst/ui/Plot/RangeSelector.hpp>
#include "Presentation/JFMPlotSessionJson.hpp"

#include "App/JFMUserSettings.hpp"
#include "Core/Commands/CommandContext.hpp"
#include "Core/EventSystem/BusEventSystem/EventBus.hpp"
#include "Core/EventSystem/BusEventSystem/EventReceiver.hpp"
#include "Core/Utils/Memory.hpp"
#include "Events/JFMEvents.hpp"
#include "Presentation/Panels/EditorWindow.hpp"
#include "Workspace/JFMWorkspaceStore.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace SST
{
	class CommandRegistry;
	class UndoStack;
}

namespace SST::Prototypes::JFM
{
	enum class PlotScale
	{
		Linear,
		SemiLog
	};

	class RawPlotPanel final : public EditorWindow, public EventReceiver
	{
	public:
		explicit RawPlotPanel(
			Ref<JFMWorkspaceStore> store,
			Ref<JFMUserSettingsStore> settings,
			Ref<SST::EventBus> eventBus,
			WeakRef<CommandRegistry> commandRegistry,
			WeakRef<UndoStack> undoStack,
			std::string title = "Raw Plot",
			bool visibleByDefault = false);

		[[nodiscard]] WindowDuplicate Duplicate() const override;
		void Render() override;
        void RenderContent() override;
        double RuntimePreviewFrameMs() const { return m_RuntimePreviewFrameMs; }
        double PlotFrameMs() const { return m_PlotFrameMs; }

	private:
        friend struct JFMPlotSessionTestAccess;
        std::any CaptureViewState() const override;
        bool ProjectViewOnly() const override { return true; }
        bool ClearProjectViewSettings() override;
        bool RestoreViewState(const std::any&) override;
        std::string EncodeViewState(const std::any&) const override;
        std::any DecodeViewState(const std::string&) const override;
        void OnContentSkipped() override;
        void RenderPlots();
        HostedWindows m_Windows;
		struct PlotCurveGroup
		{
			std::string key;
			std::string title;
			std::vector<CharacteristicId> characteristicIds;
			std::vector<CharacteristicId> hiddenCharacteristicIds;
			std::unordered_map<CharacteristicId, std::array<float, 4>> colors;
			std::string groupingId;
			std::string bucketKey;
			std::uint64_t resolvedRevision = 0;
			bool visible = true;
			std::array<float, 4> gradientStart = {0.15f, 0.75f, 1.00f, 1.00f};
			std::array<float, 4> gradientEnd = {1.00f, 0.12f, 0.55f, 1.00f};
            NLOHMANN_DEFINE_TYPE_INTRUSIVE(PlotCurveGroup, key, title, characteristicIds, hiddenCharacteristicIds, colors, groupingId, bucketKey, visible, gradientStart, gradientEnd)
		};

		struct PlotArea
		{
			Ref<JFMPlotDocument> document = CreateRef<JFMPlotDocument>();
			std::uint64_t id = 0;
			ProjectHandle project = InvalidProjectHandle;
			std::string title;
			std::vector<PlotCurveGroup> groups;
			PlotScale scale = PlotScale::Linear;
            std::unordered_map<sst::plotlab::Id,CharacteristicId> sourceCharacteristics;
			bool showLegend = false;
			bool autoFit = true;
			bool showOnlyActive = false;
			float fitPadding = 0.08f;
			bool renaming = false;
			bool curvesWindowVisible = true;
			CharacteristicId hoveredCharacteristicId = InvalidCharacteristicId;
			CharacteristicId rangeCharacteristic = InvalidCharacteristicId;
			double rangeLower = 0.0;
			double rangeUpper = 0.0;
			bool rangeInitialized = false;
			bool rangeUndoGroupOpen = false;
			sst::ui::plot::RangeSelectorState rangeInteraction;
			std::array<char, 128> renameBuffer = {};
            NLOHMANN_DEFINE_TYPE_INTRUSIVE(PlotArea, document, id, title, groups, scale, showLegend, autoFit, showOnlyActive, fitPadding, curvesWindowVisible)
		};

		class PlotStateCommand;

		[[nodiscard]] PlotArea CreatePlotArea(ProjectHandle project = InvalidProjectHandle);
		[[nodiscard]] PlotCurveGroup CreateCurveGroup(JFMPlotCurveGroupRequest request) const;
		void Execute(const char *commandId, CommandContext context = {}) const;
		void PlotRequest(PlotRequested request);
        void AppendGroups(PlotArea&, std::vector<JFMPlotCurveGroupRequest>);
        bool ValidatePlotUnits(const PlotArea&, const std::vector<JFMPlotCurveGroupRequest>&) const;
		void PlotIds(std::vector<CharacteristicId> ids, std::string title = {}, ProjectHandle project = InvalidProjectHandle);
		void PlotSeries(const std::string &seriesId);
		void PlotSelectedGroup();

		void RefreshDynamicGroups(PlotArea &area);
		void FinishRangeUndoGroup(PlotArea &area, bool cancel = false);
		void PushPlotUndo(std::vector<PlotArea> before, std::string description);
		bool HandleUndoShortcuts();
		void SelectAdjacentCurveInWorkspace(const PlotArea &area, CharacteristicId active, int direction);
		bool RenderRangeDragLines(PlotArea &area, const std::unordered_map<CharacteristicId, JFMCharacteristicRecord> &records);

		Ref<JFMWorkspaceStore> m_Store;
		Ref<JFMUserSettingsStore> m_Settings;
		Ref<SST::EventBus> m_EventBus;
		WeakRef<CommandRegistry> m_CommandRegistry;
		WeakRef<UndoStack> m_UndoStack;
		std::vector<PlotArea> m_PlotAreas;
		std::uint64_t m_NextPlotAreaId = 1;
        double m_RuntimePreviewFrameMs = 0;
        double m_PlotFrameMs = 0;
	};
} // namespace SST::Prototypes::JFM
