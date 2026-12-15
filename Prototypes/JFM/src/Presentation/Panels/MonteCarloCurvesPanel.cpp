#include "Core/dspch.hpp"
#include <map>

#include "Presentation/Panels/MonteCarloCurvesPanel.hpp"
#include "Presentation/JFMFitMonteCarloWidgets.hpp"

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
                bool noisyLegend=false, fittedLegend=false;
                for (std::size_t preview=0;preview<drawCount;++preview)
                {
                    const auto sampleIndex=options.singleIteration?first:drawCount>1?preview*(sampleCount-1)/(drawCount-1):0;
                    const bool rejected = !result.samples[sampleIndex].accepted;
                    if (rejected && !options.showRejected) continue;
					if (options.showNoisy)
					{
						ImPlotSpec spec;
						spec.LineColor = ImVec4(1.0, 0.0f, 0.0f, rejected ? 0.06f : options.singleIteration ? 0.9f : 0.18f);
						if (previous) spec.LineColor.w *= 0.45f;
						spec.LineWeight = 2.0f;
						spec.Flags = noisyLegend ? ImPlotItemFlags_NoLegend : ImPlotItemFlags_None;
                        const std::string label = noisyLegend ? "Noisy " + std::to_string(sampleIndex) + "##mc_noisy_" + std::to_string(sampleIndex) : "Noisy";
                        noisyLegend = true;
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
						spec.Flags = fittedLegend ? ImPlotItemFlags_NoLegend : ImPlotItemFlags_None;
                        const std::string label = fittedLegend ? "Fitted " + std::to_string(sampleIndex) + "##mc_fit_" + std::to_string(sampleIndex) : "Fitted";
                        fittedLegend = true;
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

    void PopulateJFMMonteCarloCurves(JFMPlotDocument& doc,const Ref<const JFMMonteCarloResult>& result,
        const JFMCharacteristicInfo& info,const JFMMonteCarloCurveOptions& options,JFMMonteCarloCurveCache& cache) {
        const auto model=info.monteCarlo?info.monteCarlo->modelId:"SD-RsRsh";
        const auto temperature=info.temperatureK.value_or(300.0);
        const auto iteration=options.singleIteration?options.iteration:-1;
        if(cache.result.lock()!=result || cache.model!=model || cache.temperatureK!=temperature || cache.iteration!=iteration)
            cache={result,model,temperature,iteration};
        doc.BeginFrame();
        VisitCurves(*result,info,options,false,[&](const char* label,const std::vector<double>& x,const double* y,std::size_t n,ImPlotSpec style,bool) {
            std::vector<double> absolute;
            if(options.semiLog) {absolute.assign(y,y+n);for(auto& value:absolute)value=std::abs(value);y=absolute.data();}
            doc.SetSeries({label,{x.data(),y,n},sst::ui::plot::SeriesKind::Line,sst::ui::plot::FromImPlotStyle(style)},options.semiLog);
        },0,&cache);
        const auto units=JFMMeasurementUnits(&info);
        sst::ui::plot::PlotSpec spec;spec.x.label="Voltage";spec.x.unit=units[0];spec.y.label="Current";spec.y.unit=units[1];
        spec.legend.visible=false;
        spec.y.scale=options.semiLog?sst::ui::plot::AxisScale::Log10:sst::ui::plot::AxisScale::Linear;
        doc.EndFrame(spec);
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
            if (record->info.monteCarlo) {
                const auto& state=*record->info.monteCarlo;
                ImGui::Text("Samples: %s", state.sampleSaveStatus.c_str());
                if (!state.sampleSaveError.empty()) ImGui::TextWrapped("%s", state.sampleSaveError.c_str());
            }
            ImGui::Text("%s: %d/%d accepted", record->info.name.c_str(), static_cast<int>(accepted), static_cast<int>(result->samples.size()));
            const double convergencePercent = 100.0 * converged / result->samples.size();
            if (convergencePercent < 50.0) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.f, .65f, .2f, 1.f));
            ImGui::Text("Solver converged: %d/%d (%.1f%%)", static_cast<int>(converged), static_cast<int>(result->samples.size()), convergencePercent);
            if (convergencePercent < 50.0) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Solver convergence is separate from accepted finite samples. Below 50%%: review the stop reasons and fit method.");
			std::map<std::string, int> reasons;
            int fallback = 0, flat = 0, recovered = 0;
            for (const auto &s : result->samples) {
                ++reasons[s.stopReason]; fallback += s.fitMethod == "LM→NM"; flat += s.flatDirections;
                recovered += s.restartCount>0 && (s.stopReason=="converged" || s.stopReason=="flat_direction");
            }
            ImGui::Text("Recovery: %d/%zu (%.2f%%)",recovered,result->samples.size(),100.*recovered/std::max(std::size_t{1},result->samples.size()));
            ImGui::Text("LM fallback: %d | Flat directions: %d", fallback, flat);
            for (const auto &[reason, count] : reasons) ImGui::Text("%s: %d", reason.c_str(), count);
            if (options.singleIteration) {
                const auto &s = result->samples[std::min(static_cast<std::size_t>(std::max(0,options.iteration)),result->samples.size()-1)];
                if(s.restartCount) {
                    if(s.stopReason=="converged" || s.stopReason=="flat_direction") ImGui::Text("Recovered after %d restarts",s.restartCount);
                    else ImGui::TextUnformatted("Restart budget exhausted");
                }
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
                BeginNativeGraphScene(view);

                auto& cache=m_Caches[{ref.project,ref.characteristic}];
                const auto model=record->info.monteCarlo?record->info.monteCarlo->modelId:"SD-RsRsh";
                const auto iteration=options.singleIteration?options.iteration:-1;
                if(cache.result.lock()!=result || cache.model!=model || cache.temperatureK!=*record->info.temperatureK || cache.iteration!=iteration)
                    cache={result,model,*record->info.temperatureK,iteration};
                VisitCurves(*result,record->info,options,previous,PlotCurrent,0,&cache);
                const auto document=ExportDocument(ref.project);
                auto source=EngineGraphExportSource(document->engine,document->graph);
                source.clearView=[owner=WeakRef<int>(m_Lifetime),this] {
                    if(owner.expired())throw std::invalid_argument("MC curves window is closed");
                    (void)ClearProjectViewSettings();
                };
                const auto data=[result,info=record->info,options](std::array<double,2> size) {
                    return JFMMonteCarloCurvesSnapshot(*result,info,options,size,0);
                };
                NativeGraphContext(title.c_str(),view,std::move(source),data);
				EndNativeGraphScene(view);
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
