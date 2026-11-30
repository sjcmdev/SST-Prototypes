#include "Core/dspch.hpp"
#include <map>

#include "Presentation/Panels/MonteCarloCurvesPanel.hpp"
#include "Presentation/JFMPlotWidgets.hpp"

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

		void PlotCurrent(std::vector<sst::ui::plot::SeriesEntryView>& sources,const char *label, const std::vector<double> &voltage, const double *current, std::size_t count, ImPlotSpec spec, bool semiLog)
		{
			count = std::min(count, voltage.size());
            sources.push_back({label,{voltage.data(),current,count},sst::ui::plot::SeriesKind::Line,sst::ui::plot::FromImPlotStyle(spec)});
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
	}

	MonteCarloCurvesPanel::MonteCarloCurvesPanel(Ref<JFMWorkspaceStore> store, Ref<EventBus> eventBus, std::string title, bool visibleByDefault)
		: EditorWindow("jfm.mc-curves", std::move(title), visibleByDefault, {.duplicable = true, .kind = PanelKind::Document, .home = DockZone::Main}),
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
		if (std::none_of(m_Plots.begin(), m_Plots.end(), [ref](const auto &plot) { return plot.ref == ref; }))
			m_Plots.push_back(PlotPreview{ref});
	}

	void MonteCarloCurvesPanel::RenderContent()
	{

		if (m_Store == nullptr)
		{
			ImGui::TextDisabled("Workspace unavailable");

			return;
		}

		const ProjectHandle project = m_Store->GetActiveProjectHandle();
		if (ImGui::Button("Add selected"))
		{
			for (CharacteristicId id : m_Store->GetSelectedCharacteristicIds())
				AddPlot({project, id});
		}
		ImGui::SameLine();
		if (ImGui::Button("Clear"))
			m_Plots.clear();
        if (ImGui::BeginTable("##curve_controls", 2, ImGuiTableFlags_SizingFixedFit))
        {
            const std::pair<const char *, bool *> controls[] = {
                {"Ideal", &m_ShowIdeal}, {"Noisy", &m_ShowNoisy}, {"Fitted", &m_ShowFitted},
                {"Semi-log", &m_SemiLog}, {"Single iteration", &m_SingleIteration},
                {"Show rejected (dimmed)", &m_ShowRejected}};
            for (const auto &[label, value] : controls)
            {
                ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0);
                ImGui::TextUnformatted(label); ImGui::TableSetColumnIndex(1);
                ImGui::PushID(label); ImGui::Checkbox("##value", value); ImGui::PopID();
            }
            ImGui::EndTable();
        }

		for (auto &plotPreview : m_Plots)
		{
			const auto ref = plotPreview.ref;
			const Ref<const JFMMonteCarloResult> result = m_Store->GetMonteCarloResult(ref);
			const auto record = m_Store->FindCharacteristicRecord(ref);
			if (result == nullptr || !record || !record->info.temperatureK || result->voltage.empty() || result->samples.empty())
			{
				plotPreview = PlotPreview{ref};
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
            int fallback = 0, flat = 0;
            for (const auto &s : result->samples) { ++reasons[s.stopReason]; fallback += s.fitMethod == "LM→NM"; flat += s.flatDirections; }
            ImGui::Text("LM fallback: %d | Flat directions: %d", fallback, flat);
            for (const auto &[reason, count] : reasons) ImGui::Text("%s: %d", reason.c_str(), count);
            if (m_SingleIteration) {
                const auto &s = result->samples[std::min(static_cast<std::size_t>(std::max(0,m_Iteration)),result->samples.size()-1)];
                ImGui::Text("Method: %s | Stop: %s", s.fitMethod.c_str(), s.stopReason.c_str());
            }
            const std::size_t pointCount = result->voltage.size();
            const auto document=plotPreview.document;
            std::vector<sst::ui::plot::SeriesEntryView> sources;
			const std::size_t sampleCount = result->noiseSeed ? result->samples.size() : std::min(result->samples.size(), result->noisyCurrent.size() / pointCount);
			if (sampleCount == 0)
				continue;
			const std::size_t previewCount = std::min(sampleCount, std::size_t{256});
			if (!m_SingleIteration && previewCount < sampleCount)
				ImGui::TextDisabled("Preview: %zu / %zu evenly spaced samples. Use Single iteration to inspect any sample.", previewCount, sampleCount);
			m_Iteration = std::clamp(m_Iteration, 0, static_cast<int>(sampleCount - 1));
			if (m_SingleIteration)
			{
				ImGui::SetNextItemWidth(-1.0f);
				ImGui::TextUnformatted("Iteration"); ImGui::SameLine();
                ImGui::PushID(static_cast<int>(ref.project));
                ImGui::PushID(static_cast<int>(ref.characteristic));
                ImGui::SliderInt("##iteration", &m_Iteration, 0, static_cast<int>(sampleCount - 1));
                ImGui::PopID(); ImGui::PopID();
			}

			const std::string title = record->info.name + "###mc_curves_" + std::to_string(ref.project) + "_" + std::to_string(ref.characteristic);
			if (ImPlot::BeginPlot(title.c_str(), ImVec2(-1.0f, std::max(360.0f, ImGui::GetContentRegionAvail().y - 20.0f)), ImPlotFlags_NoTitle))
			{
				ImPlot::SetupAxes("Voltage (V)", "Current");
				if (m_SemiLog)
					ImPlot::SetupAxisScale(ImAxis_Y1, ImPlotScale_Log10);
				if (m_ShowIdeal && result->idealCurrent.size() >= pointCount)
				{
					ImPlotSpec spec;
					spec.LineColor = ImVec4(1.0f, 0.88f, 0.05f, 1.0f);
					if (previous) spec.LineColor.w *= 0.45f;
					spec.LineWeight = 2.5f;
					PlotCurrent(sources,"Ideal", result->voltage, result->idealCurrent.data(), pointCount, spec, m_SemiLog);
				}

				// Bound frame work while retaining the full ensemble for inspection and export.
				const std::size_t drawCount = m_SingleIteration ? 1 : previewCount;
				const std::string modelId = record->info.monteCarlo ? record->info.monteCarlo->modelId : "SD-RsRsh";
				const double temperatureK = *record->info.temperatureK;
				const int iteration = m_SingleIteration ? m_Iteration : -1;
				if (plotPreview.result.lock() != result || plotPreview.modelId != modelId ||
					plotPreview.temperatureK != temperatureK || plotPreview.iteration != iteration)
					{plotPreview = PlotPreview{ref, result, modelId, temperatureK, iteration};plotPreview.document=document;}
				// Cache only requested previews; single-iteration inspection reuses one slot.
				plotPreview.cache->fitted.resize(drawCount);
				plotPreview.cache->noisy.resize(drawCount);
				for (std::size_t preview = 0; preview < drawCount; ++preview)
				{
					const std::size_t sampleIndex = m_SingleIteration ? static_cast<std::size_t>(m_Iteration)
						: drawCount > 1 ? preview * (sampleCount - 1) / (drawCount - 1) : 0;
                    const bool rejected = !result->samples[sampleIndex].converged;
                    if (rejected && !m_ShowRejected) continue;
					if (m_ShowNoisy)
					{
						ImPlotSpec spec;
						spec.LineColor = ImVec4(1.0, 0.0f, 0.0f, rejected ? 0.06f : m_SingleIteration ? 0.9f : 0.18f);
						if (previous) spec.LineColor.w *= 0.45f;
						spec.LineWeight = 2.0f;
						spec.Flags = ImPlotItemFlags_NoLegend;
						const std::string label = "##mc_noisy_" + std::to_string(sampleIndex);
                        if(sampleIndex<result->noisyCurrent.size()/pointCount)
                            PlotCurrent(sources,label.c_str(),result->voltage,result->noisyCurrent.data()+sampleIndex*pointCount,pointCount,spec,m_SemiLog);
                        else {
                            auto &curve = plotPreview.cache->noisy[preview];
                            if (curve.empty()) curve = JFMMonteCarloNoisyCurve(*result,sampleIndex);
                            PlotCurrent(sources,label.c_str(),result->voltage,curve.data(),curve.size(),spec,m_SemiLog);
                        }
					}
					if (m_ShowFitted)
					{
						auto &fitted = plotPreview.cache->fitted[preview];
						if (fitted.empty()) fitted = FitCurveForSample(*result, result->samples[sampleIndex], modelId, temperatureK);
						ImPlotSpec spec;
						spec.LineColor = ImVec4(0.10f, 0.56f, 1.0f, rejected ? 0.08f : m_SingleIteration ? 1.0f : 0.28f);
						if (previous) spec.LineColor.w *= 0.45f;
						spec.LineWeight = 2.5;
						spec.Flags = ImPlotItemFlags_NoLegend;
						const std::string label = "##mc_fit_" + std::to_string(sampleIndex);
						PlotCurrent(sources,label.c_str(), result->voltage, fitted.data(), std::min(pointCount, fitted.size()), spec, m_SemiLog);
					}
				}
                CaptureJFMPlotView(*document,title.c_str());
                // Keep source arrays alive; copy only the displayed preview on an explicit transfer.
                document->makeTransferSnapshot=[sources=std::move(sources),result,cache=plotPreview.cache,semiLog=m_SemiLog](const PlotDocument& doc) {
                    auto out=std::make_shared<sst::plotlab::GraphSnapshot>();
                    out->project=doc.project.root();out->graph=doc.graph;
                    out->ranges=*doc.view.viewport;out->xTicks=doc.view.xTicks;out->yTicks=doc.view.yTicks;
                    out->spec.x.label="Voltage (V)";out->spec.y.label="Current";
                    out->spec.y.scale=semiLog?sst::ui::plot::AxisScale::Log10:sst::ui::plot::AxisScale::Linear;
                    for(const auto& entry:sources) {
                        sst::plotlab::SnapshotSeries line;line.plot=out->series.size()+1;
                        line.label=entry.id.substr(0,entry.id.find("##"));line.kind=entry.kind;line.style=entry.style;
                        for(std::size_t i=0;i<entry.data.count;++i){const double y=semiLog?std::abs(entry.data.y[i]):entry.data.y[i];
                            if(!std::isfinite(entry.data.x[i]) || !std::isfinite(y) || (semiLog && y<=0))continue;
                            line.x.push_back(entry.data.x[i]);line.y.push_back(y);}
                        out->series.push_back(std::move(line));
                    }
                    return out;
                };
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
} // namespace SST::Prototypes::JFM
