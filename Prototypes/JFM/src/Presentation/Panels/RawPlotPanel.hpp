#pragma once
#include "Presentation/Panels/HostedWindows.hpp"
#include <sst/ui/Plot/RangeSelector.hpp>
#include <sst/plotlab/CurveFamily.hpp>
#include <sst/plotlab/host/CurveFamilyPanel.hpp>
#include <sst/plotlab/host/PlotToolLevels.hpp>
#include "Core/Input/ContextManager.hpp"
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
#include <map>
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
			WeakRef<ContextManager> contextManager = {},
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
		// A Raw plot curve group is a PlotLab curve family (members = characteristic ids) plus its JFM grouping source.
		struct PlotCurveGroup : sst::plotlab::CurveFamily
		{
			std::string groupingId;
			std::string bucketKey;
			std::uint64_t resolvedRevision = 0;
			// Session edge: the pre-family key names stay, so saved Raw plots still load.
			friend void to_json(nlohmann::json& j, const PlotCurveGroup& g) {
				j = {{"key", g.key}, {"title", g.title}, {"characteristicIds", g.members}, {"hiddenCharacteristicIds", g.hidden}, {"colors", g.colours},
					{"groupingId", g.groupingId}, {"bucketKey", g.bucketKey}, {"visible", g.visible}, {"gradientStart", g.gradientStart},
					{"gradientEnd", g.gradientEnd}, {"order", int(g.order)}};
			}
			friend void from_json(const nlohmann::json& j, PlotCurveGroup& g) {
				j.at("key").get_to(g.key); j.at("title").get_to(g.title); j.at("characteristicIds").get_to(g.members);
				j.at("hiddenCharacteristicIds").get_to(g.hidden); j.at("colors").get_to(g.colours); j.at("groupingId").get_to(g.groupingId);
				j.at("bucketKey").get_to(g.bucketKey); j.at("visible").get_to(g.visible); j.at("gradientStart").get_to(g.gradientStart);
				j.at("gradientEnd").get_to(g.gradientEnd); g.order = j.value("order", 0) == 1 ? sst::plotlab::FamilyOrder::Parameter : sst::plotlab::FamilyOrder::Source;
			}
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
			PlotToolLevel toolLevel = PlotToolLevel::All;                         // plview2: None / Unhide / All tool chrome, per figure
			CharacteristicId hoveredCharacteristicId = InvalidCharacteristicId; // transient emphasis from the Curves window
			CurveFamilyPanelState curvesPanel;                                   // view state of the Curves window
			CharacteristicId rangeCharacteristic = InvalidCharacteristicId;
			double rangeLower = 0.0;
			double rangeUpper = 0.0;
			bool rangeInitialized = false;
			bool rangeUndoGroupOpen = false;
			sst::ui::plot::RangeSelectorState rangeInteraction;
			std::array<char, 128> renameBuffer = {};
            // WITH_DEFAULT: fields added later (toolLevel) fall back to defaults in older saved sessions.
            NLOHMANN_DEFINE_TYPE_INTRUSIVE_WITH_DEFAULT(PlotArea, document, id, title, groups, scale, showLegend, autoFit, showOnlyActive, fitPadding, curvesWindowVisible, toolLevel)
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
		void SelectCurveInWorkspace(const PlotArea &area, const std::vector<CharacteristicId> &ordered, CharacteristicId id, bool additive, bool range);
		std::vector<CharacteristicId> ShownOrdered(const PlotArea &area) const;
		std::map<std::uint64_t, double> FamilyParameter(const PlotArea &area, const PlotCurveGroup &group) const;
		void RenderCurvesWindow(PlotArea &area, const std::unordered_map<CharacteristicId, JFMCharacteristicRecord> &records, CharacteristicId active);
		void RenderCurvesFamily(PlotArea &area, const std::unordered_map<CharacteristicId, JFMCharacteristicRecord> &records, CharacteristicId active);
		bool RenderRangeDragLines(PlotArea &area, const std::unordered_map<CharacteristicId, JFMCharacteristicRecord> &records);

		Ref<JFMWorkspaceStore> m_Store;
		Ref<JFMUserSettingsStore> m_Settings;
		Ref<SST::EventBus> m_EventBus;
		WeakRef<CommandRegistry> m_CommandRegistry;
		WeakRef<UndoStack> m_UndoStack;
		WeakRef<ContextManager> m_ContextManager;
		std::vector<PlotArea> m_PlotAreas;
		std::uint64_t m_FocusedAreaId = 0;   // plot window focused in the last frame (target of Ctrl+H)
		bool m_FocusContextActive = false;   // this panel set JFMRawPlotFocusedContext
		std::uint64_t m_NextPlotAreaId = 1;
        double m_RuntimePreviewFrameMs = 0;
        double m_PlotFrameMs = 0;
	};
} // namespace SST::Prototypes::JFM
