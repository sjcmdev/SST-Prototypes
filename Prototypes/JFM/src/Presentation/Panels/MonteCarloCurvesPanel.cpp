#include "Core/dspch.hpp"
#include <map>

#include "Presentation/Panels/MonteCarloCurvesPanel.hpp"

#include "Analysis/JFMFitEngine.hpp"

#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <implot.h>
#include <sst/ui/Plot/ImPlotRenderer.hpp>
#include <unordered_map>

namespace SST::Prototypes::JFM
{
	namespace
	{
		std::vector<double> FitCurveForSample(
			const JFMMonteCarloResult &result,
			const JFMMonteCarloSample &sample,
			std::string_view modelId,
			double temperatureK)
		{
			std::unordered_map<std::string, double> parameters;
			const std::size_t count = std::min(result.parameterNames.size(), sample.parameters.size());
			for (std::size_t index = 0; index < count; ++index)
				parameters[result.parameterNames[index]] = sample.parameters[index];
			std::vector<double> current;
			current.reserve(result.voltage.size());
			for (double voltage : result.voltage)
				current.push_back(EvaluateJFMCurrent(modelId, voltage, temperatureK, parameters));
			return current;
		}

		void PlotCurrent(const char *label, const std::vector<double> &voltage, const double *current, std::size_t count, ImPlotSpec spec, bool semiLog)
		{
			count = std::min(count, voltage.size());
			if (!semiLog)
			{
				sst::ui::plot::RenderSeries({label, {voltage.data(), current, count}, sst::ui::plot::SeriesKind::Line, sst::ui::plot::FromImPlotStyle(spec)});
				return;
			}
			std::vector<double> x;
			std::vector<double> y;
			x.reserve(count);
			y.reserve(count);
			for (std::size_t index = 0; index < count; ++index)
			{
				const double value = std::abs(current[index]);
				if (value <= 0.0)
					continue;
				x.push_back(voltage[index]);
				y.push_back(value);
			}
			sst::ui::plot::RenderSeries({label, {x.data(), y.data(), x.size()}, sst::ui::plot::SeriesKind::Line, sst::ui::plot::FromImPlotStyle(spec)});
		}
        template<class Emit> void VisitCurves(const JFMMonteCarloResult& result, const JFMCharacteristicInfo& info,
            const JFMMonteCarloCurveOptions& options, bool previous, Emit emit, std::size_t maxSamples=0, JFMMonteCarloCurveCache* cache=nullptr) {
            const auto pointCount = result.voltage.size();
            if (!pointCount) return;
            const auto sampleCount = result.noiseSeed ? result.samples.size() : std::min(result.samples.size(), result.noisyCurrent.size()/pointCount);
            if (!sampleCount) return;
				if (options.showIdeal && result.idealCurrent.size() >= pointCount)
				{
					ImPlotSpec spec;
					spec.LineColor = ImVec4(1.0f, 0.88f, 0.05f, 1.0f);
					if (previous) spec.LineColor.w *= 0.45f;
					spec.LineWeight = 2.5f;
					emit("Ideal", result.voltage, result.idealCurrent.data(), pointCount, spec, options.semiLog);
				}

				const std::size_t first = options.singleIteration ? std::min(static_cast<std::size_t>(std::max(0,options.iteration)),sampleCount-1) : 0;
                const std::size_t drawCount=options.singleIteration?1:maxSamples?std::min(sampleCount,maxSamples):sampleCount;
                if(cache){cache->fitted.resize(drawCount);cache->noisy.resize(drawCount);}
                for (std::size_t preview=0;preview<drawCount;++preview)
                {
                    const auto sampleIndex=options.singleIteration?first:drawCount>1?preview*(sampleCount-1)/(drawCount-1):0;
                    const bool rejected = !result.samples[sampleIndex].converged;
                    if (rejected && !options.showRejected) continue;
					if (options.showNoisy)
					{
						ImPlotSpec spec;
						spec.LineColor = ImVec4(1.0, 0.0f, 0.0f, rejected ? 0.06f : options.singleIteration ? 0.9f : 0.18f);
						if (previous) spec.LineColor.w *= 0.45f;
						spec.LineWeight = 2.0f;
						spec.Flags = ImPlotItemFlags_NoLegend;
						const std::string label = "##mc_noisy_" + std::to_string(sampleIndex);
                        if(sampleIndex<result.noisyCurrent.size()/pointCount)
                            emit(label.c_str(),result.voltage,result.noisyCurrent.data()+sampleIndex*pointCount,pointCount,spec,options.semiLog);
                        else {
                            auto transient=cache?std::vector<double>{}:JFMMonteCarloNoisyCurve(result,sampleIndex);
                            auto& curve=cache?cache->noisy[preview]:transient;
                            if(curve.empty())curve=JFMMonteCarloNoisyCurve(result,sampleIndex);
                            emit(label.c_str(),result.voltage,curve.data(),curve.size(),spec,options.semiLog);
                        }
					}
					if (options.showFitted)
					{
						std::vector<double> transient;
                        auto& fitted=cache?cache->fitted[preview]:transient;
                        if(fitted.empty()) fitted=FitCurveForSample(result,result.samples[sampleIndex],info.monteCarlo?info.monteCarlo->modelId:"SD-RsRsh",info.temperatureK.value_or(300.0));
						ImPlotSpec spec;
						spec.LineColor = ImVec4(0.10f, 0.56f, 1.0f, rejected ? 0.08f : options.singleIteration ? 1.0f : 0.28f);
						if (previous) spec.LineColor.w *= 0.45f;
						spec.LineWeight = 2.5;
						spec.Flags = ImPlotItemFlags_NoLegend;
						const std::string label = "##mc_fit_" + std::to_string(sampleIndex);
						emit(label.c_str(), result.voltage, fitted.data(), std::min(pointCount, fitted.size()), spec, options.semiLog);
					}
				}
        }

	}

    std::shared_ptr<sst::plotlab::GraphSnapshot> JFMMonteCarloCurvesSnapshot(const JFMMonteCarloResult& result,
        const JFMCharacteristicInfo& info,const JFMMonteCarloCurveOptions& options,std::array<double,2> size,std::size_t maxSamples) {
        auto snapshot=std::make_shared<sst::plotlab::GraphSnapshot>();snapshot->widthMm=size[0];snapshot->heightMm=size[1];
        const bool previous=info.monteCarlo && info.monteCarlo->status=="running";
        VisitCurves(result,info,options,previous,[&](const char* label,const std::vector<double>& voltage,const double* current,std::size_t count,ImPlotSpec spec,bool semiLog) {
            AppendNativeSeries(*snapshot,{label,{voltage.data(),current,std::min(count,voltage.size())},sst::ui::plot::SeriesKind::Line,sst::ui::plot::FromImPlotStyle(spec)},semiLog);
        },maxSamples);
        return snapshot;
    }

	MonteCarloCurvesPanel::MonteCarloCurvesPanel(Ref<JFMWorkspaceStore> store, Ref<EventBus> eventBus, std::string title, bool visibleByDefault)
		: EditorWindow("jfm.mc-curves", std::move(title), visibleByDefault, {.duplicable = true,.kind=PanelKind::Document,.home=DockZone::Main}),
		  m_Store(std::move(store)),
		  m_EventBus(std::move(eventBus))
	{
		if (m_EventBus != nullptr)
		{
			AddSubscription(m_EventBus->Subscribe<MonteCarloRequested>([this](const MonteCarloRequested &event) {
				for (CharacteristicId id : event.ids)
					AddPlot({event.project, id});
			}));
			AddSubscription(m_EventBus->Subscribe<MonteCarloCompleted>([this](const MonteCarloCompleted &event) {
				AddPlot(event.ref);
			}));
		}
	}

	WindowDuplicate MonteCarloCurvesPanel::Duplicate() const
	{
		return {CreateRef<MonteCarloCurvesPanel>(m_Store, m_EventBus, GetTitle(), IsVisible()), {}};
	}

	void MonteCarloCurvesPanel::AddPlot(JFMCharacteristicRef ref)
	{
		if (ref.project == InvalidProjectHandle || ref.characteristic == InvalidCharacteristicId)
			return;
		if (std::find(m_Plots.begin(), m_Plots.end(), ref) == m_Plots.end())
			m_Plots.push_back(ref);
	}

	void MonteCarloCurvesPanel::RenderContent()
	{
		ZoneScopedN("JFM.preview");

		if (m_Store == nullptr)
		{
			ImGui::TextDisabled("Workspace unavailable");

			return;
		}

		const ProjectHandle project = m_Store->GetActiveProjectHandle();
        auto& options=m_Options[project];
        const bool previousSemiLog=options.semiLog;
		if (ImGui::Button("Add selected"))
		{
			for (CharacteristicId id : m_Store->GetSelectedCharacteristicIds())
				AddPlot({project, id});
		}
		ImGui::SameLine();
		if (ImGui::Button("Clear")) {m_Plots.clear();m_Caches.clear();}
        if (ImGui::BeginTable("##curve_controls", 2, ImGuiTableFlags_SizingFixedFit))
        {
            const std::pair<const char *, bool *> controls[] = {
                {"Ideal", &options.showIdeal}, {"Noisy", &options.showNoisy}, {"Fitted", &options.showFitted},
                {"Semi-log", &options.semiLog}, {"Single iteration", &options.singleIteration},
                {"Show rejected (dimmed)", &options.showRejected}};
            for (const auto &[label, value] : controls)
            {
                ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0);
                ImGui::TextUnformatted(label); ImGui::TableSetColumnIndex(1);
                ImGui::PushID(label); ImGui::Checkbox("##value", value); ImGui::PopID();
            }
            ImGui::EndTable();
        }
        if(options.semiLog!=previousSemiLog)for(auto& [ref,view]:m_Views)if(ref.first==project) {
            view.yScale=options.semiLog?ImPlotScale_Log10:ImPlotScale_Linear;
            view.yFlags|=ImPlotAxisFlags_AutoFit;view.restored=false;
        }

		for (JFMCharacteristicRef ref : m_Plots)
		{
            auto& options=m_Options[ref.project];
			const Ref<const JFMMonteCarloResult> result = m_Store->GetMonteCarloResult(ref);
			const auto record = m_Store->FindCharacteristicRecord(ref);
			if (result == nullptr || !record || !record->info.temperatureK || result->voltage.empty() || result->samples.empty())
			{
                ImGui::TextDisabled("Monte Carlo samples unavailable. Run Monte Carlo or open a project bundle.");
				continue;
            }
            const auto accepted = std::count_if(result->samples.begin(), result->samples.end(), [](const auto &s) { return s.converged; });
            const auto converged = std::count_if(result->samples.begin(), result->samples.end(), [](const auto &s) { return s.solverConverged; });
            const bool previous = record->info.monteCarlo && record->info.monteCarlo->status == "running";
            ImGui::TextDisabled("%s", previous ? "MC running - showing previous result" : "MC result");
            ImGui::Text("%s: %d/%d accepted, %d converged", record->info.name.c_str(), static_cast<int>(accepted), static_cast<int>(result->samples.size()), static_cast<int>(converged));
			std::map<std::string, int> reasons;
            int fallback = 0, flat = 0;
            for (const auto &s : result->samples) { ++reasons[s.stopReason]; fallback += s.fitMethod == "LM→NM"; flat += s.flatDirections; }
            ImGui::Text("LM fallback: %d | Flat directions: %d", fallback, flat);
            for (const auto &[reason, count] : reasons) ImGui::Text("%s: %d", reason.c_str(), count);
            if (options.singleIteration) {
                const auto &s = result->samples[std::min(static_cast<std::size_t>(std::max(0,options.iteration)),result->samples.size()-1)];
                ImGui::Text("Method: %s | Stop: %s", s.fitMethod.c_str(), s.stopReason.c_str());
            }
            const std::size_t pointCount = result->voltage.size();
            if (!pointCount) continue;
			const std::size_t sampleCount = result->noiseSeed ? result->samples.size() : std::min(result->samples.size(), result->noisyCurrent.size() / pointCount);
			if (sampleCount == 0)
				continue;
			options.iteration = std::clamp(options.iteration, 0, static_cast<int>(sampleCount - 1));
			if (options.singleIteration)
			{
				ImGui::SetNextItemWidth(-1.0f);
				ImGui::TextUnformatted("Iteration"); ImGui::SameLine();
                ImGui::PushID(static_cast<int>(ref.project));
                ImGui::PushID(static_cast<int>(ref.characteristic));
                ImGui::SliderInt("##iteration", &options.iteration, 0, static_cast<int>(sampleCount - 1));
                ImGui::PopID(); ImGui::PopID();
			}

			const std::string title = record->info.name + "###mc_curves_" + std::to_string(ref.project) + "_" + std::to_string(ref.characteristic) + "_" + std::to_string(m_PlotGeneration[ref.project]);
            auto& view=m_Views[{ref.project,ref.characteristic}];
            RestoreNativeGraph(title.c_str(),view);
			if (ImPlot::BeginPlot(title.c_str(), ImVec2(-1.0f, std::max(360.0f, ImGui::GetContentRegionAvail().y - 20.0f)), ImPlotFlags_NoTitle))
			{
				ImPlot::SetupAxes("Voltage (V)", "Current");
				if (options.semiLog)
					ImPlot::SetupAxisScale(ImAxis_Y1, ImPlotScale_Log10);
                ApplyNativeGraphState(view);

                auto& cache=m_Caches[{ref.project,ref.characteristic}];
                const auto model=record->info.monteCarlo?record->info.monteCarlo->modelId:"SD-RsRsh";
                const auto iteration=options.singleIteration?options.iteration:-1;
                if(cache.result.lock()!=result || cache.model!=model || cache.temperatureK!=*record->info.temperatureK || cache.iteration!=iteration)
                    cache={result,model,*record->info.temperatureK,iteration};
                VisitCurves(*result,record->info,options,previous,PlotCurrent,256,&cache);
                const auto document=ExportDocument(ref.project);
                auto source=EngineGraphExportSource(document->engine,document->graph);
                source.clearView=[owner=WeakRef<int>(m_Lifetime),this] {
                    if(owner.expired())throw std::invalid_argument("MC curves window is closed");
                    (void)ClearProjectViewSettings();
                };
                const auto data=[store=WeakRef<JFMWorkspaceStore>(m_Store),ref,options=options](std::array<double,2> size) {
                    const auto owner=store.lock();if(!owner)throw std::invalid_argument("Project is closed");
                    const auto result=owner->GetMonteCarloResult(ref);const auto record=owner->FindCharacteristicRecord(ref);
                    if(!result || !record)throw std::invalid_argument("Monte Carlo result is unavailable");
                    return JFMMonteCarloCurvesSnapshot(*result,record->info,options,size,256);
                };
                NativeGraphContext(title.c_str(),view,std::move(source),data);
				ImPlot::EndPlot();
			}
		}
		if (m_Plots.empty())
			ImGui::TextDisabled("No MC curves");
	}
    int MonteCarloCurvesPanel::WindowFlags() const
    {
        return ImGuiWindowFlags_HorizontalScrollbar;
    }
    std::any MonteCarloCurvesPanel::CaptureViewState() const {
        ViewState state{m_Options[m_Store->GetActiveProjectHandle()],{},{},ExportDocument(m_Store->GetActiveProjectHandle())->Clone()};
        for(const auto ref:m_Plots)if(ref.project==m_Store->GetActiveProjectHandle()) {
            state.characteristics.push_back(ref.characteristic);
            if(const auto found=m_Views.find({ref.project,ref.characteristic});found!=m_Views.end())state.views.emplace(ref.characteristic,found->second);
        }
        return state;
    }
    Ref<JFMPlotDocument> MonteCarloCurvesPanel::ExportDocument(ProjectHandle project) const {
        auto& document=m_ExportDocuments[project];
        if(!document)document=CreateRef<JFMPlotDocument>();return document;
    }
    bool MonteCarloCurvesPanel::ClearProjectViewSettings() {
        const auto project=m_Store->GetActiveProjectHandle();m_Options[project]={};
        std::erase_if(m_Views,[project](const auto& entry){return entry.first.first==project;});
        ++m_PlotGeneration[project];ExportDocument(project)->ClearViewSettings();return true;
    }
    bool MonteCarloCurvesPanel::RestoreViewState(const std::any& value) {
        if(!value.has_value())return true;
        const auto* state=std::any_cast<ViewState>(&value);if(!state)return false;
        const auto project=m_Store->GetActiveProjectHandle();m_Options[project]=state->options;m_ExportDocuments[project]=state->exportDocument->Clone();
        std::erase_if(m_Plots,[project](const auto ref){return ref.project==project;});
        std::erase_if(m_Views,[project](const auto& entry){return entry.first.first==project;});
        for(auto [id,view]:state->views) {view.restored=false;view.applyVisibility=false;m_Views.emplace(std::pair{project,id},std::move(view));}
        for(const auto id:state->characteristics)m_Plots.push_back({project,id});
        ++m_PlotGeneration[project];return true;
    }
    std::string MonteCarloCurvesPanel::EncodeViewState(const std::any& value) const {
        return value.has_value()?nlohmann::json(std::any_cast<const ViewState&>(value)).dump():std::string{};
    }
    std::any MonteCarloCurvesPanel::DecodeViewState(const std::string& text) const {
        if(text.empty())return {};
        auto state=nlohmann::json::parse(text).get<ViewState>();
        if(state.options.iteration<0)throw std::invalid_argument("Invalid MC iteration");
        return state;
    }
} // namespace SST::Prototypes::JFM
