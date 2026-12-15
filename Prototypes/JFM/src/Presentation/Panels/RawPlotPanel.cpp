#include "Core/dspch.hpp"

#include "Presentation/Panels/RawPlotPanel.hpp"
#include "App/JFMModelDocument.hpp"
#include <chrono>
#include "Presentation/JFMCurveLabels.hpp"
#include "Presentation/JFMPlotWidgets.hpp"
#include <sst/plotlab/PlotEditing.hpp>
#include <sst/ui/Widgets/LabelledControls.hpp>

#include "Analysis/JFMFitEngine.hpp"
#include "App/JFMCommands.hpp"
#include "Core/Commands/Command.hpp"
#include "Core/Commands/CommandRegistry.hpp"
#include "Core/Undo/UndoStack.hpp"
#include "Events/JFMEvents.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <optional>

#include <imgui.h>
#include <implot.h>
#include <sst/ui/Plot/ImPlotRenderer.hpp>

namespace SST::Prototypes::JFM
{
	// plview2: hideable tools of a Raw plot window; ids are the persistence keys of JFMUserSettings::rawPlotUnhideTools.
	constexpr PlotToolItem rawPlotTools[] = {
		{"create", "Plot creation (+ Empty Plot, Plot Selection ...)", false},
		{"figure", "Rename figure / Close Plot", false},
		{"selection", "Use Selection / Clear", false},
		{"scale", "Linear / Semi-log", true},
		{"auto_fit", "Auto fit / Scroll out", true},
		{"curves", "Show only active / Curves window / Curves column", true},
		{"legend", "Figure legend", false},
		{"export", "Undo/Redo plot, Save/Open figure, Export, Figure settings", false},
		{"tools", "Tools... (this settings button)", true},
	};
	namespace RawPlotDetail
	{
		const std::vector<double> &selectYValues(const JFMCharacteristicData &data)
		{
			return data.current.empty() ? data.currentDensity : data.current;
		}

        std::array<std::string,3> plotUnits(const JFMCharacteristicRecord& record) {
            const bool density=record.data && record.data->current.empty();
            std::array<std::string,3> units{"V",density?"":"A",density?"current_density":"current"};
            for(const auto& column:record.info.columns)if(!column.unit.empty()) {
                if(column.role=="voltage")units[0]=column.unit;
                if(column.role==units[2])units[1]=column.unit;
            }
            return units;
        }


		ImVec4 toVec4(const std::array<float, 4> &color)
		{
			return {color[0], color[1], color[2], color[3]};
		}

		std::optional<double> metadataDouble(const JFMCharacteristicInfo &info, const std::string &key)
		{
			const auto found = info.metadata.find(key);
			if (found == info.metadata.end())
				return std::nullopt;
			char *end = nullptr;
			const double value = std::strtod(found->second.c_str(), &end);
			return end != found->second.c_str() && std::isfinite(value) ? std::optional<double>{value} : std::nullopt;
		}

		std::unordered_map<std::string, double> tunedParameters(const JFMCharacteristicInfo &info)
		{
			std::unordered_map<std::string, double> result;
			const JFMFitState *state = info.fit ? &*info.fit : nullptr;
			if (state != nullptr)
			{
				for (const auto &[name, estimate] : state->parameters)
					result[name] = estimate.value;
			}
			else if (info.prefit)
			{
				for (const auto &[name, estimate] : info.prefit->parameters)
					result[name] = estimate.value;
			}
			const std::string model = state != nullptr ? state->modelId : info.prefit ? info.prefit->modelId : std::string{};
			for (std::string_view nameView : JFMModelParameterNames(model))
			{
				const std::string name(nameView);
				if (const std::optional<double> tuned = metadataDouble(info, "tuned." + name))
					result[name] = *tuned;
			}
			return result;
		}

		void appendUnique(std::vector<CharacteristicId> &target, const std::vector<CharacteristicId> &ids)
		{
			for (CharacteristicId id : ids)
			{
				if (id != InvalidCharacteristicId && std::find(target.begin(), target.end(), id) == target.end())
					target.emplace_back(id);
			}
		}

		bool containsId(const std::vector<CharacteristicId> &ids, CharacteristicId id)
		{
			return std::find(ids.begin(), ids.end(), id) != ids.end();
		}

		void setHidden(std::vector<CharacteristicId> &ids, CharacteristicId id, bool hidden)
		{
			ids.erase(std::remove(ids.begin(), ids.end(), id), ids.end());
			if (hidden)
				ids.emplace_back(id);
		}

		std::string displayName(const std::string &name, const std::unordered_map<std::string, std::string> &metadata)
		{
			if (const auto it = metadata.find("short_name"); it != metadata.end() && !it->second.empty())
				return it->second;
			return name;
		}

		const JFMColorPreset *findPreset(const JFMUserSettings &settings, const std::string &name)
		{
			const auto it = std::find_if(settings.colorPresets.begin(), settings.colorPresets.end(), [&name](const JFMColorPreset &preset) {
				return preset.name == name;
			});
			if (it != settings.colorPresets.end())
				return &*it;
			return settings.colorPresets.empty() ? nullptr : &settings.colorPresets.front();
		}

		std::string fallbackGroupKey(std::uint64_t areaId, std::size_t groupIndex)
		{
			return "plot-" + std::to_string(areaId) + "-group-" + std::to_string(groupIndex + 1);
		}

		std::string seriesIdForCharacteristic(const JFMProject &project, CharacteristicId id)
		{
			for (const JFMSeries &series : project.series)
			{
				if (containsId(series.characteristicIds, id))
					return series.id;
			}
			return {};
		}


		template <typename Curve>
		void copyFitRange(const Curve &curve, const JFMFitRange &range, std::vector<double> &x, std::vector<double> &y)
		{
			const std::size_t count = std::min(curve.voltage.size(), curve.current.size());
			const double lower = std::min(range.lowerVoltage, range.upperVoltage);
			const double upper = std::max(range.lowerVoltage, range.upperVoltage);
			x.reserve(count);
			y.reserve(count);
			for (std::size_t index = 0; index < count; ++index)
			{
				const double voltage = curve.voltage[index];
				if (voltage < lower || voltage > upper)
					continue;
				x.push_back(voltage);
				y.push_back(curve.current[index]);
			}
		}

	} // namespace RawPlotDetail
	using namespace RawPlotDetail;

	class RawPlotPanel::PlotStateCommand final : public ICommand
	{
	public:
		PlotStateCommand(RawPlotPanel *panel, std::vector<PlotArea> before, std::vector<PlotArea> after, std::string description)
			: m_Panel(panel), m_Before(std::move(before)), m_After(std::move(after)), m_Description(std::move(description))
		{
		}

		Result<void> Execute(CommandContext &) override
		{
			return {};
		}

		Result<void> Undo(CommandContext &) override
		{
			if (m_Panel != nullptr)
				m_Panel->m_PlotAreas = m_Before;
			return {};
		}

		Result<void> Redo(CommandContext &) override
		{
			if (m_Panel != nullptr)
				m_Panel->m_PlotAreas = m_After;
			return {};
		}

		std::string Description() const override
		{
			return m_Description;
		}

		bool IsUndoable() const noexcept override
		{
			return true;
		}

	private:
		RawPlotPanel *m_Panel = nullptr;
		std::vector<PlotArea> m_Before;
		std::vector<PlotArea> m_After;
		std::string m_Description;
	};

	RawPlotPanel::RawPlotPanel(
		Ref<JFMWorkspaceStore> store,
		Ref<JFMUserSettingsStore> settings,
		Ref<SST::EventBus> eventBus,
		WeakRef<CommandRegistry> commandRegistry,
		WeakRef<UndoStack> undoStack,
		WeakRef<ContextManager> contextManager,
		std::string title,
		bool visibleByDefault)
		: EditorWindow("jfm.raw_plots", std::move(title), visibleByDefault, {.duplicable = true, .kind = PanelKind::Document, .home = DockZone::Main}),
		  m_Store(std::move(store)),
		  m_Settings(std::move(settings)),
		  m_EventBus(std::move(eventBus)),
		  m_CommandRegistry(std::move(commandRegistry)),
		  m_UndoStack(std::move(undoStack)),
		  m_ContextManager(std::move(contextManager))
	{
		if (m_EventBus != nullptr)
		{
			AddSubscription(m_EventBus->Subscribe<PlotRequested>([this](const PlotRequested &event) {
				PlotRequest(event);
			}));
            // plview2: Ctrl+H / Ctrl+Alt+H step the tool level of the plot window focused in the last frame.
            AddSubscription(m_EventBus->Subscribe<RawPlotToolLevelRequested>([this](const RawPlotToolLevelRequested& event) {
                for(auto& area:m_PlotAreas)if(m_FocusedAreaId && area.id==m_FocusedAreaId)area.toolLevel=StepPlotToolLevel(area.toolLevel,event.direction);
            }));
            AddSubscription(m_EventBus->Subscribe<JFMPlotOverlayRequested>([this](const auto& event) {
                for(auto& area:m_PlotAreas)if(area.project==event.project && area.document==event.target.lock()) {
                    AppendGroups(area,event.groups);break;
                }
            }));
		}
		m_PlotAreas.emplace_back(CreatePlotArea());
	}

	WindowDuplicate RawPlotPanel::Duplicate() const
	{
		auto copy = CreateRef<RawPlotPanel>(m_Store, m_Settings, m_EventBus, m_CommandRegistry, m_UndoStack, m_ContextManager, GetTitle(), IsVisible());
        copy->m_Windows.UseInstanceIdentity();
        return {copy, {}};
	}

    std::any RawPlotPanel::CaptureViewState() const {
        std::vector<PlotArea> areas;
        const auto project = m_Store->GetActiveProjectHandle();
        for(const auto& area:m_PlotAreas)if(area.project==project) {
            auto& saved=areas.emplace_back(area);saved.document=area.document->Clone();
        }
        return areas;
    }
    bool RawPlotPanel::ClearProjectViewSettings() {
        const auto defaults=m_Settings?m_Settings->GetSnapshot():JFMUserSettings{};
        for(auto& area:m_PlotAreas)if(area.project==m_Store->GetActiveProjectHandle()) {
            area.scale=defaults.defaultPlotSemiLog?PlotScale::SemiLog:PlotScale::Linear;
            area.showLegend=defaults.defaultPlotShowLegend;area.autoFit=defaults.defaultPlotAutoFit;area.fitPadding=defaults.defaultPlotFitPadding;
            area.document->ClearViewSettings();
        }
        return true;
    }
    bool RawPlotPanel::RestoreViewState(const std::any& state) {
        if (!state.has_value()) return true;
        const auto* areas = std::any_cast<std::vector<PlotArea>>(&state);
        if (!areas) return false;
        auto restored = *areas;
        const auto project = m_Store->GetActiveProjectHandle();
        std::erase_if(m_PlotAreas, [this,project](const auto& area) { return area.project == project || !m_Store->GetProjectRevision(area.project); });
        for (auto& area : restored) {
            area.project = project; area.document = area.document->Clone();
            if(std::any_of(m_PlotAreas.begin(),m_PlotAreas.end(),[&](const auto& existing){return existing.id==area.id;}))area.id=m_NextPlotAreaId++;
            m_NextPlotAreaId = std::max(m_NextPlotAreaId, area.id + 1);
            m_PlotAreas.push_back(std::move(area));
        }
        return true;
    }
    std::string RawPlotPanel::EncodeViewState(const std::any& state) const {
        return state.has_value() ? nlohmann::json(std::any_cast<const std::vector<PlotArea>&>(state)).dump() : std::string{};
    }
    std::any RawPlotPanel::DecodeViewState(const std::string& text) const {
        if (text.empty()) return {};
        auto areas = nlohmann::json::parse(text).get<std::vector<PlotArea>>();
        std::set<std::uint64_t> ids;
        for (const auto& area : areas) {
            if (!area.id || area.id == UINT64_MAX || !ids.insert(area.id).second ||
                int(area.scale) < 0 || int(area.scale) > 1 || int(area.toolLevel) > 2 || !std::isfinite(area.fitPadding) || area.fitPadding < 0 || area.fitPadding > 1)
                throw std::invalid_argument("Invalid saved Raw plot state");
            for(const auto& group:area.groups) {
                ValidateSessionColor(group.gradientStart);ValidateSessionColor(group.gradientEnd);
                for(const auto& [id,color]:group.colours)ValidateSessionColor(color);
            }
        }
        return areas;
    }

	RawPlotPanel::PlotArea RawPlotPanel::CreatePlotArea(ProjectHandle project)
	{
		PlotArea area;
		area.id = m_NextPlotAreaId++;
		area.project = project == InvalidProjectHandle && m_Store != nullptr ? m_Store->GetActiveProjectHandle() : project;
		area.title = "Raw Plot " + std::to_string(area.id);
		area.document->view.curvesColumn = false; // the separate Curves window (11-18 UX) lists the curves
		if (m_Settings != nullptr)
		{
			const JFMUserSettings settings = m_Settings->GetSnapshot();
			area.scale = settings.defaultPlotSemiLog ? PlotScale::SemiLog : PlotScale::Linear;
			area.autoFit = settings.defaultPlotAutoFit;
			area.showLegend = settings.defaultPlotShowLegend;
			area.fitPadding = settings.defaultPlotFitPadding;
		}
		return area;
	}

	RawPlotPanel::PlotCurveGroup RawPlotPanel::CreateCurveGroup(JFMPlotCurveGroupRequest request) const
	{
		PlotCurveGroup group;
		group.key = std::move(request.key);
		group.title = request.title.empty() ? "Selection" : std::move(request.title);
		group.members = std::move(request.ids);
		group.groupingId = std::move(request.groupingId);
		group.bucketKey = std::move(request.bucketKey);
		if (m_Settings != nullptr)
		{
			const JFMUserSettings settings = m_Settings->GetSnapshot();
			if (const JFMColorPreset *preset = findPreset(settings, settings.defaultColorPresetName))
			{
				group.gradientStart = preset->start;
				group.gradientEnd = preset->end;
			}
		}
		return group;
	}

	void RawPlotPanel::PlotRequest(PlotRequested request)
	{
		if (request.groups.empty()) {
            m_PlotAreas.emplace_back(CreatePlotArea(request.project));
            return;
        }
		PlotArea area = CreatePlotArea(request.project);
		if(!ValidatePlotUnits(area,request.groups)) {m_PlotAreas.push_back(std::move(area));return;}
		if (!request.title.empty())
			area.title = std::move(request.title);
		area.groups.reserve(request.groups.size());
		for (JFMPlotCurveGroupRequest &groupRequest : request.groups)
		{
			PlotCurveGroup group = CreateCurveGroup(std::move(groupRequest));
			if (group.key.empty())
				group.key = fallbackGroupKey(area.id, area.groups.size());
			area.groups.emplace_back(std::move(group));
		}
        if (m_PlotAreas.size() == 1 && m_PlotAreas.front().groups.empty()) {
            area.id = m_PlotAreas.front().id;
            area.title = m_PlotAreas.front().title;
            m_PlotAreas.front() = std::move(area);
        } else m_PlotAreas.emplace_back(std::move(area));
	}

    bool RawPlotPanel::ValidatePlotUnits(const PlotArea& area,const std::vector<JFMPlotCurveGroupRequest>& requests) const {
        std::optional<std::array<std::string,3>> expected;
        const auto accept=[&](CharacteristicId id) {
            const auto record=m_Store->FindCharacteristicRecord({area.project,id});
            if(!record || !record->data)return true;
            const auto units=plotUnits(*record);
            if(expected && *expected!=units) {
                area.document->editor.error="Cannot overlay different units or current and current density. Convert explicitly before adding.";
                return false;
            }
            expected=units;return true;
        };
        for(const auto& group:area.groups)for(auto id:group.members)if(!accept(id))return false;
        for(const auto& group:requests)for(auto id:group.ids)if(!accept(id))return false;
        return true;
    }
    void RawPlotPanel::AppendGroups(PlotArea& area,std::vector<JFMPlotCurveGroupRequest> requests) {
        if(!ValidatePlotUnits(area,requests))return;
        auto before=m_PlotAreas;
        bool changed=false;
        for(auto& request:requests) {
            std::erase_if(request.ids,[&](auto id){return !m_Store->FindCharacteristicRecord({area.project,id}) ||
                std::any_of(area.groups.begin(),area.groups.end(),[&](const auto& group){return containsId(group.members,id);});});
            if(request.ids.empty())continue;
            auto group=std::find_if(area.groups.begin(),area.groups.end(),[&](const auto& g){return g.key==request.key;});
            if(group==area.groups.end())area.groups.push_back(CreateCurveGroup(std::move(request)));
            else appendUnique(group->members,request.ids);
            changed=true;
        }
        if(changed)PushPlotUndo(std::move(before),"Add to active plot");
    }
	void RawPlotPanel::PlotIds(std::vector<CharacteristicId> ids, std::string title, ProjectHandle project)
	{
		if (ids.empty())
			return;
		PlotRequested request;
		request.project = project;
		request.title = title;
		request.groups.emplace_back(JFMPlotCurveGroupRequest{"selection", title.empty() ? "Selection" : title, std::move(ids), {}, {}});
		PlotRequest(std::move(request));
	}

	void RawPlotPanel::PlotSeries(const std::string &seriesId)
	{
		if (m_Store == nullptr || seriesId.empty())
			return;
		const ProjectHandle projectHandle = m_Store->GetActiveProjectHandle();
		const JFMProject project = m_Store->GetProjectSnapshot(projectHandle);
		const auto series = std::find_if(project.series.begin(), project.series.end(), [&seriesId](const JFMSeries &candidate) {
			return candidate.id == seriesId;
		});
		if (series == project.series.end())
			return;
		PlotIds(series->characteristicIds, displayName(series->name, series->metadata), projectHandle);
	}

	void RawPlotPanel::PlotSelectedGroup()
	{
		if (m_Store == nullptr)
			return;
		const ProjectHandle projectHandle = m_Store->GetActiveProjectHandle();
		const std::string groupId = m_Store->GetSelectedGroupId();
		if (groupId.empty())
			return;
		const JFMProject project = m_Store->GetProjectSnapshot(projectHandle);
		const auto group = std::find_if(project.groups.begin(), project.groups.end(), [&groupId](const JFMGroup &candidate) {
			return candidate.id == groupId;
		});
		PlotIds(
			m_Store->GetGroupCharacteristicIds(projectHandle, groupId),
			group == project.groups.end() ? "Group" : displayName(group->name, group->metadata),
			projectHandle);
	}

	void RawPlotPanel::RefreshDynamicGroups(PlotArea &area)
	{
		if (m_Store == nullptr)
			return;
		const std::uint64_t revision = m_Store->GetProjectRevision(area.project);
		std::unordered_map<std::string, std::vector<JFMGroupingBucket>> resolvedGroupings;
		for (PlotCurveGroup &group : area.groups)
		{
			if (group.groupingId.empty() || group.resolvedRevision == revision)
				continue;
			auto [resolved, inserted] = resolvedGroupings.try_emplace(group.groupingId);
			if (inserted)
				resolved->second = m_Store->ResolveGrouping(area.project, group.groupingId);
			const std::vector<JFMGroupingBucket> &buckets = resolved->second;
			const auto bucket = std::find_if(buckets.begin(), buckets.end(), [&group](const JFMGroupingBucket &candidate) {
				return candidate.key == group.bucketKey;
			});

			group.members = bucket == buckets.end() ? std::vector<CharacteristicId>{} : bucket->characteristicIds;
			group.hidden.erase(
				std::remove_if(
					group.hidden.begin(),
					group.hidden.end(),
					[&group](CharacteristicId id) { return !containsId(group.members, id); }),
				group.hidden.end());
			group.resolvedRevision = revision;
		}
	}

	void RawPlotPanel::Execute(const char *commandId, CommandContext context) const
	{
		if (auto registry = m_CommandRegistry.lock())
		{
			context.SetContextId(ContextID{"jfm.raw_plot"});
			context.SetSource("Raw Plot");
			(void)registry->Execute(CommandID{commandId}, std::move(context));
		}
	}

	void RawPlotPanel::FinishRangeUndoGroup(PlotArea &area, bool cancel)
	{
		(void)area.rangeInteraction.Finish();
		if (!area.rangeUndoGroupOpen)
			return;
		if (auto undoStack = m_UndoStack.lock())
		{
			if (cancel)
				(void)undoStack->CancelGroup();
			else
				(void)undoStack->EndGroup();
		}
		area.rangeUndoGroupOpen = false;
	}

	void RawPlotPanel::PushPlotUndo(std::vector<PlotArea> before, std::string description)
	{
		if (auto undoStack = m_UndoStack.lock())
			(void)undoStack->PushExecuted(CreateUnique<PlotStateCommand>(this, std::move(before), m_PlotAreas, std::move(description)));
	}

	bool RawPlotPanel::HandleUndoShortcuts()
	{
		const ImGuiIO &io = ImGui::GetIO();
		if (!io.KeyCtrl || io.WantTextInput || ImGui::IsAnyItemActive())
			return false;
		const bool redo = (io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_Z, false)) || ImGui::IsKeyPressed(ImGuiKey_Y, false);
		const bool undo = !redo && ImGui::IsKeyPressed(ImGuiKey_Z, false);
		if (!undo && !redo)
			return false;
		for (PlotArea &area : m_PlotAreas)
			FinishRangeUndoGroup(area);
		if (auto registry = m_CommandRegistry.lock())
		{
			(void)registry->Execute(CommandID{redo ? "edit.redo" : "edit.undo"});
			return true;
		}
		if (auto undoStack = m_UndoStack.lock())
		{
			if (redo)
				(void)undoStack->Redo();
			else
				(void)undoStack->Undo();
			return true;
		}
		return false;
	}

	std::map<std::uint64_t, double> RawPlotPanel::FamilyParameter(const PlotArea &area, const PlotCurveGroup &group) const
	{
		// Ordering parameter of the Raw plot curve family: the measurement temperature (never parsed from labels).
		std::map<std::uint64_t, double> temperature;
		if (m_Store == nullptr || group.order != sst::plotlab::FamilyOrder::Parameter)
			return temperature;
		for (CharacteristicId id : group.members)
			if (const auto record = m_Store->FindCharacteristicRecord({area.project, id}); record && record->info.temperatureK)
				temperature[id] = *record->info.temperatureK;
		return temperature;
	}

	std::vector<CharacteristicId> RawPlotPanel::ShownOrdered(const PlotArea &area) const
	{
		std::vector<CharacteristicId> ids;
		for (const PlotCurveGroup &group : area.groups)
			for (CharacteristicId id : sst::plotlab::OrderedMembers(group, FamilyParameter(area, group)))
				if (sst::plotlab::IsShown(group, id))
					ids.push_back(id);
		return ids;
	}

	void RawPlotPanel::SelectAdjacentCurveInWorkspace(const PlotArea &area, CharacteristicId active, int direction)
	{
		if (m_Store == nullptr || direction == 0)
			return;
		const auto next = sst::plotlab::AdjacentMember(ShownOrdered(area), active == InvalidCharacteristicId ? std::nullopt : std::optional<std::uint64_t>(active), direction);
		if (!next)
			return;
		const JFMProject project = m_Store->GetProjectSnapshot(area.project);
		m_Store->SetSelectedCharacteristics(area.project, {*next}, *next, seriesIdForCharacteristic(project, *next));
	}

	void RawPlotPanel::SelectCurveInWorkspace(const PlotArea &area, const std::vector<CharacteristicId> &ordered, CharacteristicId id, bool additive, bool range)
	{
		if (m_Store == nullptr)
			return;
		const auto snapshot = m_Store->CaptureProjectState(area.project);
		std::vector<CharacteristicId> selected = snapshot ? snapshot->selectedCharacteristicIds : std::vector<CharacteristicId>{};
		const auto first = snapshot ? std::find(ordered.begin(), ordered.end(), snapshot->selectedCharacteristicId) : ordered.end();
		const auto last = std::find(ordered.begin(), ordered.end(), id);
		if (range && first != ordered.end() && last != ordered.end())
			selected.assign(std::min(first, last), std::max(first, last) + 1);
		else if (additive)
		{
			if (containsId(selected, id))
				selected.erase(std::remove(selected.begin(), selected.end(), id), selected.end());
			else
				selected.push_back(id);
			if (selected.empty())
				selected.push_back(id);
		}
		else
			selected = {id};
		const JFMProject project = m_Store->GetProjectSnapshot(area.project);
		m_Store->SetSelectedCharacteristics(area.project, std::move(selected), id, seriesIdForCharacteristic(project, id));
	}

	void RawPlotPanel::RenderCurvesWindow(PlotArea &area, const std::unordered_map<CharacteristicId, JFMCharacteristicRecord> &records, CharacteristicId active)
	{
		// The old JFM "Raw Plot N Curves" window, now the shared PlotLab curve-family panel.
		if (!area.curvesWindowVisible)
			return;
		const auto *viewport = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos({viewport->WorkPos.x + viewport->WorkSize.x * .62f, viewport->WorkPos.y + 4 * ImGui::GetFrameHeight()}, ImGuiCond_FirstUseEver);
		ImGui::SetNextWindowSize({ImGui::GetFontSize() * 30, ImGui::GetFontSize() * 26}, ImGuiCond_FirstUseEver);
		const std::string title = area.title + " Curves###jfm_raw_plot_curves_" + std::to_string(area.id);
		if (ImGui::Begin(title.c_str(), &area.curvesWindowVisible))
		{
			if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
				(void)HandleUndoShortcuts();
			RenderCurvesFamily(area, records, active);
		}
		ImGui::End();
	}

	// The curve-family panel body: the Curves window above and the N sidebar Curves tab (OWN1210-46) show the same panel.
	void RawPlotPanel::RenderCurvesFamily(PlotArea &area, const std::unordered_map<CharacteristicId, JFMCharacteristicRecord> &records, CharacteristicId active)
	{
		const auto selection = m_Store->CaptureProjectState(area.project);
		std::vector<CurveFamilyView> views;
		std::vector<std::vector<CharacteristicId>> orders;
		for (const PlotCurveGroup &group : area.groups)
		{
			auto &view = views.emplace_back();
			view.family = &group;
			view.parameterLabel = "Temperature";
			const auto &ordered = orders.emplace_back(sst::plotlab::OrderedMembers(group, FamilyParameter(area, group)));
			for (CharacteristicId id : ordered)
			{
				const auto record = records.find(id);
				auto &row = view.rows.emplace_back();
				row.member = id;
				row.label = record == records.end() ? std::to_string(id) : displayName(record->second.info.name, record->second.info.metadata);
				row.tooltip = record == records.end() ? std::string{} : record->second.info.name;
				row.colour = sst::plotlab::MemberColour(group, ordered, id, record == records.end() ? std::nullopt : record->second.info.plotColor);
				row.active = id == active;
				row.selected = selection && containsId(selection->selectedCharacteristicIds, id);
			}
		}
		std::vector<CurveFamilyPreset> presets;
		if (m_Settings != nullptr)
			for (const JFMColorPreset &preset : m_Settings->GetSnapshot().colorPresets)
				presets.push_back({preset.name, preset.start, preset.end});
		{
			const auto result = RenderCurveFamilyPanel(views, area.curvesPanel, presets, &area.showOnlyActive);
			if (result.hovered)
				area.hoveredCharacteristicId = *result.hovered;
			if (result.clicked)
			{
				std::vector<CharacteristicId> all;
				for (const auto &order : orders)
					all.insert(all.end(), order.begin(), order.end());
				SelectCurveInWorkspace(area, all, *result.clicked, result.additive, result.range);
			}
			if (result.step)
				SelectAdjacentCurveInWorkspace(area, active, result.step);
			if (result.family && *result.family < area.groups.size() && (result.edited || result.removeFamily))
			{
				std::vector<PlotArea> before = m_PlotAreas;
				auto &group = area.groups[*result.family];
				if (result.removeFamily)
					area.groups.erase(area.groups.begin() + static_cast<std::ptrdiff_t>(*result.family));
				else
					static_cast<sst::plotlab::CurveFamily &>(group) = *result.edited;
				PushPlotUndo(std::move(before), result.description);
			}
		}
	}

	bool RawPlotPanel::RenderRangeDragLines(PlotArea &area, const std::unordered_map<CharacteristicId, JFMCharacteristicRecord> &records)
	{
		if (m_Store == nullptr)
			return false;
		const auto snapshot = m_Store->CaptureProjectState(area.project);
		const CharacteristicId active = snapshot ? snapshot->selectedCharacteristicId : InvalidCharacteristicId;
		if (active == InvalidCharacteristicId || !records.contains(active))
		{
			FinishRangeUndoGroup(area);
			area.rangeCharacteristic = InvalidCharacteristicId;
			area.rangeInitialized = false;
			return false;
		}
		const auto activeRecord = records.find(active);
		if (activeRecord == records.end() || activeRecord->second.data == nullptr || activeRecord->second.data->voltage.empty())
			return false;

		const std::vector<double> &voltage = activeRecord->second.data->voltage;
		double minimumVoltage = std::numeric_limits<double>::infinity();
		double maximumVoltage = -std::numeric_limits<double>::infinity();
		for (double value : voltage)
		{
			if (!std::isfinite(value))
				continue;
			minimumVoltage = std::min(minimumVoltage, value);
			maximumVoltage = std::max(maximumVoltage, value);
		}
		if (!std::isfinite(minimumVoltage) || !std::isfinite(maximumVoltage) || minimumVoltage >= maximumVoltage)
			return false;

		if (area.rangeCharacteristic != active)
		{
			FinishRangeUndoGroup(area);
			area.rangeCharacteristic = active;
			area.rangeInitialized = false;
		}
		const auto prefit = m_Store->GetPrefitState({area.project, active});
		if (!area.rangeInitialized || (!area.rangeUndoGroupOpen && prefit && prefit->status == "completed"))
		{
			area.rangeLower = minimumVoltage;
			area.rangeUpper = maximumVoltage;
			if (prefit && prefit->fitRange.upperVoltage > prefit->fitRange.lowerVoltage)
			{
				area.rangeLower = prefit->fitRange.lowerVoltage;
				area.rangeUpper = prefit->fitRange.upperVoltage;
			}
			if (prefit && prefit->manualLowerVoltage && prefit->manualUpperVoltage)
			{
				area.rangeLower = *prefit->manualLowerVoltage;
				area.rangeUpper = *prefit->manualUpperVoltage;
			}
			area.rangeInitialized = true;
		}

		sst::ui::plot::RangeStyle rangeStyle;
		rangeStyle.minimum = minimumVoltage;
		rangeStyle.maximum = maximumVoltage;
		const auto interaction = sst::ui::plot::DragRangeX(static_cast<int>(area.id * 10 + 1), static_cast<int>(area.id * 10 + 2),
			area.rangeLower, area.rangeUpper, area.rangeInteraction, rangeStyle);
		const bool wantsResizeCursor = interaction.hovered;
		const bool changed = interaction.changed;
		if (changed)
		{
			if (!area.rangeUndoGroupOpen)
			{
				if (auto undoStack = m_UndoStack.lock())
				{
					if (undoStack->BeginGroup("Change fit range"))
						area.rangeUndoGroupOpen = true;
				}
			}
			if (area.rangeLower != area.rangeUpper)
			{
				CommandContext context;
				context.Set("project", area.project);
				context.Set("characteristic_id", active);
				context.Set("lower_voltage", area.rangeLower);
				context.Set("upper_voltage", area.rangeUpper);
				Execute(JFMSetFitRangeCommandId, std::move(context));
				if (m_EventBus != nullptr && m_Settings != nullptr)
				{
					const JFMUserSettings settings = m_Settings->GetSnapshot();
					if (settings.autoPrefitOnRangeChange)
						m_EventBus->Queue(PrefitRequested{area.project, {active}});
					if (settings.autoFitOnRangeChange)
						m_EventBus->Queue(FitRequested{area.project, {active}});
				}
			}
		}
		if (area.rangeUndoGroupOpen && interaction.ended)
			FinishRangeUndoGroup(area);
		return wantsResizeCursor;
	}

    void RawPlotPanel::Render() {
        SetVisible(false); // The document windows own the actions; no separate controls window.
        RenderPlots();
    }
    void RawPlotPanel::RenderContent() { RenderPlots(); }

    void RawPlotPanel::OnContentSkipped()
    {
        // Closing the controls must not stop rendering independent plot windows.
        RenderPlots();
    }

	void RawPlotPanel::RenderPlots()
	{
        struct FrameTimer {
            double& ms;std::chrono::steady_clock::time_point start=std::chrono::steady_clock::now();
            ~FrameTimer(){ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();}
        } timer{m_PlotFrameMs};
        m_RuntimePreviewFrameMs=0;
        m_Windows.BeginFrame();
        if (m_Store == nullptr) { m_Windows.EndFrame(); return; }


		PlotCreationAction creation = PlotCreationAction::None;
        std::uint64_t focusedArea=0;
        const auto unhideTools=[&] {
            const auto saved=m_Settings?m_Settings->GetSnapshot().rawPlotUnhideTools:std::nullopt;
            return saved?*saved:DefaultUnhideTools(rawPlotTools);
        }();
        for (std::size_t areaIndex = 0; areaIndex < m_PlotAreas.size();)
		{
			PlotArea &area = m_PlotAreas[areaIndex];
			RefreshDynamicGroups(area);
			std::unordered_map<CharacteristicId, JFMCharacteristicRecord> records;
			for (const PlotCurveGroup &group : area.groups)
			{
				for (CharacteristicId id : group.members)
				{
					if (records.contains(id))
						continue;
					if (auto record = m_Store->FindCharacteristicRecord({area.project, id}))
						records.emplace(id, std::move(*record));
				}
			}
			for (PlotCurveGroup &group : area.groups)
			{
				group.members.erase(
					std::remove_if(
						group.members.begin(),
						group.members.end(),
						[&records](CharacteristicId id) {
							return !records.contains(id);
						}),
					group.members.end());
				group.hidden.erase(
					std::remove_if(
						group.hidden.begin(),
						group.hidden.end(),
						[&group](CharacteristicId id) { return !containsId(group.members, id); }),
					group.hidden.end());
			}
			area.groups.erase(
				std::remove_if(area.groups.begin(), area.groups.end(), [](const PlotCurveGroup &group) {
					return group.members.empty() && group.groupingId.empty();
				}),
				area.groups.end());

			area.hoveredCharacteristicId = InvalidCharacteristicId;
			const auto areaSelection = m_Store->CaptureProjectState(area.project);
			const CharacteristicId areaActiveId = areaSelection ? areaSelection->selectedCharacteristicId : InvalidCharacteristicId;
			RenderCurvesWindow(area, records, areaActiveId);
			// Legend labels come from the plotted curves' conditions; what they all share goes to the plot header.
			// ponytail: rebuilt every frame (a few short strings per curve); cache by project revision past ~1000 curves.
			std::vector<JFMCurveConditions> conditions;
			std::vector<std::pair<const PlotCurveGroup *, CharacteristicId>> plotted;
			for (const PlotCurveGroup &group : area.groups)
				for (CharacteristicId id : group.members)
				{
					const auto record = records.find(id);
					if (!group.visible || (area.showOnlyActive && id != areaActiveId) || containsId(group.hidden, id) ||
						record == records.end() || !record->second.data || std::min(record->second.data->voltage.size(), selectYValues(*record->second.data).size()) == 0)
						continue;
					conditions.push_back(JFMConditionsOf(record->second.info, group.title));
					plotted.emplace_back(&group, id);
				}
			auto labelled = LabelJFMCurves(conditions);
			std::map<std::pair<const PlotCurveGroup *, CharacteristicId>, std::string> curveLabels;   // plotted curves only
			for (std::size_t n = 0; n < plotted.size(); ++n)
				curveLabels[plotted[n]] = std::move(labelled.labels[n]);
			bool plotVisible = true;
			const auto *viewport = ImGui::GetMainViewport();
			const float top = viewport->WorkPos.y + ImGui::GetFrameHeightWithSpacing();
			const float height = viewport->WorkSize.y - 2.0f * ImGui::GetFrameHeightWithSpacing();

			ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x, top), ImGuiCond_FirstUseEver);
			ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x, height), ImGuiCond_FirstUseEver);
			const std::string windowTitle = area.title + "###jfm_raw_plot_window_" + std::to_string(area.document->project.id());
			const bool rendered = m_Windows.Render(windowTitle, plotVisible, 0, [&] {

			ImGui::PushID(static_cast<int>(area.id));
            if(ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) SetJFMActiveRawPlot(area.document,area.project);
            if(ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))focusedArea=area.id;
            // plview2: tool chrome per level (None / Unhide / All); hiding a tool never changes data, selection, axes or export.
            const auto shown=[&](std::string_view tool){return PlotToolVisible(area.toolLevel,unhideTools,tool);};
            bool lineStarted=false;
            const auto sameLine=[&]{if(lineStarted)ImGui::SameLine();lineStarted=true;};
            if(shown("create")) {
                sameLine();const auto requested = RenderPlotCreationActions();
                if (requested != PlotCreationAction::None) creation = requested;
            }
			if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
				(void)HandleUndoShortcuts();
            lineStarted=false;
            if(shown("figure")) {
                sameLine();
                if (ImGui::Button("Rename figure..."))
                {
                    area.renaming = true;
                    std::snprintf(area.renameBuffer.data(), area.renameBuffer.size(), "%s", area.title.c_str());
                }
                if (area.renaming)
                {
                    ImGui::SameLine();ImGui::SetNextItemWidth(260.0f);
                    const bool accepted = ImGui::InputText("##plot_rename", area.renameBuffer.data(), area.renameBuffer.size(), ImGuiInputTextFlags_EnterReturnsTrue);
                    ImGui::SameLine();
                    if (accepted || ImGui::Button("OK"))
                    {
                        if (area.renameBuffer[0] != '\0')
                            area.title = area.renameBuffer.data();
                        area.renaming = false;
                    }
                }
            }
            if(shown("selection")) {
                sameLine();
                if (ImGui::Button("Use Selection") && area.project==m_Store->GetActiveProjectHandle())
                    AppendGroups(area,{{"selection","Selection",m_Store->GetSelectedCharacteristicIds(),{}, {}}});
                ImGui::SameLine();
                if (ImGui::Button("Clear"))
                {
                    std::vector<PlotArea> before = m_PlotAreas;
                    area.groups.clear();
                    PushPlotUndo(std::move(before), "Clear raw plot");
                }
            }
            if (shown("figure") && m_PlotAreas.size() > 1)
            {
                sameLine();
                if (ImGui::Button("Close Plot"))
                {
                    ImGui::PopID();
                    plotVisible = false;
                    return;
                }
            }
            if(shown("scale")) {
                int scale = static_cast<int>(area.scale);
                sameLine();
                ImGui::TextUnformatted("Linear");ImGui::SameLine();
                ImGui::RadioButton("##linear", &scale, static_cast<int>(PlotScale::Linear));
                ImGui::SameLine();
                ImGui::TextUnformatted("Semi-log");ImGui::SameLine();
                ImGui::RadioButton("##semi-log", &scale, static_cast<int>(PlotScale::SemiLog));
                area.scale = static_cast<PlotScale>(scale);
                if (!labelled.header.empty())
                {
                    ImGui::SameLine();
                    ImGui::TextDisabled("%s", labelled.header.c_str());
                }
            }
            if(shown("tools")) {
                sameLine();
                if(ImGui::Button("Tools..."))ImGui::OpenPopup("Plot tools");
                if(ImGui::IsItemHovered())ImGui::SetTooltip("Choose the tools shown at the Unhide level (Ctrl+H / Ctrl+Alt+H step the level)");
            }
            if(ImGui::BeginPopup("Plot tools")) {
                auto edited=unhideTools;
                if(RenderPlotToolLevelEditor(rawPlotTools,area.toolLevel,edited) && m_Settings)m_Settings->SetRawPlotUnhideTools(std::move(edited));
                ImGui::EndPopup();
            }
            const int optionColumns=(shown("auto_fit")?2:0)+(shown("curves")?3:0)+(shown("legend")?1:0);
            if(optionColumns>0 && ImGui::BeginTable("##plot-options",optionColumns,ImGuiTableFlags_SizingStretchSame)) {
                const float labelWidth=sst::ui::widgets::LabelColumnWidth();sst::ui::widgets::LabelColumnWidth()=125;
                if(shown("auto_fit")) {ImGui::TableNextColumn();sst::ui::widgets::Checkbox("Auto fit", &area.autoFit);}
                if(shown("curves")) {ImGui::TableNextColumn();sst::ui::widgets::Checkbox("Show only active",&area.showOnlyActive);}
                if(shown("auto_fit")) {ImGui::TableNextColumn();sst::ui::widgets::Float("Scroll out", &area.fitPadding, .01f, 0.0f, 0.5f, "%.2f");}
                if(shown("legend")) {ImGui::TableNextColumn();sst::ui::widgets::Checkbox("Figure legend", &area.showLegend);}
                if(shown("curves")) {
                    ImGui::TableNextColumn();sst::ui::widgets::Checkbox("Curves window", &area.curvesWindowVisible);
                    ImGui::TableNextColumn();sst::ui::widgets::Checkbox("Curves / Legend", &area.document->view.curvesColumn);
                }
                sst::ui::widgets::LabelColumnWidth()=labelWidth;
                ImGui::EndTable();
            }


			// Up/Down step the active curve through the shown curves in family order (owner 12-10: with or without Show only active).
			if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive())
			{
				if (ImGui::IsKeyPressed(ImGuiKey_DownArrow))
					SelectAdjacentCurveInWorkspace(area, areaActiveId, 1);
				else if (ImGui::IsKeyPressed(ImGuiKey_UpArrow))
					SelectAdjacentCurveInWorkspace(area, areaActiveId, -1);
			}


			const std::string plotId = "##jfm_raw_plot_" + std::to_string(area.id);

			const ImPlotFlags plotFlags = area.showLegend ? ImPlotFlags_None : ImPlotFlags_NoLegend;
			if (shown("export")) JFMPlotExportControls(*area.document);
            sst::ui::plot::PlotSpec figureSpec;
            figureSpec.x.label="Voltage";figureSpec.x.unit="V";figureSpec.y.label="Current";figureSpec.y.unit="A";
            if(!records.empty()) {
                const auto units=plotUnits(records.begin()->second);figureSpec.x.unit=units[0];figureSpec.y.unit=units[1];
                if(units[2]=="current_density")figureSpec.y.label="Current density";
            }
            // Semi-log draws |I| (11-18 behaviour): an explicit JFM transform, named on the axis; stored results keep their sign.
            if(area.scale==PlotScale::SemiLog)figureSpec.y.label="|"+figureSpec.y.label+"|";
            if(!area.document->editor.error.empty())ImGui::TextWrapped("%s",area.document->editor.error.c_str());
            figureSpec.y.scale = area.scale == PlotScale::SemiLog ? sst::ui::plot::AxisScale::Log10 : sst::ui::plot::AxisScale::Linear;
            figureSpec.legend = {area.showLegend, true, true}; figureSpec.padding=area.fitPadding;
            figureSpec.autoFit = area.autoFit ? sst::ui::plot::AutoFit::Always : sst::ui::plot::AutoFit::Manual;
            area.document->SetSpec(figureSpec);
			const auto selectionBefore=area.document->editor.selected;
            area.document->editor.sidebarCurves = [&] { RenderCurvesFamily(area, records, areaActiveId); }; // OWN1210-46 N sidebar Curves tab
            const bool plotFont = BeginPlotDocumentFrame(*area.document);
            area.document->editor.sidebarCurves = nullptr;
			if (plotFont && ImPlot::BeginPlot(plotId.c_str(), area.document->preview.size, plotFlags))
			{
				ImPlot::SetupAxes("Voltage (V)", "Current (A)");
				if (area.showLegend)
					ImPlot::SetupLegend(ImPlotLocation_NorthEast, ImPlotLegendFlags_Outside | ImPlotLegendFlags_NoButtons);
				if (area.scale == PlotScale::SemiLog)
					ImPlot::SetupAxisScale(ImAxis_Y1, ImPlotScale_Log10);

				const JFMUserSettings plotSettings = m_Settings != nullptr ? m_Settings->GetSnapshot() : JFMUserSettings{};
				const bool semiLog = area.scale == PlotScale::SemiLog;
				const auto magnitude = [semiLog](const double *y, std::size_t n, std::vector<double> &storage) -> const double * {
					if (!semiLog)
						return y;
					storage.assign(y, y + n);
					for (double &value : storage)
						value = std::abs(value);
					return storage.data();
				};
				std::vector<std::string> emphasized; // transient: hovered curve + its models, models of selected curves
				for (const PlotCurveGroup &group : area.groups)
				{
                    area.document->currentGroup=group.key;
                    // The curve family colours this group (rank gradient, overrides); layer group rules from older figures are
                    // dropped once, keeping their look (setGroupRules bakes the resolved style).
                    if(std::get<sst::plotlab::Layer>(area.document->project.object(area.document->layer).data).groupRules.contains(group.key))
                        sst::plotlab::setGroupRules(area.document->project,area.document->layer,group.key,std::nullopt).apply(area.document->project);
					if (!group.visible)
						continue;
					const auto ordered = sst::plotlab::OrderedMembers(group, FamilyParameter(area, group));
					for (CharacteristicId id : group.members)
					{
						const auto measurementLabel = curveLabels.find({&group, id});
						if (measurementLabel == curveLabels.end())
							continue;
						const auto characteristic = records.find(id);
						const JFMCharacteristicData &data = *characteristic->second.data;
                        const auto add=[&](const sst::ui::plot::SeriesEntryView& source,
                            const std::optional<std::map<std::string,sst::plotlab::SeriesMetadata>>& metadata=std::nullopt) {
                            const auto plot=AddPlotDocumentSeries(*area.document,source,area.scale==PlotScale::SemiLog,metadata);
                            if(plot)area.sourceCharacteristics[plot]=id;
                            return plot;
                        };
						const std::vector<double> &x = data.voltage;
						const std::vector<double> &rawY = selectYValues(data);
						const std::size_t count = std::min(x.size(), rawY.size());
						// Curve-family colour: figure override > colour stored on the measurement > rank gradient (hidden curves keep their slot).
						const ImPlotSpec rawSpec(ImPlotProp_LineColor, toVec4(sst::plotlab::MemberColour(group, ordered, id, characteristic->second.info.plotColor)));
						const std::string curveLabel = JFMCurveSeriesId(JFMCurveRole::Raw, measurementLabel->second, group.key, id);
                        area.document->currentGroup=group.key;
                        std::map<std::string,sst::plotlab::SeriesMetadata> metadata;
                        if(characteristic->second.info.temperatureK)metadata["T_K"]={*characteristic->second.info.temperatureK,"K"};
                        const auto rawStyle=sst::ui::plot::FromImPlotStyle(rawSpec);
                        std::vector<double> rawMagnitude;
                        const auto rawPlot=add({curveLabel.c_str(), {x.data(), magnitude(rawY.data(),count,rawMagnitude), static_cast<std::size_t>(count)}, sst::ui::plot::SeriesKind::Line, rawStyle},metadata);
                        if(rawPlot && area.hoveredCharacteristicId==id)emphasized.push_back(std::to_string(rawPlot));
                        area.document->currentGroup=group.key+":model";
                        // Model curves wear the colour the measurement is drawn in (T map, group palette or user override),
                        // differ by line style, and thicken while their measurement is selected.
                        auto measuredColor=rawPlot?sst::plotlab::resolveGroupStyle(area.document->project,rawPlot).color:rawStyle.color;
                        if(measuredColor[3]<0)measuredColor=rawStyle.color;
                        // Emphasis is transient (editor.emphasized): it never writes the stored style, so no revision or Undo.
                        const bool highlighted=area.hoveredCharacteristicId==id || (areaSelection && containsId(areaSelection->selectedCharacteristicIds,id));
                        const auto addModel=[&](JFMCurveRole role,const std::vector<double>& modelX,const std::vector<double>& modelY,float weight,const std::array<float,4>& legacyColor) {
                            const std::size_t points=std::min(modelX.size(),modelY.size());
                            if(points==0)return;
                            ImPlotSpec lineSpec;lineSpec.LineWeight=weight;
                            auto style=sst::ui::plot::FromImPlotStyle(lineSpec);style.color=measuredColor;style.lineStyle=JFMCurveLineStyle(role);
                            std::vector<double> modelMagnitude;
                            if(const auto plot=add({JFMCurveSeriesId(role,measurementLabel->second,group.key,id),{modelX.data(),magnitude(modelY.data(),points,modelMagnitude),points},sst::ui::plot::SeriesKind::Line,style})) {
                                LinkJFMModelStyle(area.document->project,plot,style,legacyColor);
                                if(highlighted)emphasized.push_back(std::to_string(plot));
                            }
                        };
                        const auto [runtime,reference]=m_Store->GetRuntimePreview(area.project);
                        const auto runtimeStart=std::chrono::steady_clock::now();
                        const auto overlay=[&](const Ref<const JFMModelPreview>& curve,bool live) {
                            if(!curve||curve->characteristic!=id)return;
                            const auto label=(live?"Model preview r":"Previous model r")+std::to_string(curve->revision->model.revision)+
                                (curve->runId.empty()?"":" / "+curve->runId)+"###runtime_"+(live?std::string("live_"):std::string("reference_"))+group.key+"_"+std::to_string(id);
                            ImPlotSpec style;style.LineColor=live?ImVec4(.15f,.65f,.7f,1):ImVec4(.85f,.55f,.15f,1);
                            style.LineWeight=2;
                            const std::size_t points=std::min(curve->voltage.size(),curve->current.size());std::vector<double> overlayMagnitude;
                            const auto plot=add({label.c_str(),{curve->voltage.data(),magnitude(curve->current.data(),points,overlayMagnitude),points},sst::ui::plot::SeriesKind::Line,sst::ui::plot::FromImPlotStyle(style)});
                            if(plot && area.hoveredCharacteristicId==id)emphasized.push_back(std::to_string(plot));
                        };
                        overlay(reference,false);overlay(runtime,true);
                        if(runtime||reference)m_RuntimePreviewFrameMs+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-runtimeStart).count();
						const auto fitCurve = m_Store->GetFitCurve({area.project, id});
						if (plotSettings.showFitCurves && fitCurve)
						{
							std::vector<double> fitRangeX;
							std::vector<double> fitRangeY;
							const std::vector<double> *fitX = &fitCurve->voltage;
							const std::vector<double> *fitY = &fitCurve->current;
							if (plotSettings.fitCurvesFitRangeOnly && characteristic->second.info.fit && characteristic->second.info.fit->fitRange.upperVoltage > characteristic->second.info.fit->fitRange.lowerVoltage)
							{
								copyFitRange(*fitCurve, characteristic->second.info.fit->fitRange, fitRangeX, fitRangeY);
								fitX = &fitRangeX;
								fitY = &fitRangeY;
							}
							addModel(JFMCurveRole::Fit, *fitX, *fitY, plotSettings.fitCurveLineWeight, plotSettings.fitCurveColor);
						}
						if (plotSettings.showTunedCurves && characteristic->second.info.temperatureK && (characteristic->second.info.fit || characteristic->second.info.prefit))
						{
							const std::string model = characteristic->second.info.fit ? characteristic->second.info.fit->modelId : characteristic->second.info.prefit->modelId;
							std::vector<double> tunedX = x;
							std::vector<double> tunedY;
							tunedY.reserve(tunedX.size());
							const auto parameters = tunedParameters(characteristic->second.info);
							for (double voltage : tunedX)
								tunedY.push_back(EvaluateJFMCurrent(model, voltage, *characteristic->second.info.temperatureK, parameters));
							if (plotSettings.tunedCurvesFitRangeOnly)
							{
								const JFMFitRange *range = characteristic->second.info.fit ? &characteristic->second.info.fit->fitRange : &characteristic->second.info.prefit->fitRange;
								if (range->upperVoltage > range->lowerVoltage)
								{
									JFMFitCurve tunedCurve{tunedX, tunedY};
									std::vector<double> rangeX;
									std::vector<double> rangeY;
									copyFitRange(tunedCurve, *range, rangeX, rangeY);
									tunedX = std::move(rangeX);
									tunedY = std::move(rangeY);
								}
							}
							addModel(JFMCurveRole::Tuned, tunedX, tunedY, plotSettings.tunedCurveLineWeight, plotSettings.tunedCurveColor);
						}
                        // Keep the thinner prefit visible when fit and prefit coincide.
						const auto curve = m_Store->GetPrefitCurve({area.project, id});
						if (plotSettings.showPrefitCurves && curve)
						{
							std::optional<JFMPrefitState> prefitState;
							if (plotSettings.prefitCurvesFitRangeOnly)
								prefitState = m_Store->GetPrefitState({area.project, id});
							std::vector<double> fitRangeX;
							std::vector<double> fitRangeY;
							const std::vector<double> *prefitX = &curve->voltage;
							const std::vector<double> *prefitY = &curve->current;
							if (prefitState && prefitState->fitRange.upperVoltage > prefitState->fitRange.lowerVoltage)
							{
								copyFitRange(*curve, prefitState->fitRange, fitRangeX, fitRangeY);
								prefitX = &fitRangeX;
								prefitY = &fitRangeY;
							}
							addModel(JFMCurveRole::Prefit, *prefitX, *prefitY, plotSettings.prefitCurveLineWeight, plotSettings.prefitCurveColor);
						}
					}
				}
				SetupPlotDocumentAxes(*area.document, true);
				const bool rangeCursor = RenderRangeDragLines(area, records);
				area.document->editor.emphasized = std::move(emphasized);
				EndPlotDocument(*area.document, figureSpec, plotId.c_str());
				// Auto fit stays on after a manual zoom/pan until the user turns it off (11-18 behaviour, owner 12-10).
				if (rangeCursor)
					ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
			}
			else
				FinishRangeUndoGroup(area);
            if(selectionBefore!=area.document->editor.selected) {
                std::vector<CharacteristicId> selected;
                for(const auto plot:area.document->project.children(area.document->layer)) {
                    if(std::find(area.document->editor.selected.begin(),area.document->editor.selected.end(),std::to_string(plot))==area.document->editor.selected.end())continue;
                    if(const auto source=area.sourceCharacteristics.find(plot);source!=area.sourceCharacteristics.end() && records.contains(source->second))
                        appendUnique(selected,{source->second});
                }
                m_Store->SetSelectedCharacteristics(area.project,selected,selected.empty()?InvalidCharacteristicId:selected.front());
            }
			if (plotFont) ImGui::PopFont();
			if (area.project == m_Store->GetActiveProjectHandle() && ImGui::BeginDragDropTarget())
			{
				if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("JFM_CHARACTERISTIC_ID"))
				{
					const CharacteristicId id = *static_cast<const CharacteristicId *>(payload->Data);
					std::vector<CharacteristicId> ids = m_Store->GetSelectedCharacteristicIds();
					if (!containsId(ids, id))
						ids = {id};
                    AppendGroups(area,{{"selection","Selection",std::move(ids),{}, {}}});
				}
				ImGui::EndDragDropTarget();
			}
			ImGui::PopID();
            }, false, GetState().dockId);
            if (!rendered) FinishRangeUndoGroup(area);

			if (!plotVisible)
			{
                if(JFMActiveRawPlot(area.project)==area.document)SetJFMActiveRawPlot({},InvalidProjectHandle);
				FinishRangeUndoGroup(area);
				m_PlotAreas.erase(m_PlotAreas.begin() + static_cast<std::ptrdiff_t>(areaIndex));
			}
			else
				++areaIndex;
		}
        m_Windows.EndFrame();
        // Ctrl+H targets the plot focused this frame; never while typing or in a popup (KeymapResolver context).
        m_FocusedAreaId=focusedArea;
        const bool focusContext=focusedArea && !ImGui::GetIO().WantTextInput && !ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId|ImGuiPopupFlags_AnyPopupLevel);
        if(auto contexts=m_ContextManager.lock(); contexts && (focusContext || m_FocusContextActive))contexts->SetActive(JFMRawPlotFocusedContext,focusContext);
        m_FocusContextActive=focusContext;
        switch (creation) {
        case PlotCreationAction::Empty: m_PlotAreas.emplace_back(CreatePlotArea()); break;
        case PlotCreationAction::Selection: PlotIds(m_Store->GetSelectedCharacteristicIds(), {}, m_Store->GetActiveProjectHandle()); break;
        case PlotCreationAction::Series: PlotSeries(m_Store->GetSelectedSeriesId()); break;
        case PlotCreationAction::Group: PlotSelectedGroup(); break;
        default: break;
        }
	}
} // namespace SST::Prototypes::JFM
