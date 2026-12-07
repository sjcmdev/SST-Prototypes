#include "Presentation/SunsVocPanel.hpp"
#include "Core/IO/TextFileIO.hpp"
#include "Core/Platform/NativeFileDialog.hpp"
#include <algorithm>
#include <cmath>
#include <imgui_internal.h>
#include <sst/ui/Theme/ScientificPlotPreset.hpp>
#include <sst/ui/Widgets/LabelledControls.hpp>

namespace SST::Prototypes::SunsVocLab {
	namespace plt = sst::ui::plot;
	namespace ui = sst::ui::widgets;
	namespace {
		const char *title(SunsVocPanel::View v)
		{
			switch (v) {
				case SunsVocPanel::View::Project:
					return "Project";
				case SunsVocPanel::View::Analysis:
					return "Analysis / results";
				case SunsVocPanel::View::Curves:
					return "Curves";
				case SunsVocPanel::View::Import:
					return "Import preview";
				default:
					return "Batch / summary";
			}
		}
		const char *type(SunsVocPanel::View v)
		{
			switch (v) {
				case SunsVocPanel::View::Project:
					return "sunsvoc.project";
				case SunsVocPanel::View::Analysis:
					return "sunsvoc.analysis";
				case SunsVocPanel::View::Curves:
					return "sunsvoc.curves";
				case SunsVocPanel::View::Import:
					return "sunsvoc.import";
				default:
					return "sunsvoc.batch";
			}
		}
		void value(const char *label, double v, const char *unit = "")
		{
			ImGui::TextUnformatted(label);
			ImGui::SameLine(190);
			if (std::isfinite(v))
				ImGui::Text("%.6g %s", v, unit);
			else
				ImGui::TextDisabled("Not available");
		}
		plt::SeriesEntryView series(const std::string &id, const std::vector<double> &x, const std::vector<double> &y,
		                            int color = 0)
		{
			plt::SeriesEntryView s{id.substr(0, id.find("##")) + "###" + id,
			                       {x.data(), y.data(), std::min(x.size(), y.size())}};
			s.style.color = plt::ScientificColor(color);
			return s;
		}
		// Log-scale threshold slider (labels left); returns true when the value changed.
		bool thresholdSlider(double &v, const char *tip)
		{
			float f = float(std::clamp(v, 1e-3, 10.));
			if (!ui::SliderFloat("Suns threshold", &f, 1e-3f, 10.f, "%.3f", ImGuiSliderFlags_Logarithmic, tip))
				return false;
			v = f;
			return true;
		}
	} // namespace
	SunsVocPanel::SunsVocPanel(Workflow *s, View v) : EditorWindow(type(v), title(v)), state(s), view(v) {}
	void SunsVocPanel::RenderContent()
	{
		try {
			switch (view) {
				case View::Project:
					ProjectTree();
					break;
				case View::Analysis:
					Analysis();
					break;
				case View::Curves:
					Curves();
					break;
				case View::Import:
					Import();
					break;
				case View::Batch:
					Batch();
					break;
			}
		} catch (const std::exception &e) {
			state->status = e.what();
		}
		ImGui::TextWrapped("%s", state->status.c_str());
	}
	void SunsVocPanel::ProjectTree()
	{
		ImGui::Text("%s%s", state->path.Empty() ? "Untitled" : state->path.filename().Utf8().c_str(),
		            state->dirty ? " *" : "");
		if (ImGui::IsItemHovered() && !state->path.Empty())
			ImGui::SetTooltip("%s", state->path.Utf8().c_str());
		// Select replaces the project; keep this render's samples and measurements alive.
		const auto project = state->project;
		for (auto &s : project->samples) {
			ImGui::PushID(s.id.c_str());
			bool open =
			    ImGui::TreeNodeEx(s.name.c_str(), ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth);
			if (ImGui::IsItemClicked())
				state->selectedSample = s.id;
			if (open) {
				for (auto &m : project->measurements)
					if (m.sample == s.id) {
						ImGui::PushID(m.id.c_str());
						if (ImGui::Selectable(m.name.c_str(), state->project->selected == m.id)) {
							state->Select(m.id);
							state->selectedSample = s.id;
						}
						if (ImGui::IsItemHovered())
							ImGui::SetTooltip("%s\n%zu points; %zu rejected", m.data->source.c_str(),
							                  m.data->suns.size(), m.data->rejectedRows);
						ImGui::PopID();
					}
				ImGui::TreePop();
			}
			ImGui::PopID();
		}
		if (state->project->measurements.empty())
			ImGui::TextWrapped(
			    "File > Import files or folder. Inspect the proposed curves in Import preview, then Add selected.");
		if (auto job = state->jobs->GetJob(state->active)) {
			ImGui::TextWrapped("%s", job->currentStage.c_str());
			ImGui::ProgressBar(job->totalWork > 0 ? job->completedWork / job->totalWork : 0);
			if (ImGui::Button("Cancel operation"))
				(void)state->jobs->RequestCancel(state->active);
		}
	}
	void SunsVocPanel::Analysis()
	{
		auto it = std::find_if(state->project->measurements.begin(), state->project->measurements.end(),
		                       [&](auto &m) { return m.id == state->project->selected; });
		if (it == state->project->measurements.end()) {
			ImGui::TextDisabled("Select a measurement in Project");
			return;
		}
		const Measurement m = *it;
		Inputs in = m.inputs;
		bool changed = false;
		ImGui::TextUnformatted(m.name.c_str());
		ui::Checkbox("Apply inputs to sample", &wholeSample,
		             "Edit sample metadata and all its measurements in one undo step");
		ui::Checkbox("Live analysis", &state->live,
		             "Recalculate after edits; previous curves remain visible while the job runs");
		auto log = [&](const char *label, double &v, int lo, int hi, const char *tip) {
			changed |= ui::LogValue(label, &v, lo, hi, tip);
		};
		auto drag = [&](const char *label, double &v, float speed, const char *format, const char *tip) {
			changed |= ui::Double(label, &v, speed, format, tip);
		};
		drag("Temperature", in.temperature_K, .1f, "%.2f K", "Absolute temperature in K; Ctrl+click for exact typing");
		{
			int src = int(in.isc_source);
			if (ui::Combo("Isc source", &src, "Auto (typed Jsc or file Jeq)\0Typed Isc\0Fit from file data\0Spectrum x EQE\0",
			              -1, "How Isc at the reference illumination is obtained; chosen per measurement")) {
				in.isc_source = IscSource(src);
				changed = true;
			}
			if (in.isc_source == IscSource::Auto)
				log("Jsc at 1 sun (A/cm^2)", in.jsc_A_cm2, -8, 0,
				    "A/cm^2; zero uses the median Jeq/(1-Effective_Suns)");
			if (in.isc_source == IscSource::Manual)
				log("Isc at 1 sun (A)", in.isc_A, -9, 1, "A; typed short-circuit current at the reference illumination");
			if (in.isc_source == IscSource::Fit || in.isc_source == IscSource::Spectrum)
				drag("Illumination level (AM suns)", in.suns_level, .01f, "%.3f",
				     "Reference illumination in AM suns; Isc scales linearly with it");
			if (in.isc_source == IscSource::Spectrum) {
				int sp = int(in.spectrum);
				if (ui::Combo("Spectrum", &sp, "AM1.5G (1000 W/m^2)\0AM0 (1360.4 W/m^2)\0", -1,
				              "Reference spectrum in SCAPS format, shared with SST-Physics data")) {
					in.spectrum = SpectrumKind(sp);
					changed = true;
				}
				if (ImGui::Button("Import EQE file...")) {
					auto p = OpenFileDialog({"EQE (nm, EQE)", "dat,txt,csv,tsv"});
					if (p) {
						std::string text, error;
						try {
							if (!TextFileIO::Load(*p, text, error))
								throw std::runtime_error(error);
							auto rows = parseEqe(text);
							in.eqe_nm.clear();
							in.eqe.clear();
							for (auto &[nm, q] : rows) {
								in.eqe_nm.push_back(nm);
								in.eqe.push_back(q);
							}
							in.eqe_name = p->Native().filename().string();
							eqeError.clear();
							changed = true;
						} catch (const std::exception &e) {
							eqeError = e.what();
						}
					}
				}
				ImGui::SameLine();
				if (!eqeError.empty())
					ImGui::TextWrapped("%s", eqeError.c_str());
				else if (in.eqe_nm.empty())
					ImGui::TextDisabled("No EQE loaded (two columns: wavelength [nm], EQE 0-1 or %%)");
				else
					ImGui::Text("%s: %zu points, %.0f-%.0f nm", in.eqe_name.c_str(), in.eqe_nm.size(),
					            in.eqe_nm.front(), in.eqe_nm.back());
				if (!in.eqe_nm.empty()) {
					std::vector<double> nm(in.eqe_nm), q(in.eqe);
					for (auto &v : q)
						v *= 100;
					Plot(m.id + "/eqe", {series("EQE (%)##" + m.id, nm, q)}, "Wavelength (nm)", "EQE (%)");
				}
			}
			drag("Ideality A (n)", in.ideality, .005f, "%.3f", "Typed ideality factor A; zero means missing");
			changed |= ui::Checkbox("Use typed A in the diode model", &in.use_user_ideality,
			                        "Diode fit keeps A fixed to the typed value and fits J0; fitted n is kept for comparison");
			changed |= ui::Checkbox("G = Jsc/(q W) from chosen Jsc", &in.generation_from_jsc,
			                        "Derive G at 1 sun from the chosen Jsc and absorber W instead of typing G");
		}
		log("Absorber W (cm)", in.thickness_cm, -8, 0,
		    "cm; required for recombination rates. Enter measured thickness; zero means missing");
		log("G at 1 sun (cm^-3 s^-1)", in.generation_cm3_s, 10, 25,
		    "cm^-3 s^-1; independent generation calibration. Zero means missing");
		log("Active area (cm^2)", in.area_cm2, -6, 3,
		    "cm^2; metadata for the sample; current density already normalized");
		changed |= ui::Checkbox("Automatic fit range", &in.automatic,
		                        "Two bisections in ascending Suns: upper tail, then lower endpoint");
		changed |= ui::Checkbox("All points above Suns threshold", &in.use_threshold,
		                        "Fit and pseudo J-V use every point with Suns above the threshold; replaces the bisection");
		if (in.use_threshold) {
			changed |= thresholdSlider(in.suns_threshold, "Points with Suns <= threshold are rejected");
			log("Upper range (Suns, 0 = none)", in.upper_suns, -8, 5, "Optional upper Suns bound; zero means none");
		}
		log("Maximum chi2 (V^2)", in.chi2_max_V2, -16, 0,
		    "Residual SSE/(N-2) in V^2, maximum acceptable error (owner chi2_min)");
		changed |= ui::SliderInt("Drop rightmost points", &in.trim_right, 0, 20,
		                         "Number of highest-Suns points excluded before upper bisection");
		changed |= ui::SliderInt("Minimum fit points", &in.min_points, 4, 40,
		                         "Minimum anchor size for automatic range selection");
		if (!in.automatic && !in.use_threshold) {
			log("Lower range (Suns)", in.lower_suns, -8, 5, "Lower Suns bound; can also drag the orange marker");
			log("Upper range (Suns)", in.upper_suns, -8, 5, "Upper Suns bound; can also drag the orange marker");
		}
		if (ImGui::Button("Auto")) {
			in.automatic = true;
			in.use_threshold = false;
			changed = true;
		}
		ImGui::SameLine();
		if (ImGui::Button("Recalculate"))
			state->Run({Operation::Analyze});
		if (ImGui::CollapsingHeader("Advanced material inputs")) {
			drag("Bandgap Eg", in.bandgap_eV, .005f, "%.4f eV", "Absorber bandgap in eV; zero means missing");
			drag("Barrier phi_b0", in.barrier_eV, .005f, "%.4f eV",
			     "Hole barrier energy q*phi_b0 in eV; zero means missing");
			drag("Independent Ea", in.activation_eV, .005f, "%.4f eV",
			     "Activation energy from an independent temperature series, needed to split Ri0 / Rb0");
			log("Independent Ri0 (cm^-2 s^-1)", in.ri0_cm2_s, -10, 25,
			    "cm^-2 s^-1; alternative to independent Ea; zero means missing");
			log("Nv (cm^-3)", in.nv_cm3, 8, 25, "Valence effective density of states in cm^-3");
			log("Nc (cm^-3)", in.nc_cm3, 8, 25, "Conduction effective density of states in cm^-3");
			log("Na (cm^-3)", in.na_cm3, 8, 25, "Acceptor density in cm^-3");
		}
		if (changed) {
			if (!ImGui::IsAnyItemActive())
				++gesture;
			state->ChangeInputs(m.id, in, (GetId() << 32) | gesture, wholeSample);
		}
		if (!ImGui::IsAnyItemActive())
			++gesture;
		auto found = state->results.find(m.id);
		if (found == state->results.end()) {
			ImGui::TextDisabled("Waiting for analysis");
			return;
		}
		const auto &published = found->second;
		ImGui::SeparatorText(published.revision != state->revision ? "STALE - previous result" : "Results");
		ImGui::TextWrapped("%s", published.error.c_str());
		if (!published.result)
			return;
		const auto &r = *published.result;
		value("Lower bound", r.suns[r.range.begin], "Suns");
		value("Upper bound", r.suns[r.range.end - 1], "Suns");
		value("chi2 = SSE/(N-2)", r.range.chi2_V2, "V^2");
		value("Ri0 + Rb0", r.recombination.first, "cm^-2 s^-1");
		value("Standard uncertainty", r.recombination.first_sigma, "cm^-2 s^-1");
		value("Rd0", r.recombination.second, "cm^-2 s^-1");
		value("Standard uncertainty", r.recombination.second_sigma, "cm^-2 s^-1");
		if (!r.recombinationReason.empty())
			ImGui::TextWrapped("%s", r.recombinationReason.c_str());
		else
			ImGui::TextWrapped("%s", r.recombination.status.c_str());
		value("Diode n (fitted)", r.n_fitted);
		value("Diode A used", r.diodeUsed.first);
		value("Diode J0 used", r.diodeUsed.second, "A/cm^2");
		ImGui::TextWrapped("A source: %s", r.ideality_source.empty() ? "not available" : r.ideality_source.c_str());
		value("Isc used", r.isc.isc_A, "A");
		value("Isc uncertainty", r.isc.sigma_A, "A");
		if (!r.isc.source.empty())
			ImGui::TextWrapped("Isc source: %s", r.isc.source.c_str());
		if (!r.isc.reason.empty())
			ImGui::TextWrapped("%s", r.isc.reason.c_str());
		value("G used", r.generation_used_cm3_s, "cm^-3 s^-1");
		value("Jsc used", r.jsc_A_cm2, "A/cm^2");
		value("Jsc from file Jeq", r.file_jsc_A_cm2, "A/cm^2");
		value("Jeq RMS difference", r.jeq_rms_A_cm2, "A/cm^2");
		value("Voc at 1 sun", r.voc_1sun_V, "V");
		value("Pseudo FF", r.pff);
		value("Pseudo efficiency", r.efficiency * 100, "% (100 mW/cm^2)");
		value("Pseudo Pmax", r.pmax_W_cm2, "W/cm^2");
		if (!r.pseudoReason.empty())
			ImGui::TextWrapped("%s", r.pseudoReason.c_str());
		if (ImGui::CollapsingHeader("Advanced results")) {
			value("Ri0", r.advanced.ri0_cm2_s, "cm^-2 s^-1");
			value("Rb0", r.advanced.rb0_cm2_s, "cm^-2 s^-1");
			value("S_h", r.advanced.sh_cm_s, "cm/s");
			value("tau_e", r.advanced.tau_e_s, "s");
			value("Ea", r.advanced.activation_eV, "eV");
			ImGui::TextWrapped("%s", r.advanced.reason.c_str());
		}
	}
	void SunsVocPanel::Plot(const std::string &id, std::vector<plt::SeriesEntryView> curves, const char *x,
	                        const char *y, bool logX, const Measurement *m)
	{
		auto [it, inserted] = state->plots.try_emplace(id);
		auto &saved = it->second;
		if (inserted) {
			saved.spec.x.label = x;
			saved.spec.y.label = y;
			saved.spec.x.scale = logX ? plt::AxisScale::Log10 : plt::AxisScale::Linear;
			saved.spec.autoFit = plt::AutoFit::Once;
			saved.spec.customAxes = true;
			saved.spec.legend.outside = true;
			saved.spec.legend.position = plt::LegendPosition::OutsideRight;
		}
		for (auto &s : curves) {
			auto key = plt::SeriesKey(s.id);
			auto style = saved.styles.find(key);
			if (style != saved.styles.end())
				s.style = style->second;
			if (saved.names.contains(key))
				s.id = saved.names.at(key) + "###" + key;
			if (saved.view.visibility.contains(key))
				s.visible = saved.view.visibility.at(key);
		}
		auto &editor = editors[id];
		auto preview = plt::InteractivePreview(
		    {ImGui::GetContentRegionAvail().x, std::max(180.f, ImGui::GetContentRegionAvail().y - 28)});
		if (ImPlot::BeginPlot(id.c_str(), preview.size)) {
			if (auto bounds = plt::ResolveBounds(saved.spec, curves.data(), curves.size(), saved.view))
				ImPlot::SetupAxesLimits(bounds->minX, bounds->maxX, bounds->minY, bounds->maxY,
				                        saved.view.fitted ? ImGuiCond_Once : ImGuiCond_Always);
			plt::SetupPlotEditorAxes(saved.spec, saved.view, preview.metrics, &editor);
			plt::PaintPlotEditorAxes(saved.spec, saved.view, true, preview.metrics);
			for (auto &s : curves)
				if (s.visible)
					plt::RenderSeries(s, preview.metrics, &saved.spec);
			if (m) {
				auto result = state->results.find(m->id);
				if (result != state->results.end() && result->second.result) {
					auto &range = result->second.result->range;
					const bool fromResult = m->inputs.automatic || m->inputs.use_threshold;
					double lower = fromResult ? m->data->suns[range.begin] : m->inputs.lower_suns,
					       upper = fromResult ? m->data->suns[range.end - 1] : m->inputs.upper_suns;
					plt::RangeStyle style;
					style.minimum = m->data->suns.front();
					style.maximum = m->data->suns.back();
					auto action = plt::DragRangeX("fit-range", lower, upper, rangeState, style, preview.metrics);
					if (action.started)
						++gesture;
					if (action.changed && lower < upper) {
						auto in = m->inputs;
						in.automatic = false;
						in.use_threshold = false; // dragging the markers selects a manual range
						in.lower_suns = lower;
						in.upper_suns = upper;
						state->ChangeInputs(m->id, in, (GetId() << 32) | gesture);
					}
					if (action.ended)
						++gesture;
				}
			}
			plt::PaintPlotEditorAxes(saved.spec, saved.view, false, preview.metrics);
			auto limits = ImPlot::GetPlotLimits();
			saved.view.viewport = {limits.X.Min, limits.X.Max, limits.Y.Min, limits.Y.Max};
			saved.view.fitted = true;
			ImPlot::EndPlot();
		}
		plt::RenderPlotEditor(id.c_str(), saved.spec, curves.data(), curves.size(), saved.view, editor,
		                      preview.metrics);
		if (!editor.pending.empty()) {
			auto before = saved;
			std::uint64_t plotGesture = editor.pending.front().gesture;
			for (auto &e : editor.pending) {
				if (e.kind == plt::PlotEditKind::Axis && e.axis)
					if (e.side == plt::AxisSide::Bottom)
						saved.spec.x = *e.axis;
					else
						saved.spec.y = *e.axis;
				else if (e.kind == plt::PlotEditKind::Legend)
					saved.spec.legend = e.legend;
				else if (e.kind == plt::PlotEditKind::Style || e.kind == plt::PlotEditKind::GroupStyle)
					for (auto &key : e.series)
						saved.styles[key] = e.style;
				else if (e.kind == plt::PlotEditKind::Visibility)
					for (auto &key : e.series)
						saved.view.visibility[key] = e.visible;
				else if (e.kind == plt::PlotEditKind::Rename)
					for (auto &key : e.series)
						saved.names[key] = e.text;
				else if (e.kind == plt::PlotEditKind::Rescale)
					saved.view.fitted = false;
				state->dirty = true;
			}
			state->ChangePlot({id, std::move(before), saved, plotGesture});
		}
		editor.pending.clear();
	}
	void SunsVocPanel::Curves()
	{
		auto it = std::find_if(state->project->measurements.begin(), state->project->measurements.end(),
		                       [&](auto &m) { return m.id == state->project->selected; });
		if (it == state->project->measurements.end()) {
			ImGui::TextDisabled("Select a measurement");
			return;
		}
		const Measurement m = *it;
		auto result = state->results.find(m.id);
		auto r = result == state->results.end() ? nullptr : result->second.result;
		const auto &d = *m.data;
		const auto &xs = r && r->suns.size() == d.suns.size() ? r->suns : d.suns; // analysed Suns when available
		if (r && ImGui::Button("Export curve data TSV")) {
			auto p = SaveFileDialog({"TSV", "tsv"}, "sunsvoc-curves.tsv");
			if (p) {
				::SST::Prototypes::SunsVocLab::Request request{Operation::ExportCurve, {*p}};
				request.measurement = m.id;
				state->Run(std::move(request));
			}
		}
		if (result != state->results.end() && result->second.revision != state->revision)
			ImGui::TextDisabled("STALE - previous fit retained while recomputing");
		if (ImGui::BeginTabBar("curves")) {
			if (ImGui::BeginTabItem("Voc / Suns")) {
				auto data = series("Data##" + m.id, xs, d.voltage_V);
				data.kind = plt::SeriesKind::Scatter;
				std::vector<plt::SeriesEntryView> curves{data};
				if (r) {
					curves.push_back(series("Recombination##" + m.id, xs, r->fitted_V, 1));
					curves.push_back(series("Standard diode##" + m.id, xs, r->diode_V, 2));
				}
				Plot(m.id + "/voc", std::move(curves), "Illumination (Suns)", "Voc (V)", true, &m);
				ImGui::EndTabItem();
			}
			if (!d.time_s.empty() && ImGui::BeginTabItem("Voc / t")) {
				std::vector<size_t> order(d.time_s.size());
				for (size_t i = 0; i < order.size(); ++i)
					order[i] = i;
				std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return d.time_s[a] < d.time_s[b]; });
				std::vector<double> t, v, st, sv;
				const double lower = r ? xs[r->range.begin] : 0, upper = r ? xs[r->range.end - 1] : 0;
				for (size_t i : order) {
					t.push_back(d.time_s[i]);
					v.push_back(d.voltage_V[i]);
					if (r && xs[i] >= lower && xs[i] <= upper) {
						st.push_back(d.time_s[i]);
						sv.push_back(d.voltage_V[i]);
					}
				}
				auto sel = series("Fitted points##" + m.id, st, sv, 1);
				sel.kind = plt::SeriesKind::Scatter;
				Plot(m.id + "/vt", {series("Voc##" + m.id, t, v), sel}, "Time (s)", "Voc (V)");
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Residuals")) {
				if (r)
					Plot(m.id + "/residual", {series("Residual##" + m.id, xs, r->residual_V)},
					     "Illumination (Suns)", "Data - fit (V)", true);
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Pseudo J-V")) {
				if (r)
					Plot(m.id + "/pseudo",
					     {series("Pseudo J##" + m.id, d.voltage_V, r->pseudo_A_cm2),
					      series("File Jeq##" + m.id, d.voltage_V, d.jeq_A_cm2, 1)},
					     "Voc (V)", "Current density (A/cm^2)");
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Local ideality")) {
				if (r)
					Plot(m.id + "/ideality", {series("m(V)##" + m.id, d.voltage_V, r->ideality)}, "Voc (V)",
					     "Local ideality factor m");
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Overlay")) {
				std::vector<plt::SeriesEntryView> all;
				for (auto &measurement : state->project->measurements) {
					auto si = std::find_if(state->project->samples.begin(), state->project->samples.end(),
					                       [&](auto &s) { return s.id == measurement.sample; });
					int c = int(si - state->project->samples.begin());
					auto known = state->results.find(measurement.id);
					const bool analysed = known != state->results.end() && known->second.result &&
					                      known->second.result->suns.size() == measurement.data->suns.size();
					all.push_back(series(measurement.name + "##" + measurement.id,
					                     analysed ? known->second.result->suns : measurement.data->suns,
					                     measurement.data->voltage_V, c));
				}
				Plot("project/overlay", std::move(all), "Illumination (Suns)", "Voc (V)", true);
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}
	}
	void SunsVocPanel::Import()
	{
		if (previewCount != state->preview.size()) {
			previewCount = state->preview.size();
			enabled.assign(previewCount, true);
			previewIndex = 0;
			for (auto &item : state->preview) // remembered mapping per import profile
				if (item.value && item.value->headerless) {
					auto known = state->profiles.find(profileKey(*item.value));
					if (known != state->profiles.end())
						try {
							*item.value = applyMap(*item.value, known->second);
						} catch (const std::exception &) {
						}
				}
		}
		if (state->preview.empty()) {
			ImGui::TextWrapped("File > Import files or Import folder. No measurements are added until Add selected.");
			return;
		}
		ImGui::BeginChild("files", {0, 160}, ImGuiChildFlags_Borders);
		for (size_t i = 0; i < state->preview.size(); ++i) {
			ImGui::PushID(int(i));
			bool on = enabled[i];
			if (ui::Checkbox("Add", &on, "Include this file in the project"))
				enabled[i] = on;
			ImGui::SameLine();
			auto label = ImportSourceLabel(state->preview[i].source);
			if (ImGui::Selectable(label.c_str(), previewIndex == i))
				previewIndex = i;
			ImGui::PopID();
		}
		ImGui::EndChild();
		if (ImGui::Button("Add selected")) {
			state->AcceptPreview(enabled);
			enabled.clear();
			previewCount = 0;
			return;
		}
		auto &item = state->preview[previewIndex];
		if (item.error) {
			ImGui::TextWrapped("%s", item.error->technicalDetails.c_str());
			return;
		}
		if (!item.value)
			return;
		if (item.value->headerless) {
			auto &raw = *item.value;
			auto map = raw.map;
			bool remap = false;
			if (raw.labFormat) {
				double area = std::isfinite(raw.suggestedArea_cm2) ? raw.suggestedArea_cm2 : 0;
				if (ui::Double("Area (cm^2)", &area, .001f, "%.4f", "From the file metadata (mm^2 converted); editable"))
					raw.suggestedArea_cm2 = area;
				ui::Double("Temperature (K)", &raw.suggestedT_K, .1f, "%.2f",
				           "From the file metadata; editable. Applied when the measurement is added");
				raw.applySuggestedT = true;
				ui::Text("Sample name", &raw.sampleName, 0, "Metadata 'Name'; becomes the sample when added");
				thresholdSlider(raw.threshold_suns, "Suns threshold (after the offset) for the fit points; becomes the measurement input");
				bool offChanged = ui::Checkbox("Subtract Suns offset", &raw.useSunsOffset,
				                               "Suns_true = Suns - offset; baseline = mean of the last 10% of rows (flash tail)");
				if (raw.useSunsOffset)
					offChanged |= ui::Double("Suns offset", &raw.sunsOffset, .001f, "%.4f",
					                         "Estimated from the end of the file; editable");
				if (offChanged) {
					try {
						*item.value = applyMap(raw, raw.map);
						importError.clear();
					} catch (const std::exception &e) {
						importError = e.what();
					}
				}
			} else if (std::isfinite(raw.suggestedT_K))
				ui::Checkbox(("Use T = " + std::to_string(int(raw.suggestedT_K)) + " K from the file name").c_str(),
				             &raw.applySuggestedT, "Suggestion only; applied to the measurement when added");
			ImGui::TextUnformatted("Column roles (remembered per import profile)");
			for (size_t c = 0; c < raw.columns.size(); ++c) {
				int role = int(map.roles[c]);
				std::string label = "Column " + std::to_string(c + 1) + " (first " +
				                    std::to_string(raw.columns[c].empty() ? 0. : raw.columns[c].front()) + ")";
				ImGui::PushID(int(c));
				if (ui::Combo(label.c_str(), &role, "Ignore\0Voc [V]\0Isc [A]\0Jsc [A/cm^2] (needs area)\0Suns\0Time [s]\0", -1,
				              "Meaning of this column; one column per role")) {
					for (auto &other : map.roles)
						if (role != 0 && int(other) == role)
							other = Role::Ignore;
					map.roles[c] = Role(role);
					remap = true;
				}
				ImGui::PopID();
			}
			if (std::find(map.roles.begin(), map.roles.end(), Role::Jsc) != map.roles.end())
				remap |= ui::Double("Active area (cm^2)", &map.area_cm2, .01f, "%.4f", "Needed to turn Jsc into Isc");
			if (remap) {
				try {
					*item.value = applyMap(raw, map);
					importError.clear();
				} catch (const std::exception &e) {
					importError = e.what();
				}
			}
			if (!importError.empty())
				ImGui::TextWrapped("%s", importError.c_str());
		}
		const auto &d = *item.value;
		ImGui::Text("%zu points; columns: %s / %s", d.suns.size(), d.sunsColumn.c_str(), d.voltageColumn.c_str());
		if (d.labFormat) {
			std::vector<double> selSuns, selV, timeOrdered, timeV, selT, selTV;
			for (size_t i = 0; i < d.suns.size(); ++i)
				if (d.suns[i] > d.threshold_suns) {
					selSuns.push_back(d.suns[i]);
					selV.push_back(d.voltage_V[i]);
				}
			std::vector<size_t> order(d.time_s.size());
			for (size_t i = 0; i < order.size(); ++i)
				order[i] = i;
			std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return d.time_s[a] < d.time_s[b]; });
			for (size_t i : order) {
				timeOrdered.push_back(d.time_s[i]);
				timeV.push_back(d.voltage_V[i]);
				if (d.suns[i] > d.threshold_suns) {
					selT.push_back(d.time_s[i]);
					selTV.push_back(d.voltage_V[i]);
				}
			}
			ImGui::Text("%zu of %zu points above Suns = %.3g", selSuns.size(), d.suns.size(), d.threshold_suns);
			auto half = ImVec2(0, std::max(200.f, ImGui::GetContentRegionAvail().y * .5f - 4));
			ImGui::BeginChild("preview-suns", half);
			auto all = series("All points##preview", d.suns, d.voltage_V);
			all.kind = plt::SeriesKind::Scatter;
			auto sel = series("Selected##preview", selSuns, selV, 1);
			sel.kind = plt::SeriesKind::Scatter;
			std::vector<plt::SeriesEntryView> sers{all, sel};
			if (!d.riseSuns.empty()) {
				auto rise = series("Rise branch (not used)##preview", d.riseSuns, d.riseVoltage_V);
				rise.kind = plt::SeriesKind::Scatter;
				rise.style.color = {.6f, .6f, .6f, .5f}; // greyed: not used
				sers.insert(sers.begin(), rise);
			}
			Plot("preview-suns", sers, "Illumination (Suns)", "Voc (V)", true);
			ImGui::EndChild();
			if (!timeOrdered.empty()) {
				ImGui::BeginChild("preview-time", half);
				auto allT = series("All points##previewt", timeOrdered, timeV);
				auto selTs = series("Selected##previewt", selT, selTV, 1);
				selTs.kind = plt::SeriesKind::Scatter;
				Plot("preview-time", {allT, selTs}, "Time (s)", "Voc (V)");
				ImGui::EndChild();
			}
			return;
		}
		Plot("preview", {series("Preview", d.suns, d.voltage_V)},
		     d.sunsFromIsc ? "Isc / max Isc (provisional Suns)" : "Illumination (Suns)", "Voc (V)", true);
	}
	void SunsVocPanel::Batch()
	{
		if (ImGui::Button("Analyze project"))
			state->Run({Operation::Analyze});
		ImGui::SameLine();
		if (ImGui::Button("Analyze selected sample"))
			state->Run({Operation::Analyze, {}, state->selectedSample});
		ImGui::SameLine();
		if (ImGui::Button("Export summary")) {
			auto p = SaveFileDialog({"TSV / CSV", "tsv,csv"}, "sunsvoc-summary.tsv");
			if (p)
				state->Run({Operation::Export, {*p}, {}, p->Native().extension() == ".csv"});
		}
		if (ImGui::BeginTable("summary", 13,
		                      ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollX |
		                          ImGuiTableFlags_ScrollY,
		                      {0, ImGui::GetContentRegionAvail().y - 32})) {
			for (const char *c : {"Measurement", "Sample", "n", "J0 (A/cm2)", "Ri0+Rb0 (cm-2s-1)", "Rd0 (cm-2s-1)",
			                      "pFF", "pEta (%)", "Pmax (W/cm2)", "Lower Suns", "Upper Suns", "chi2 (V2)", "Status"})
				ImGui::TableSetupColumn(c, ImGuiTableColumnFlags_WidthFixed, 130);
			ImGui::TableSetupScrollFreeze(2, 1);
			ImGui::TableHeadersRow();
			for (auto &row : state->Summary()) {
				ImGui::PushID(row.id.c_str());
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				if (row.id == state->project->selected)
					ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, ImGui::GetColorU32(ImGuiCol_Header));
				if (ImGui::Selectable(row.name.c_str(), false, ImGuiSelectableFlags_SpanAllColumns))
					state->Select(row.id);
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.sample.c_str());
				std::array<double, 10> vals;
				vals.fill(NA);
				if (row.result) {
					auto &r = *row.result;
					vals = {r.diodeUsed.first,
					        r.diodeUsed.second,
					        r.recombination.first,
					        r.recombination.second,
					        r.pff,
					        r.efficiency * 100,
					        r.pmax_W_cm2,
					        r.suns[r.range.begin],
					        r.suns[r.range.end - 1],
					        r.range.chi2_V2};
				}
				for (double v : vals) {
					ImGui::TableNextColumn();
					if (std::isfinite(v))
						ImGui::Text("%.5g", v);
					else
						ImGui::TextDisabled("--");
				}
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.status.c_str());
				ImGui::PopID();
			}
			ImGui::EndTable();
		}
	}
} // namespace SST::Prototypes::SunsVocLab
