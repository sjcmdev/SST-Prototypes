#include "Core/dspch.hpp"

#include "Presentation/Panels/MonteCarloScatterPanel.hpp"
#include "IO/JFMPlotExport.hpp"
#include "IO/JFMCampaignJobs.hpp"
#include <sst/ui/Widgets/LabelledControls.hpp>
#include "Presentation/JFMPlotWidgets.hpp"

#include "Analysis/JFMMonteCarloStatistics.hpp"
#include "Core/Platform/NativeFileDialog.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <imgui.h>
#include <imgui_internal.h>
#include <optional>
#include <sstream>

namespace SST::Prototypes::JFM
{
	namespace
	{
		constexpr NativeFileDialogFilter PngFilter{"PNG image", "png"};
		constexpr NativeFileDialogFilter TsvFilter{"TSV data", "tsv"};

		std::string FileToken(std::string value)
		{
			for (char &character : value)
			{
				if (!std::isalnum(static_cast<unsigned char>(character)) && character != '-' && character != '_')
					character = '_';
			}
			return value;
		}

		Path EnsureExtension(Path path, const char *extension)
		{
			const std::string text = path.Utf8();
			const std::string suffix = extension;
			if (text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix)
				return path;
			auto result = path.Native();
			result += suffix;
			return Path::FromResolved(std::move(result));
		}



		std::vector<JFMMonteCarloParameterPair> DefaultPairsForResult(
			const JFMFitMonteCarloSettings &settings,
			const JFMMonteCarloResult &result)
		{
			std::vector<JFMMonteCarloParameterPair> pairs;
			for (const JFMMonteCarloParameterPair &pair : settings.defaultParameterPairs)
			{
				const auto x = std::find(result.parameterNames.begin(), result.parameterNames.end(), pair.x);
				const auto y = std::find(result.parameterNames.begin(), result.parameterNames.end(), pair.y);
				if (x != result.parameterNames.end() && y != result.parameterNames.end() && x != y)
					pairs.push_back(pair);
			}
			return pairs;
		}

		std::vector<JFMMonteCarloParameterPair> AllPairsForResult(const JFMMonteCarloResult &result)
		{
			std::vector<JFMMonteCarloParameterPair> pairs;
			for (std::size_t x = 0; x < result.parameterNames.size(); ++x)
				for (std::size_t y = x + 1; y < result.parameterNames.size(); ++y)
					pairs.push_back({result.parameterNames[x], result.parameterNames[y]});
			return pairs;
		}

		std::optional<int> ParameterIndex(const JFMMonteCarloResult &result, const std::string &name)
		{
			const auto found = std::find(result.parameterNames.begin(), result.parameterNames.end(), name);
			if (found == result.parameterNames.end())
				return std::nullopt;
			return static_cast<int>(std::distance(result.parameterNames.begin(), found));
		}




	}

	MonteCarloScatterPanel::MonteCarloScatterPanel(
		Ref<JFMWorkspaceStore> store,
		Ref<JFMUserSettingsStore> settings,
		Ref<EventBus> eventBus,
		std::string title,
		bool visibleByDefault)
		: EditorWindow("jfm.mc_scatter", std::move(title), visibleByDefault, {.duplicable = true, .kind = PanelKind::Document, .home = DockZone::Main}),
		  m_Store(std::move(store)),
		  m_Settings(std::move(settings)),
		  m_EventBus(std::move(eventBus))
	{
		AddGroup();
		if (m_EventBus != nullptr)
		{
			AddSubscription(m_EventBus->Subscribe<MonteCarloRequested>([this](const MonteCarloRequested &event) {
                if(m_RunView)return;
				SetVisible(true);
				AddPlots(event.project, event.ids);
			}));
			AddSubscription(m_EventBus->Subscribe<MonteCarloCompleted>([this](const MonteCarloCompleted &event) {
                if(!m_RunView)AddPlot(event.ref);
			}));
		}
	}

	WindowDuplicate MonteCarloScatterPanel::Duplicate() const
	{
		auto copy = CreateRef<MonteCarloScatterPanel>(m_Store, m_Settings, m_EventBus, GetTitle(), IsVisible());
        copy->m_Windows.UseInstanceIdentity();
        (void)copy->RestoreViewState(CaptureViewState());
        return {copy, {}};
	}

	void MonteCarloScatterPanel::AddGroup(std::string title)
	{
		PlotGroup group;
		group.id = m_NextGroupId++;
		group.title = title.empty() ? "MC group " + std::to_string(group.id) : std::move(title);
		m_Groups.push_back(std::move(group));
		m_ActiveGroup = m_Groups.size() - 1;
	}

    std::any MonteCarloScatterPanel::CaptureViewState() const {
        ViewState state{m_Groups, {}, m_ActiveGroup, m_ActivePlot, m_RunView};
        if(state.run) {
            if(state.run->project!=m_Store->GetActiveProjectHandle())return ViewState{};
            state.run->document=state.run->document->Clone();
            if(!state.run->sampleFile.empty())if(const auto project=m_Store->GetProjectPath(state.run->project)) {
                std::error_code error;const auto relative=std::filesystem::relative(std::filesystem::u8path(state.run->sampleFile),project->Native().parent_path(),error);
                if(!error)state.run->sampleFile=relative.generic_string();
            }
            return state;
        }
        const auto project = m_Store->GetActiveProjectHandle();
        for (auto& group : state.groups) {
            std::erase_if(group.plots, [project](const auto& plot) { return plot.ref.project != project; });
            for (auto& plot : group.plots) {
                state.characteristics.push_back(plot.ref.characteristic);
                plot.document = plot.document->Clone();
            }
        }
        return state;
    }
    bool MonteCarloScatterPanel::ClearProjectViewSettings() {
        if(m_RunView) {m_RunView->curves={};m_RunView->scatter={};m_RunView->document->ClearViewSettings();return true;}
        for(auto& group:m_Groups)for(auto& plot:group.plots)if(plot.ref.project==m_Store->GetActiveProjectHandle()) {
            const auto x=plot.options.xParameter,y=plot.options.yParameter;plot.options={};plot.options.xParameter=x;plot.options.yParameter=y;
            plot.axesInitialized=false;plot.document->ClearViewSettings();
        }
        return true;
    }
    bool MonteCarloScatterPanel::RestoreViewState(const std::any& value) {
        if (!value.has_value()) return true;
        const auto* saved = std::any_cast<ViewState>(&value);
        if (!saved) return false;
        auto state = *saved;
        m_RunView=state.run;
        if(m_RunView) {
            m_RunView->project=m_Store->GetActiveProjectHandle();m_RunView->document=m_RunView->document->Clone();
            if(!m_RunView->sampleFile.empty() && std::filesystem::u8path(m_RunView->sampleFile).is_relative())
                if(const auto project=m_Store->GetProjectPath())m_RunView->sampleFile=(project->Native().parent_path()/std::filesystem::u8path(m_RunView->sampleFile)).string();
            return true;
        }
        const auto project=m_Store->GetActiveProjectHandle();
        std::erase_if(m_Groups,[project](const auto& group){return !group.plots.empty() && std::all_of(group.plots.begin(),group.plots.end(),[project](const auto& plot){return plot.ref.project==project;});});
        for(auto& group:m_Groups)std::erase_if(group.plots,[project](const auto& plot){return plot.ref.project==project;});
        if(m_Groups.size()==1 && m_Groups.front().plots.empty() && m_Groups.front().title=="MC group 1")m_Groups.clear();
        std::set<std::uint64_t> groupIds,plotIds;
        for(const auto& group:m_Groups) {groupIds.insert(group.id);for(const auto& plot:group.plots)plotIds.insert(plot.id);}
        const auto offset=m_Groups.size();
        auto active=state.activePlot;
        std::size_t index = 0;
        for (auto& group : state.groups) {
            if(groupIds.contains(group.id)) {while(groupIds.contains(m_NextGroupId))++m_NextGroupId;group.id=m_NextGroupId++;}
            groupIds.insert(group.id);
            m_NextGroupId = std::max(m_NextGroupId, group.id + 1);
            for (auto& plot : group.plots) {
                const auto oldId=plot.id;
                if(plotIds.contains(plot.id)) {while(plotIds.contains(m_NextPlotId))++m_NextPlotId;plot.id=m_NextPlotId++;}
                plotIds.insert(plot.id);if(state.activePlot==oldId)active=plot.id;
                plot.ref = {project, state.characteristics.at(index++)};
                plot.document = plot.document->Clone();
                m_NextPlotId = std::max(m_NextPlotId, plot.id + 1);
            }
        }
        m_ActiveGroup = state.groups.empty() ? (offset ? offset-1 : 0) : offset+state.activeGroup;
        for(auto& group:state.groups)m_Groups.push_back(std::move(group));
        m_ActivePlot=active;
        m_RebuildDockLayout = false;
        return true;
    }
    std::string MonteCarloScatterPanel::EncodeViewState(const std::any& state) const {
        return state.has_value() ? nlohmann::json(std::any_cast<const ViewState&>(state)).dump() : std::string{};
    }
    std::any MonteCarloScatterPanel::DecodeViewState(const std::string& text) const {
        if (text.empty()) return {};
        auto state = nlohmann::json::parse(text).get<ViewState>();
        if(state.run && !state.run->sampleFile.empty() && std::filesystem::u8path(state.run->sampleFile).is_relative())
            if(const auto project=m_Store->GetProjectPath())state.run->sampleFile=(project->Native().parent_path()/std::filesystem::u8path(state.run->sampleFile)).string();
        if(state.run && (state.run->runId.empty() || !state.run->characteristic || state.run->kind<0 || state.run->kind>2 || state.run->sampleCount<0 ||
            (state.run->temperatureK && (!std::isfinite(*state.run->temperatureK) || *state.run->temperatureK<=0))))
            throw std::invalid_argument("Invalid MC run view");
        if(state.run) {
            const auto& o=state.run->scatter;
            for(const auto& color:o.sigmaColors)ValidateSessionColor(color);
            if(state.run->curves.iteration<0 || o.xParameter<0 || o.yParameter<0 || !std::isfinite(o.zoomOut) || o.zoomOut<0 || o.zoomOut>1 ||
                (o.hasAxisLimits && (!std::isfinite(o.xMinimum) || !std::isfinite(o.xMaximum) || !std::isfinite(o.yMinimum) || !std::isfinite(o.yMaximum) || o.xMinimum>=o.xMaximum || o.yMinimum>=o.yMaximum)))
                throw std::invalid_argument("Invalid MC run plot options");
        }
        std::size_t count = 0; std::set<std::uint64_t> plots, groups;
        for (const auto& group : state.groups) {
            if (!group.id || group.id == UINT64_MAX || !groups.insert(group.id).second) throw std::invalid_argument("Invalid MC group ID");
            for (const auto& plot : group.plots) {
                const auto& o = plot.options;
                for(const auto& color:o.sigmaColors)ValidateSessionColor(color);
                if (!plot.id || plot.id == UINT64_MAX || !plots.insert(plot.id).second || o.xParameter < 0 || o.yParameter < 0 ||
                    !std::isfinite(o.zoomOut) || o.zoomOut < 0 || o.zoomOut > 1 ||
                    (o.hasAxisLimits && (!std::isfinite(o.xMinimum) || !std::isfinite(o.xMaximum) || !std::isfinite(o.yMinimum) || !std::isfinite(o.yMaximum) || o.xMinimum >= o.xMaximum || o.yMinimum >= o.yMaximum)))
                    throw std::invalid_argument("Invalid MC plot state");
                ++count;
            }
        }
        if (count != state.characteristics.size() || (!state.groups.empty() && state.activeGroup >= state.groups.size()))
            throw std::invalid_argument("Invalid MC plot source references");
        return state;
    }

	void MonteCarloScatterPanel::AddPlot(JFMCharacteristicRef ref)
	{
		AddPlot(ref, -1, -1);
	}

	void MonteCarloScatterPanel::AddPlot(JFMCharacteristicRef ref, int xParameter, int yParameter, int initialPlacement, int dockSlot, bool open)
	{
		if (ref.project == InvalidProjectHandle || ref.characteristic == InvalidCharacteristicId)
			return;
		if (m_Groups.empty())
			AddGroup();
		PlotGroup &group = m_Groups[std::min(m_ActiveGroup, m_Groups.size() - 1)];
		const auto existing = std::find_if(group.plots.begin(), group.plots.end(), [ref, xParameter, yParameter](const PlotState &plot) {
			return plot.ref == ref
				&& (xParameter < 0 || plot.options.xParameter == xParameter)
				&& (yParameter < 0 || plot.options.yParameter == yParameter);
		});
		if (existing != group.plots.end())
		{
			m_ActivePlot = existing->id;
			existing->open = existing->open || open;
			return;
		}
		PlotState plot;
		plot.id = m_NextPlotId++;
		plot.ref = ref;
		if (m_Settings != nullptr)
		{
			const JFMFitMonteCarloSettings settings = m_Settings->GetSnapshot().fitMonteCarlo;
			plot.options.zoomOut = settings.scatterZoomOut;
			plot.options.showSigmaClasses = settings.showSigmaClasses;
			plot.options.showSigmaEllipses = settings.showSigmaEllipses;
			plot.options.sigmaColors = settings.sigmaColors;
		}
		if (xParameter >= 0 && yParameter >= 0 && xParameter != yParameter)
		{
			plot.options.xParameter = xParameter;
			plot.options.yParameter = yParameter;
			plot.axesInitialized = true;
		}
		plot.needsInitialPlacement = initialPlacement >= 0;
		plot.initialPlacement = initialPlacement;
		plot.needsDock = dockSlot >= 0;
		plot.dockSlot = dockSlot;
		plot.open = open;
		m_ActivePlot = plot.id;
		group.plots.push_back(std::move(plot));
	}

	void MonteCarloScatterPanel::AddPlots(ProjectHandle project, const std::vector<CharacteristicId> &ids)
	{
		for (CharacteristicId id : ids)
			AddPlot({project, id});
	}

	void MonteCarloScatterPanel::AddDefaultPlotsForCharacteristic(ProjectHandle project, const JFMCharacteristicInfo &info, int &placement)
	{
		const Ref<const JFMMonteCarloResult> result = m_Store != nullptr ? m_Store->GetMonteCarloResult({project, info.id}) : nullptr;
		if (result == nullptr)
			return;
		AddGroup(info.name);
		const JFMFitMonteCarloSettings settings = m_Settings != nullptr ? m_Settings->GetSnapshot().fitMonteCarlo : JFMFitMonteCarloSettings{};
		std::vector<JFMMonteCarloParameterPair> pairs = DefaultPairsForResult(settings, *result);
		if (pairs.empty())
		{
			const std::vector<JFMMonteCarloParameterPair> allPairs = AllPairsForResult(*result);
			if (!allPairs.empty())
				pairs.push_back(allPairs[static_cast<std::size_t>(std::clamp(m_AddPlotPair, 0, static_cast<int>(allPairs.size()) - 1))]);
		}
		int pairIndex = 0;
		for (const JFMMonteCarloParameterPair &pair : pairs)
		{
			const std::optional<int> x = ParameterIndex(*result, pair.x);
			const std::optional<int> y = ParameterIndex(*result, pair.y);
			if (x && y)
			{
				const bool primary = pair.x == "A" && pair.y == "I0";
				const int dockSlot = primary || pairIndex == 0 ? 0 : 1;
				AddPlot({project, info.id}, *x, *y, placement++, dockSlot, true);
				++pairIndex;
			}
		}
	}

	void MonteCarloScatterPanel::InitializeAxes(PlotState &plot, const JFMMonteCarloResult &result) const
	{
		plot.axesInitialized = true;
		if (result.parameterNames.size() < 2)
			return;
		if (m_Settings != nullptr)
		{
			const auto &pairs = m_Settings->GetSnapshot().fitMonteCarlo.defaultParameterPairs;
			for (const JFMMonteCarloParameterPair &pair : pairs)
			{
				const auto x = std::find(result.parameterNames.begin(), result.parameterNames.end(), pair.x);
				const auto y = std::find(result.parameterNames.begin(), result.parameterNames.end(), pair.y);
				if (x != result.parameterNames.end() && y != result.parameterNames.end() && x != y)
				{
					plot.options.xParameter = static_cast<int>(std::distance(result.parameterNames.begin(), x));
					plot.options.yParameter = static_cast<int>(std::distance(result.parameterNames.begin(), y));
					return;
				}
			}
		}
		plot.options.xParameter = 0;
		plot.options.yParameter = 1;
	}

	Path MonteCarloScatterPanel::OutputDirectory(JFMCharacteristicRef ref) const
	{
        (void)ref;
        return JFMPlotExportDirectory();
	}

	std::string MonteCarloScatterPanel::PlotWindowTitle(const PlotState &plot, const JFMMonteCarloResult &result) const
	{
		const auto record = m_Store != nullptr ? m_Store->FindCharacteristicRecord(plot.ref) : std::nullopt;
		const std::string name = record ? record->info.name : "Characteristic " + std::to_string(plot.ref.characteristic);
		const int xParameter = std::clamp(plot.options.xParameter, 0, static_cast<int>(result.parameterNames.size()) - 1);
		const int yParameter = std::clamp(plot.options.yParameter, 0, static_cast<int>(result.parameterNames.size()) - 1);
		return name + " - " + result.parameterNames[xParameter] + " vs " + result.parameterNames[yParameter];
	}

	std::string MonteCarloScatterPanel::PlotDataFileName(const PlotState &plot, const JFMMonteCarloResult &result, bool uncertaintyOnly) const
	{
		const auto record = m_Store != nullptr ? m_Store->FindCharacteristicRecord(plot.ref) : std::nullopt;
		const std::string characteristicName = FileToken(record ? record->info.name : "characteristic-" + std::to_string(plot.ref.characteristic));
		const int xParameter = std::clamp(plot.options.xParameter, 0, static_cast<int>(result.parameterNames.size()) - 1);
		const int yParameter = std::clamp(plot.options.yParameter, 0, static_cast<int>(result.parameterNames.size()) - 1);
		const std::string pair = FileToken(result.parameterNames[xParameter]) + "-vs-" + FileToken(result.parameterNames[yParameter]);
		return (uncertaintyOnly ? "uncertainty-" : "") + characteristicName + "__" + pair + ".tsv";
	}

	bool MonteCarloScatterPanel::ExportPlot(const PlotState &plot, bool uncertaintyOnly, std::optional<Path> directory) const
	{
		if (m_Store == nullptr)
			return false;
		const Ref<const JFMMonteCarloResult> result = m_Store->GetMonteCarloResult(plot.ref);
		if (result == nullptr)
			return false;
		if (!directory)
			directory = OutputDirectory(plot.ref);
		std::error_code error;
		(void)FileSystem::CreateDirectories(directory->Native(), error);
		if (error)
			return false;
		return ExportPlotToFile(plot, uncertaintyOnly, directory->Join(PlotDataFileName(plot, *result, uncertaintyOnly)));
	}

	bool MonteCarloScatterPanel::ExportPlotToFile(const PlotState &plot, bool uncertaintyOnly, const Path &path) const
	{
		if (m_Store == nullptr)
			return false;
		const Ref<const JFMMonteCarloResult> result = m_Store->GetMonteCarloResult(plot.ref);
		if (result == nullptr || result->parameterNames.size() < 2)
			return false;
		const int xParameter = std::clamp(plot.options.xParameter, 0, static_cast<int>(result->parameterNames.size()) - 1);
		const int yParameter = std::clamp(plot.options.yParameter, 0, static_cast<int>(result->parameterNames.size()) - 1);
		const auto statistics = CalculateJFMMonteCarloScatterStatistics(*result, xParameter, yParameter);
		if (!statistics)
			return false;
		std::error_code error;
		(void)FileSystem::CreateDirectories(path.parent_path().Native(), error);
		if (error)
			return false;
		std::ofstream output(path.Native());
		if (!output)
			return false;
		output << std::setprecision(17);
		if (uncertaintyOnly)
		{
			output << "x\ty\tmean_x\tmean_y\tstd_x\tstd_y\tcovariance_xy\n";
			output << result->parameterNames[xParameter] << '\t' << result->parameterNames[yParameter] << '\t'
				<< statistics->meanX << '\t' << statistics->meanY << '\t'
				<< std::sqrt(std::max(0.0, statistics->covarianceXX)) << '\t'
				<< std::sqrt(std::max(0.0, statistics->covarianceYY)) << '\t'
				<< statistics->covarianceXY << '\n';
		}
		else
		{
			std::array<std::vector<const JFMMonteCarloScatterPoint *>, 5> classes;
			for (const JFMMonteCarloScatterPoint &point : statistics->points)
				if (point.sigmaClass < classes.size())
					classes[point.sigmaClass].push_back(&point);
			const auto &labels = JFMSigmaTsvLabels;
			for (std::size_t sigma = 0; sigma < classes.size(); ++sigma)
			{
				if (sigma > 0)
					output << '\t';
				output << labels[sigma] << '_' << result->parameterNames[xParameter]
					<< '\t' << labels[sigma] << '_' << result->parameterNames[yParameter]
					<< '\t' << labels[sigma] << "_delta_chi2";
			}
			output << '\n';
			std::size_t rows = 0;
			for (const auto &points : classes)
				rows = std::max(rows, points.size());
			for (std::size_t row = 0; row < rows; ++row)
			{
				for (std::size_t sigma = 0; sigma < classes.size(); ++sigma)
				{
					if (sigma > 0)
						output << '\t';
					if (row < classes[sigma].size())
					{
						const JFMMonteCarloScatterPoint &point = *classes[sigma][row];
						output << point.x << '\t' << point.y << '\t' << point.deltaChiSquared;
					}
					else
					{
						output << "\t\t";
					}
				}
				output << '\n';
			}
		}
		return static_cast<bool>(output);
	}

	bool MonteCarloScatterPanel::SavePlotImage(const PlotState &plot, std::optional<Path> outputPath) const
	{
		m_LastSavePlotError.clear();
		if (m_Store == nullptr)
		{
			m_LastSavePlotError = "workspace unavailable";
			return false;
		}
		const Ref<const JFMMonteCarloResult> result = m_Store->GetMonteCarloResult(plot.ref);
		if (result == nullptr || result->parameterNames.size() < 2)
		{
			m_LastSavePlotError = "MC result unavailable";
			return false;
		}
		const auto record = m_Store->FindCharacteristicRecord(plot.ref);
		const std::string name = FileToken(record ? record->info.name : "characteristic-" + std::to_string(plot.ref.characteristic));
		const int xParameter = std::clamp(plot.options.xParameter, 0, static_cast<int>(result->parameterNames.size()) - 1);
		const int yParameter = std::clamp(plot.options.yParameter, 0, static_cast<int>(result->parameterNames.size()) - 1);
		const std::string pair = FileToken(result->parameterNames[xParameter]) + "-vs-" + FileToken(result->parameterNames[yParameter]);
		if (!outputPath)
		{
			outputPath = SaveFileDialog(PngFilter, (name + "__" + pair + ".png").c_str(), OutputDirectory(plot.ref));
			if (!outputPath)
				return false;
			outputPath = EnsureExtension(*outputPath, ".png");
		}
        try {
            if (!plot.document->view.viewport) {
                auto statistics = CalculateJFMMonteCarloScatterStatistics(*result, xParameter, yParameter);
                if (!statistics) throw std::runtime_error("Too few accepted samples");
                auto bounds = PopulateJFMMonteCarloPlot(*plot.document, *statistics, plot.options,
                    JFMParameterLabel(result->parameterNames[xParameter], record ? &record->info : nullptr),
                    JFMParameterLabel(result->parameterNames[yParameter], record ? &record->info : nullptr));
                if (plot.options.hasAxisLimits)
                    bounds = {plot.options.xMinimum,plot.options.xMaximum,plot.options.yMinimum,plot.options.yMaximum};
                plot.document->view.viewport = bounds;
            }
            auto exported = ExportJFMPlot(plot.document->Snapshot(), outputPath->Utf8(), "png", 300);
            if (!exported) { m_LastSavePlotError = exported.Error().userMessage; return false; }
        } catch (const std::exception &e) { m_LastSavePlotError = e.what(); return false; }
		return true;
	}

	std::string MonteCarloScatterPanel::LastSavePlotError() const
	{
		return m_LastSavePlotError;
	}

	bool MonteCarloScatterPanel::SaveAllPlotImages(const Path &directory)
	{
		int saved = 0;
		int total = 0;
		for (const PlotGroup &group : m_Groups)
			for (const PlotState &plot : group.plots)
			{
				const Ref<const JFMMonteCarloResult> result = m_Store != nullptr ? m_Store->GetMonteCarloResult(plot.ref) : nullptr;
				if (result == nullptr)
					continue;
				const auto record = m_Store->FindCharacteristicRecord(plot.ref);
				const std::string name = FileToken(record ? record->info.name : "characteristic-" + std::to_string(plot.ref.characteristic));
				const int xParameter = std::clamp(plot.options.xParameter, 0, static_cast<int>(result->parameterNames.size()) - 1);
				const int yParameter = std::clamp(plot.options.yParameter, 0, static_cast<int>(result->parameterNames.size()) - 1);
				const std::string pair = FileToken(result->parameterNames[xParameter]) + "-vs-" + FileToken(result->parameterNames[yParameter]);
				++total;
				saved += SavePlotImage(plot, directory.Join(name + "__" + pair + ".png")) ? 1 : 0;
			}
		SetStatus("MC plots queued", saved, total);
		return saved == total && total > 0;
	}

	void MonteCarloScatterPanel::RenderAddPlotControls(ProjectHandle project)
	{
		const JFMProject snapshot = m_Store->GetProjectSnapshot(project);
		if (m_AddPlotCharacteristic == InvalidCharacteristicId)
		{
			const std::vector<CharacteristicId> selected = m_Store->GetSelectedCharacteristicIds();
			for (CharacteristicId id : selected)
				if (m_Store->GetMonteCarloResult({project, id}) != nullptr)
				{
					m_AddPlotCharacteristic = id;
					break;
				}
			if (m_AddPlotCharacteristic == InvalidCharacteristicId)
				for (const JFMCharacteristicInfo &info : snapshot.characteristics)
					if (m_Store->GetMonteCarloResult({project, info.id}) != nullptr)
					{
						m_AddPlotCharacteristic = info.id;
						break;
					}
		}

		const auto current = std::find_if(snapshot.characteristics.begin(), snapshot.characteristics.end(), [this](const JFMCharacteristicInfo &info) {
			return info.id == m_AddPlotCharacteristic;
		});
		ImGui::SetNextItemWidth(220.0f);
		if (ImGui::BeginCombo("##add_mc_characteristic", current != snapshot.characteristics.end() ? current->name.c_str() : "Characteristic"))
		{
			for (const JFMCharacteristicInfo &info : snapshot.characteristics)
			{
				if (m_Store->GetMonteCarloResult({project, info.id}) == nullptr)
					continue;
				if (ImGui::Selectable(info.name.c_str(), info.id == m_AddPlotCharacteristic))
				{
					m_AddPlotCharacteristic = info.id;
					m_AddPlotPair = 0;
				}
			}
			ImGui::EndCombo();
		}

		const Ref<const JFMMonteCarloResult> result = m_Store->GetMonteCarloResult({project, m_AddPlotCharacteristic});
		std::vector<JFMMonteCarloParameterPair> pairs;
		if (result != nullptr)
		{
			const JFMFitMonteCarloSettings settings = m_Settings != nullptr ? m_Settings->GetSnapshot().fitMonteCarlo : JFMFitMonteCarloSettings{};
			pairs = DefaultPairsForResult(settings, *result);
			if (pairs.empty())
				pairs = AllPairsForResult(*result);
		}
		m_AddPlotPair = std::clamp(m_AddPlotPair, 0, std::max(0, static_cast<int>(pairs.size()) - 1));
		std::string pairLabel = "Pair";
		if (!pairs.empty())
			pairLabel = pairs[static_cast<std::size_t>(m_AddPlotPair)].x + " vs " + pairs[static_cast<std::size_t>(m_AddPlotPair)].y;
		ImGui::SameLine();
		ImGui::SetNextItemWidth(150.0f);
		if (ImGui::BeginCombo("##add_mc_pair", pairLabel.c_str()))
		{
			for (int index = 0; index < static_cast<int>(pairs.size()); ++index)
			{
				const std::string label = pairs[static_cast<std::size_t>(index)].x + " vs " + pairs[static_cast<std::size_t>(index)].y;
				if (ImGui::Selectable(label.c_str(), index == m_AddPlotPair))
					m_AddPlotPair = index;
			}
			ImGui::EndCombo();
		}
		ImGui::SameLine();
		if (ImGui::Button("Add plot") && result != nullptr && !pairs.empty())
		{
			const JFMMonteCarloParameterPair &pair = pairs[static_cast<std::size_t>(m_AddPlotPair)];
			const std::optional<int> x = ParameterIndex(*result, pair.x);
			const std::optional<int> y = ParameterIndex(*result, pair.y);
			if (x && y)
				AddPlot({project, m_AddPlotCharacteristic}, *x, *y, -1, 0);
		}
	}

	void MonteCarloScatterPanel::RenderDockspace()
	{
		ImVec2 available = ImGui::GetContentRegionAvail();
		available.y = std::max(420.0f, available.y);
		m_DockspaceId = ImGui::GetID("##mc_scatter_dockspace");
		if (m_RebuildDockLayout)
		{
			ImGui::DockBuilderRemoveNode(m_DockspaceId);
			ImGui::DockBuilderAddNode(m_DockspaceId, ImGuiDockNodeFlags_DockSpace);
			ImGui::DockBuilderSetNodeSize(m_DockspaceId, available);
			ImGuiID left = m_DockspaceId;
			ImGuiID right = 0;
			ImGui::DockBuilderSplitNode(left, ImGuiDir_Right, 0.5f, &right, &left);
			m_LeftDockId = left;
			m_RightDockId = right;
			ImGui::DockBuilderFinish(m_DockspaceId);
			m_RebuildDockLayout = false;
		}
		if (m_LeftDockId == 0)
			m_LeftDockId = m_DockspaceId;
		if (m_RightDockId == 0)
			m_RightDockId = m_DockspaceId;
		ImGui::DockSpace(m_DockspaceId, available, ImGuiDockNodeFlags_None);
	}

	void MonteCarloScatterPanel::SetStatus(std::string action, int saved, int total)
	{
		m_Status = std::move(action) + ": " + std::to_string(saved) + "/" + std::to_string(total);
	}

	void MonteCarloScatterPanel::RenderPlotWindow(PlotState &plot)
	{
		const Ref<const JFMMonteCarloResult> result = m_Store != nullptr ? m_Store->GetMonteCarloResult(plot.ref) : nullptr;
        if(!result) {
            if(plot.document->project.children(plot.document->layer).empty())return;
            const auto title=(plot.title.empty()?std::string("MC scatter"):plot.title)+"###mc_scatter_plot_"+std::to_string(plot.document->project.id());
            m_Windows.Render(title,plot.open,ImGuiWindowFlags_HorizontalScrollbar,[&] {
                ImGui::TextDisabled("Saved plot. Run Monte Carlo to update samples.");
                JFMPlotExportControls(*plot.document);RenderStoredPlotDocument(*plot.document);
            });
            return;
        }
		if (!plot.axesInitialized)
			InitializeAxes(plot, *result);
        plot.title=PlotWindowTitle(plot,*result);
		const std::string title = plot.title + "###mc_scatter_plot_" + std::to_string(plot.document->project.id());
		if (plot.needsDock && m_DockspaceId != 0)
		{
			const ImGuiID target = plot.dockSlot == 1 ? m_RightDockId : m_LeftDockId;
			ImGui::SetNextWindowDockID(target != 0 ? target : m_DockspaceId, ImGuiCond_Always);
			plot.needsDock = false;
			plot.needsInitialPlacement = false;
		}
		else if (plot.needsInitialPlacement)
		{
			const ImGuiViewport *viewport = ImGui::GetMainViewport();
			const float width = std::max(560.0f, viewport->WorkSize.x * 0.48f);
			const float height = std::max(360.0f, viewport->WorkSize.y * 0.42f);
			const int column = plot.initialPlacement % 2;
			const int row = plot.initialPlacement / 2;
			ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + column * (width + 12.0f), viewport->WorkPos.y + row * 38.0f), ImGuiCond_Once);
			ImGui::SetNextWindowSize(ImVec2(width, height), ImGuiCond_Once);
			plot.needsInitialPlacement = false;
		}
        m_Windows.Render(title, plot.open, ImGuiWindowFlags_HorizontalScrollbar, [&] {

		if (ImGui::Button("Save"))
		{
			const Path defaultPath = OutputDirectory(plot.ref);
			const Path defaultFile = defaultPath.Join(PlotDataFileName(plot, *result, false));
			const std::optional<Path> path = SaveFileDialog(TsvFilter, defaultFile.filename().Utf8().c_str(), defaultPath);
			SetStatus("Plot data saved", path && ExportPlotToFile(plot, false, EnsureExtension(*path, ".tsv")) ? 1 : 0, 1);
		}
		ImGui::SameLine();
		if (ImGui::Button("Save Plot"))
		{
			const bool saved = SavePlotImage(plot);
			SetStatus("Plot image queued", saved ? 1 : 0, 1);
			if (!saved && !LastSavePlotError().empty())
				m_Status += " - " + LastSavePlotError();
		}
		ImGui::SameLine();
		if (ImGui::Button("Remove"))
		{
			plot.open = false;
			plot.remove = true;
		}
		const float height = std::max(360.0f, ImGui::GetContentRegionAvail().y - 8.0f);
		const auto record = m_Store->FindCharacteristicRecord(plot.ref);
        (void)RenderJFMCovariancePlot(*result, plot.options, "plot", height, *plot.document, record ? &record->info : nullptr);
		});
	}

    void MonteCarloScatterPanel::OpenRunDocuments(JFMCharacteristicRef ref) {
        const auto result=m_Store->GetMonteCarloResult(ref);
        const auto record=m_Store->FindCharacteristicRecord(ref);
        if(!result || !record || !record->info.monteCarlo)return;
        const auto& mc=*record->info.monteCarlo;
        if(const auto run=m_Store->FindAnalysisRun(ref.project,mc.sampleStorageId)) {OpenRunDocuments(ref.project,*run);return;}
        OpenRunDocuments(ref,mc.sampleStorageId.empty()?"legacy-"+std::to_string(ref.characteristic):mc.sampleStorageId,record->info,result);
    }
    void MonteCarloScatterPanel::OpenRunDocuments(ProjectHandle project,const JFMRunRecord& run) {
        if(!run.input)return;
        auto info=run.input->characteristic.info;info.monteCarlo=run.summary;
        auto result=run.result;
        if(!result && run.summary.sampleStorageId==run.id) {
            const auto record=m_Store->FindCharacteristicRecord({project,info.id});
            if(record && record->info.monteCarlo && record->info.monteCarlo->sampleStorageId==run.id)
                result=m_Store->GetMonteCarloResult({project,info.id});
        }
        OpenRunDocuments({project,info.id},run.id,info,std::move(result),run.chunk.artifact,run.chunk.contentHash,run.input->output==JFMCampaignOutput::SummaryOnly);
    }
    void MonteCarloScatterPanel::OpenRunDocuments(JFMCharacteristicRef ref,const std::string& runId,
        const JFMCharacteristicInfo& info,Ref<const JFMMonteCarloResult> result,const Path& artifact,const std::string& contentHash,bool summaryOnly) {
        if(!info.monteCarlo || runId.empty())return;
        const auto& mc=*info.monteCarlo;
        RunView run;run.project=ref.project;run.storageId=mc.sampleStorageId;
        run.runId=runId;
        run.sampleFile=!artifact.Empty()?artifact.Utf8():mc.outputPath.Empty()?std::string{}:(mc.outputPath/Path("samples.h5")).Utf8();
        run.contentHash=contentHash;run.summaryOnly=summaryOnly;run.acceptedCount=mc.acceptedCount;
        run.characteristic=ref.characteristic;run.name=info.name;run.modelId=mc.modelId;
        run.temperatureK=info.temperatureK;run.columns=info.columns;run.sampleCount=result?int(result->samples.size()):mc.sampleCount;run.result=std::move(result);
        for(int kind=0;kind<3;++kind) {
            const std::string kindName=kind==0?"Curves":kind==1?"Scatter":"Summary";
            const auto separator=run.runId.rfind('-');
            const auto shortRun=separator==std::string::npos?run.runId:run.runId.substr(separator+1);
            auto panel=CreateRef<MonteCarloScatterPanel>(m_Store,m_Settings,m_EventBus,kindName+" / Run "+shortRun+" / "+run.name,true);
            panel->m_RunView=run;panel->m_RunView->kind=kind;panel->m_RunView->document=CreateRef<JFMPlotDocument>();
            auto state=panel->GetState();state.longName=kindName+" / "+run.runId+" / "+run.name;
            state.dockId=GetState().dockId;state.width=1000;state.height=700;panel->ApplyState(state);
            Application::Get().GetEditorLayer().RegisterWindow(panel);
        }
    }
    void MonteCarloScatterPanel::LoadRunView(const Path& artifact) {
        auto& view=*m_RunView;view.loadAttempted=true;
        JFMRunRecord saved;saved.id=view.runId;
        saved.chunk={view.runId,0,static_cast<std::uint64_t>(view.sampleCount),Path(view.sampleFile),true,{},view.contentHash};
        const auto manifest=m_Store->FindAnalysisRun(view.project,view.runId);
        if(artifact.Empty()) {
            const auto record=m_Store->FindCharacteristicRecord({view.project,view.characteristic});
            if(record && record->info.monteCarlo && record->info.monteCarlo->sampleStorageId==view.runId)
                if(auto result=m_Store->GetMonteCarloResult({view.project,view.characteristic})) {view.result=std::move(result);view.error.clear();return;}
        }
        const auto file=!artifact.Empty()?artifact:!view.sampleFile.empty()?Path(view.sampleFile):Path{};
        auto loaded=ReadJFMCampaignSamples(manifest?*manifest:saved,manifest && manifest->result && artifact.Empty()?Path{}:file);
        if(loaded) {view.result=*loaded;view.error.clear();if(manifest)view.contentHash=manifest->chunk.contentHash;}
        else view.error=loaded.Error().userMessage;
    }
    void MonteCarloScatterPanel::RenderRunView() {
        auto& run=*m_RunView;
        if(run.kind!=2 && !run.summaryOnly && !run.result && !run.loadAttempted)LoadRunView();
        ImGui::Text("Run: %s | %s | %d samples",run.runId.c_str(),run.modelId.c_str(),run.sampleCount);
        if(ImGui::Button("Undock"))Request({WindowAction::Float,GetId()});
        ImGui::SameLine();if(ImGui::Button("Dock as tab"))Request({WindowAction::Dock,GetId(),{},{},WindowWorkspace::MainDockId});
        ImGui::SameLine();if(ImGui::Button("Duplicate view"))Request({WindowAction::Duplicate,GetId()});
        if(run.kind==2) {
            ImGui::Text("Finite accepted samples: %d / %d",run.acceptedCount,run.sampleCount);
            ImGui::TextUnformatted("Interval calibration: unknown");return;
        }
        if(run.summaryOnly) {ImGui::TextUnformatted("Summary-only Run: samples were not retained.");return;}
        if(!run.result) {
            ImGui::TextWrapped("Samples unavailable for this Run. %s",run.error.c_str());
            if(ImGui::Button("Locate samples..."))if(auto path=OpenFileDialog({"MC samples","h5"})) {
                LoadRunView(*path);
                if(run.result)run.sampleFile=path->Utf8();
            }
            (void)RenderStoredPlotDocument(*run.document);return;
        }
        JFMCharacteristicInfo info;info.id=run.characteristic;info.name=run.name;info.temperatureK=run.temperatureK;
        info.columns=run.columns;
        info.monteCarlo=JFMMonteCarloState{};info.monteCarlo->modelId=run.modelId;
        if(run.kind==0) {
            JFMPlotExportControls(*run.document);
            namespace w=sst::ui::widgets;
            if(ImGui::BeginTable("##curve-options",3,ImGuiTableFlags_SizingStretchSame)) {
                ImGui::TableNextColumn();w::Checkbox("Ideal",&run.curves.showIdeal);
                ImGui::TableNextColumn();w::Checkbox("Noisy",&run.curves.showNoisy);
                ImGui::TableNextColumn();w::Checkbox("Fitted",&run.curves.showFitted);
                ImGui::TableNextColumn();w::Checkbox("Show rejected (dimmed)",&run.curves.showRejected);
                ImGui::TableNextColumn();w::Checkbox("Semi-log",&run.curves.semiLog);
                ImGui::TableNextColumn();w::Checkbox("Single iteration",&run.curves.singleIteration);
                ImGui::EndTable();
            }
            if(run.curves.singleIteration)w::Int("Iteration",&run.curves.iteration,1,0,std::max(0,run.sampleCount-1));
            PopulateJFMMonteCarloCurves(*run.document,run.result,info,run.curves,m_RunCurveCache);
            (void)RenderStoredPlotDocument(*run.document);
        } else (void)RenderJFMCovariancePlot(*run.result,run.scatter,"run-scatter",std::max(160.f,ImGui::GetContentRegionAvail().y),*run.document,&info);
    }
    void MonteCarloScatterPanel::RenderContent() {
        if(!m_Store) {ImGui::TextDisabled("Workspace unavailable");return;}
        if(m_RunView) {RenderRunView();return;}
        const auto ids=m_Store->GetSelectedCharacteristicIds();
        const auto project=m_Store->GetActiveProjectHandle();
        const bool available=std::any_of(ids.begin(),ids.end(),[&](auto id){return bool(m_Store->GetMonteCarloResult({project,id}));});
        ImGui::BeginDisabled(!available);
        if(ImGui::Button("Open result documents")) {
            for(const auto id:ids)OpenRunDocuments({project,id});
        }
        ImGui::EndDisabled();
        if(!available && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Select a characteristic with a completed MC result.");
        RenderScatterContent();
    }

    void MonteCarloScatterPanel::RenderScatterContent()
	{
        m_Windows.BeginFrame();
		if (m_Store == nullptr)
		{
			ImGui::TextDisabled("Workspace unavailable");
			return;
		}

		const ProjectHandle project = m_Store->GetActiveProjectHandle();
		if (ImGui::BeginChild("##mc_scatter_controls", ImVec2(0.0f, ImGui::GetFrameHeightWithSpacing() * 1.8f), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar))
		{
			if (ImGui::Button("Add group"))
				AddGroup();
			ImGui::SameLine();
			if (ImGui::Button("Plot all MC"))
			{
				m_Groups.clear();
				m_ActiveGroup = 0;
				m_LeftDockId = 0;
				m_RightDockId = 0;
				m_RebuildDockLayout = true;
				int placement = 0;
				const JFMProject snapshot = m_Store->GetProjectSnapshot(project);
				for (const JFMCharacteristicInfo &info : snapshot.characteristics)
					if (m_Store->GetMonteCarloResult({project, info.id}) != nullptr)
						AddDefaultPlotsForCharacteristic(project, info, placement);
				if (m_Groups.empty())
					AddGroup();
			}
			ImGui::SameLine();
			if (ImGui::Button("Clear all plots"))
			{
				for (PlotGroup &group : m_Groups)
					group.plots.clear();
				m_ActivePlot = 0;
			}
			ImGui::SameLine();
			RenderAddPlotControls(project);

			auto exportAll = [this](bool uncertaintyOnly) {
			int saved = 0;
			int total = 0;
			for (const PlotGroup &group : m_Groups)
				for (const PlotState &plot : group.plots)
				{
					++total;
					saved += ExportPlot(plot, uncertaintyOnly) ? 1 : 0;
				}
			SetStatus(uncertaintyOnly ? "Uncertainty saved" : "MC data saved", saved, total);
			};
			ImGui::SameLine();
			if (ImGui::Button("Save all MC data"))
				if (std::vector<Path> paths = PickFoldersDialog(false, OutputDirectory({project, InvalidCharacteristicId})); !paths.empty())
				{
					const JFMProject snapshot = m_Store->GetProjectSnapshot(project);
					int saved = 0;
					int total = 0;
					const JFMFitMonteCarloSettings settings = m_Settings != nullptr ? m_Settings->GetSnapshot().fitMonteCarlo : JFMFitMonteCarloSettings{};
					for (const JFMCharacteristicInfo &info : snapshot.characteristics)
					{
						const Ref<const JFMMonteCarloResult> result = m_Store->GetMonteCarloResult({project, info.id});
						if (result == nullptr)
							continue;
						std::vector<JFMMonteCarloParameterPair> pairs = DefaultPairsForResult(settings, *result);
						if (pairs.empty())
							pairs = AllPairsForResult(*result);
						for (const JFMMonteCarloParameterPair &pair : pairs)
						{
							const std::optional<int> x = ParameterIndex(*result, pair.x);
							const std::optional<int> y = ParameterIndex(*result, pair.y);
							if (!x || !y)
								continue;
							PlotState plot;
							plot.ref = {project, info.id};
							plot.options.xParameter = *x;
							plot.options.yParameter = *y;
							plot.axesInitialized = true;
							++total;
							saved += ExportPlot(plot, false, paths.front()) ? 1 : 0;
						}
					}
					SetStatus("MC data saved", saved, total);
				}
			ImGui::SameLine();
			if (ImGui::Button("Save all MC plots"))
				if (std::vector<Path> paths = PickFoldersDialog(false, OutputDirectory({project, InvalidCharacteristicId})); !paths.empty())
				{
					std::vector<PlotGroup> previousGroups = m_Groups;
					std::size_t previousActiveGroup = m_ActiveGroup;
					const JFMProject snapshot = m_Store->GetProjectSnapshot(project);
					m_Groups.clear();
					int placement = 0;
					for (const JFMCharacteristicInfo &info : snapshot.characteristics)
						if (m_Store->GetMonteCarloResult({project, info.id}) != nullptr)
							AddDefaultPlotsForCharacteristic(project, info, placement);
					(void)SaveAllPlotImages(paths.front());
					m_Groups = std::move(previousGroups);
					m_ActiveGroup = std::min(previousActiveGroup, m_Groups.empty() ? 0 : m_Groups.size() - 1);
				}
			ImGui::SameLine();
			if (ImGui::Button("Save uncertainty"))
				exportAll(true);
			ImGui::SameLine();
			if (ImGui::Button("Clear simulations"))
			{
				const JFMProject snapshot = m_Store->GetProjectSnapshot(project);
				std::vector<CharacteristicId> ids;
				for (const JFMCharacteristicInfo &info : snapshot.characteristics)
					if (info.monteCarlo)
						ids.push_back(info.id);
				(void)m_Store->ClearMonteCarloResults(project, ids);
				for (PlotGroup &group : m_Groups)
					group.plots.clear();
			}
			if (!m_Status.empty())
			{
				ImGui::SameLine();
				ImGui::TextUnformatted(m_Status.c_str());
			}
		}
		ImGui::EndChild();

		if (ImGui::BeginChild("##mc_scatter_plot_list", ImVec2(0.0f, 150.0f), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)
			&& ImGui::BeginTable("##mc_scatter_list", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Resizable))
		{
			ImGui::TableSetupColumn("Group");
			ImGui::TableSetupColumn("Plot");
			ImGui::TableSetupColumn("Actions", ImGuiTableColumnFlags_WidthFixed, 140.0f);
			ImGui::TableHeadersRow();
			for (PlotGroup &group : m_Groups)
			{
				for (PlotState &plot : group.plots)
				{
					const Ref<const JFMMonteCarloResult> result = m_Store->GetMonteCarloResult(plot.ref);
					ImGui::TableNextRow();
					ImGui::TableSetColumnIndex(0);
					ImGui::TextUnformatted(group.title.c_str());
					ImGui::TableSetColumnIndex(1);
					ImGui::TextUnformatted(result != nullptr ? PlotWindowTitle(plot, *result).c_str() : "Monte Carlo result pending");
					ImGui::TableSetColumnIndex(2);
					ImGui::PushID(static_cast<int>(plot.id));
					if (ImGui::SmallButton(plot.open ? "Hide" : "Show"))
						plot.open = !plot.open;
					ImGui::SameLine();
					if (ImGui::SmallButton("x"))
					{
						plot.open = false;
						plot.remove = true;
					}
					ImGui::PopID();
				}
			}
			ImGui::EndTable();
		}
		ImGui::EndChild();
		RenderDockspace();


		for (PlotGroup &group : m_Groups)
			for (PlotState &plot : group.plots)
				if (plot.open)
					RenderPlotWindow(plot);
		for (PlotGroup &group : m_Groups)
			group.plots.erase(std::remove_if(group.plots.begin(), group.plots.end(), [](const PlotState &plot) {
				return plot.remove;
			}), group.plots.end());
        m_Windows.EndFrame();
	}
} // namespace SST::Prototypes::JFM
