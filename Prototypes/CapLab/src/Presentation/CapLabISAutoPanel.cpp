#include "Presentation/CapLabPrototypePanel.hpp"
#include "Presentation/CapLabISPlot.hpp"
#include "Domain/CapLabAnalysis.hpp"
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <algorithm>
#include <chrono>
#include <future>
#include <cmath>

namespace SST::Prototypes::CapLab {
namespace {
using namespace sst::ui::plot;
struct AutoLine {
    std::string id;
    std::vector<double> x, y;
    SeriesKind kind = SeriesKind::Line;
    Color color{0, 0, 0, -1};
    Marker marker = Marker::None;
};
// Lightweight live plot of the IS automation results: the same PlotLab ImPlot renderer as the IS tabs, refitted every frame.
void DrawAutoPlot(const char *id, const char *xLabel, const char *yLabel, bool logX, bool logY, const std::vector<AutoLine> &lines,
    const std::vector<double> &yReferences, PlotViewState &view, float height) {
    PlotSpec spec;
    spec.x.label = xLabel; spec.y.label = yLabel;
    spec.x.scale = logX ? AxisScale::Log10 : AxisScale::Linear;
    spec.y.scale = logY ? AxisScale::Log10 : AxisScale::Linear;
    spec.y.referenceLines = yReferences;
    spec.autoFit = AutoFit::Always;
    std::vector<SeriesEntryView> series;
    for (const auto &l : lines) {
        SeriesEntryView entry;
        entry.id = l.id + "###" + l.id;
        entry.data = {l.x.data(), l.y.data(), l.x.size()};
        entry.kind = l.kind;
        entry.style.color = l.color;
        entry.style.marker = l.marker;
        entry.style.markerAuto = l.marker == Marker::None;
        series.push_back(std::move(entry));
    }
    RenderISPlot(id, spec, series.data(), series.size(), view, {ImGui::GetContentRegionAvail().x, height});
}
}

void CapLabPrototypePanel::RenderISAuto(const AnalysisMeasurementData &m) {
    auto &ui = isAuto;
    auto &isDefaults = state->Document().project.panelDefaults.is;   // analysis values, saved per project
    const auto project = state->workspace.active;
    const auto revision = state->Document().revision;
    if (ui.measurement != circuitMeasurement || ui.project != project || ui.revision != revision) {
        ui.measurement = circuitMeasurement; ui.project = project; ui.revision = revision;
        ui.error.clear(); ui.full = {}; ui.key.clear(); ui.data = {};
        try {
            ui.data = AnalysisMeasurement(state->Document().project, m.metadata.id);   // m has no columns (metadata-only lookup)
            ui.full = ISSpectrumFromMeasurement(ui.data);
            const auto [lo, hi] = std::minmax_element(ui.full.frequency_Hz.begin(), ui.full.frequency_Hz.end());
            ui.lgLow = static_cast<float>(std::log10(*lo)); ui.lgHigh = static_cast<float>(std::log10(*hi));
        } catch (const std::exception &e) { ui.error = e.what(); }
    }
    ImGui::Spacing(); ImGui::SeparatorText("Data validity (Lin-KK)");
    if (!ui.error.empty()) { ImGui::TextWrapped("IS spectrum unavailable: %s", ui.error.c_str()); return; }
    const auto [lo, hi] = std::minmax_element(ui.full.frequency_Hz.begin(), ui.full.frequency_Hz.end());
    const float dataLow = static_cast<float>(std::log10(*lo)), dataHigh = static_cast<float>(std::log10(*hi));
    sst::ui::widgets::SliderFloat("Lin-KK low frequency [log10 Hz]", &ui.lgLow, dataLow, dataHigh, "%.2f");
    sst::ui::widgets::SliderFloat("Lin-KK high frequency [log10 Hz]", &ui.lgHigh, dataLow, dataHigh, "%.2f");
    sst::ui::widgets::SliderFloat("Pass band, residual RMS [%]", &isDefaults.bandPercent, .1f, 10.f, "%.2f");
    sst::ui::widgets::SliderFloat("mu threshold c (paper 0.85, provisional)", &isDefaults.muThreshold, .5f, .99f, "%.2f");
    sst::ui::widgets::Checkbox("Series inductance L", &isDefaults.inductance);
    sst::ui::widgets::Checkbox("Series capacitance C", &isDefaults.capacitance);
    const std::string key = std::to_string(ui.lgLow) + "|" + std::to_string(ui.lgHigh) + "|" + std::to_string(isDefaults.bandPercent) + "|" +
        std::to_string(isDefaults.muThreshold) + "|" + std::to_string(isDefaults.inductance) + std::to_string(isDefaults.capacitance) + "|" + std::to_string(ui.measurement) + "|" + std::to_string(ui.revision);
    if (key != ui.key) {
        ui.key = key;
        ui.range = ISSpectrumInRange(ui.full, std::pow(10., ui.lgLow) * (1 - 1e-6), std::pow(10., ui.lgHigh) * (1 + 1e-6));  // float slider endpoints
        LinKKOptions options;
        options.muThreshold = isDefaults.muThreshold; options.passBand = isDefaults.bandPercent / 100.;
        options.fitInductance = isDefaults.inductance; options.fitCapacitance = isDefaults.capacitance;
        ui.kk = LinKK(ui.range.frequency_Hz, ui.range.z, options);
    }
    const auto &kk = ui.kk;
    if (kk.status != LinKKStatus::Ok) { ImGui::TextWrapped("Lin-KK: %s", kk.verdict.empty() ? "invalid input" : kk.verdict.c_str()); return; }
    const ImVec4 colour = kk.pass ? ImVec4(.25f, .75f, .35f, 1) : ImVec4(.9f, .3f, .2f, 1);
    ImGui::TextColored(colour, "%s: %s", kk.pass ? "PASS" : "FAIL", kk.verdict.c_str());
    ImGui::Text("M = %d RC elements, mu = %.3f, %zu points, dof = %d", kk.M, kk.mu, ui.range.size(), kk.degreesOfFreedom);
    ImGui::Text("Residual RMS %.3f %%, max %.3f %%; noise estimate (relative sigma) %.3f %%", 100 * kk.rmsResidual, 100 * kk.maxResidual, 100 * kk.sigmaRelative);
    ImGui::TextWrapped("The noise estimate gives sigma_i = sigma_rel * |Z_i| for the fit chi-squared%s.", kk.pass ? "" : " (not trusted: the data failed the test)");
    std::vector<AutoLine> lines(2);
    lines[0].id = "Re residual"; lines[1].id = "Im residual";
    lines[0].color = {.12f, .45f, .78f, 1}; lines[1].color = {.85f, .25f, .12f, 1};
    for (std::size_t i = 0; i < ui.range.size(); ++i) {
        for (auto &l : lines) l.x.push_back(ui.range.frequency_Hz[i]);
        lines[0].y.push_back(100 * kk.residualRe[i]); lines[1].y.push_back(100 * kk.residualIm[i]);
    }
    for (auto &l : lines) { l.kind = SeriesKind::LineScatter; l.marker = Marker::Circle; }
    ImGui::PushID("KK plot");
    DrawAutoPlot("##KKResiduals", "Frequency [Hz]", "(Z - Z_KK) / |Z| [%]", true, false, lines, {-isDefaults.bandPercent, 0., isDefaults.bandPercent}, ui.kkView, 220.f);
        ImGui::PopID();
    ImGui::Spacing(); ImGui::SeparatorText("Distribution of relaxation times (DRT)");
    sst::ui::widgets::Combo("DRT data", &isDefaults.drtData, "Re and Im (combined)\0Real part only\0");
    sst::ui::widgets::Combo("DRT penalty", &isDefaults.drtOrder, "1st derivative of gamma\0002nd derivative of gamma\0");
    sst::ui::widgets::Checkbox("Automatic regularisation (GCV)", &isDefaults.drtAuto);
    ImGui::BeginDisabled(isDefaults.drtAuto);
    sst::ui::widgets::SliderFloat("Regularisation log10(lambda)", &isDefaults.drtLogLambda, -9.f, 1.f, "%.2f");
    ImGui::EndDisabled();
    const std::string drtKey = key + "|" + std::to_string(isDefaults.drtData) + std::to_string(isDefaults.drtOrder) + std::to_string(isDefaults.drtAuto) + "|" + std::to_string(isDefaults.drtLogLambda);
    if (drtKey != ui.drtKey) {
        ui.drtKey = drtKey;
        DrtOptions options;
        options.data = isDefaults.drtData ? DrtData::Real : DrtData::Combined;
        options.derivativeOrder = isDefaults.drtOrder + 1;
        options.lambda = isDefaults.drtAuto ? 0. : std::pow(10., isDefaults.drtLogLambda);
        ui.drt = ComputeDrt(ui.range.frequency_Hz, ui.range.z, options);
    }
    const auto &drt = ui.drt;
    if (drt.status != DrtStatus::Ok) { ImGui::TextWrapped("DRT: %s", drt.message.empty() ? "invalid input" : drt.message.c_str()); return; }
    ImGui::Text("lambda = %.3g (%s), residual RMS %.3f %%, R_inf = %s, %zu time constant(s)", drt.lambda, drt.lambdaAuto ? "GCV" : "manual",
        100 * drt.rmsResidual, Engineering(drt.Rinf_Ohm, "\u03a9").c_str(), drt.peaks.size());
    for (const auto &p : drt.peaks)
        ImGui::Text("  tau = %s, R = %s, f = %s%s", Engineering(p.tau_s, "s").c_str(), Engineering(p.R_Ohm, "\u03a9").c_str(),
            Engineering(p.frequency_Hz, "Hz").c_str(), p.atGridEdge ? "  (at the edge of the tau grid)" : "");
    std::vector<AutoLine> gamma(2);
    gamma[0].id = "gamma(tau)"; gamma[0].color = {.12f, .45f, .78f, 1};
    gamma[1].id = "peaks"; gamma[1].kind = SeriesKind::Scatter; gamma[1].marker = Marker::Diamond; gamma[1].color = {.85f, .25f, .12f, 1};
    gamma[0].x = drt.tau_s; gamma[0].y = drt.gamma_Ohm;
    for (const auto &p : drt.peaks) { gamma[1].x.push_back(p.tau_s); gamma[1].y.push_back(p.gamma_Ohm); }
    if (gamma[1].x.empty()) gamma.pop_back();
    ImGui::PushID("DRT plot");
    DrawAutoPlot("##DRT", "tau [s]", "gamma [\u03a9]", true, false, gamma, {}, ui.drtView, 220.f);
    ImGui::PopID();
    RenderISShortlist(ui.data);
}

void CapLabPrototypePanel::RenderISShortlist(const AnalysisMeasurementData &m) {
    auto &ui = isAuto;
    auto &isDefaults = state->Document().project.panelDefaults.is;   // analysis values, saved per project
    ImGui::Spacing(); ImGui::SeparatorText("Circuit shortlist (Lin-KK frequency range)");
    sst::ui::widgets::SliderInt("Maximum number of arcs", &isDefaults.shortlistArcs, 1, 3);
    sst::ui::widgets::Combo("Series inductor L", &isDefaults.shortlistInductor, "Automatic (inductive high-frequency tail)\0Never\0Always\0");
    const bool kkSigma = isDefaults.useKkSigma && ui.kk.status == LinKKStatus::Ok && ui.kk.pass && !ui.full.z.empty();
    const std::string key = ui.drtKey + "|" + std::to_string(isDefaults.shortlistArcs) + std::to_string(isDefaults.shortlistInductor) + std::to_string(kkSigma);
    const bool running = ui.shortlistTask.valid();
    if (running && ui.shortlistTask.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        try { ui.shortlist = ui.shortlistTask.get(); } catch (const std::exception &e) { ui.shortlist.clear(); ui.shortlistError = e.what(); }
        ui.shortlistMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ui.shortlistStart).count();
    }
    if (key != ui.shortlistKey) {   // inputs changed: results no longer describe them
        if (ui.shortlistTask.valid() && ui.shortlistCancel) *ui.shortlistCancel = true;
        if (!ui.shortlist.empty() || !ui.shortlistError.empty()) { ui.shortlist.clear(); ui.shortlistError.clear(); }
    }
    if (ui.shortlistTask.valid()) {
        ImGui::Text("Fitting candidate circuits in the background... %.1f s", std::chrono::duration<double>(std::chrono::steady_clock::now() - ui.shortlistStart).count());
        ImGui::SameLine();
        if (ImGui::SmallButton("Cancel") && ui.shortlistCancel) *ui.shortlistCancel = true;
    } else if (ImGui::Button("Fit circuit shortlist")) {
        ui.shortlistKey = key; ui.shortlistError.clear(); ui.shortlist.clear();
        ISShortlistOptions o;
        o.maxArcs = isDefaults.shortlistArcs; o.inductor = isDefaults.shortlistInductor == 0 ? -1 : isDefaults.shortlistInductor == 1 ? 0 : 1;
        o.frequencyMin_Hz = std::pow(10., ui.lgLow) * (1 - 1e-6); o.frequencyMax_Hz = std::pow(10., ui.lgHigh) * (1 + 1e-6);
        if (kkSigma) o.sigma_Ohm = ui.kk.SigmaOhm(ui.full.z);   // estimated noise, never "known"
        ui.shortlistCancel = std::make_shared<std::atomic_bool>(false);
        ui.shortlistStart = std::chrono::steady_clock::now();
        // Background worker (candidates in parallel inside); the measurement is copied, the panel keeps drawing.
        ui.shortlistTask = std::async(std::launch::async, [measurement = m, o, cancel = ui.shortlistCancel] {
            JobContext context({}, {}, {}, {}, [cancel] { return cancel->load(); });
            return RunISShortlist(measurement, o, context);
        });
    }
    ImGui::TextWrapped(kkSigma ? "Ranking: AICc with the Lin-KK noise level as relative weights, noise scale estimated (counted as a parameter)."
                               : "Ranking: AICc with |Z| weighting, noise scale estimated (counted as a parameter). Enable Lin-KK weights below for KK-based weights.");
    ImGui::TextWrapped("Only converged, identifiable fits with a unique minimum are ranked. Delta AICc < 2 = tie: the data do not prefer one circuit. A good fit is not proof of a mechanism.");
    if (!ui.shortlistError.empty()) { ImGui::TextWrapped("Shortlist failed: %s", ui.shortlistError.c_str()); return; }
    if (ui.shortlist.empty()) return;
    ImGui::Text("%zu candidates in %.0f ms", ui.shortlist.size(), ui.shortlistMs);
    if (ImGui::BeginTable("##ISShortlist", 8, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
        for (const char *h : {"#", "Circuit", "k", "Score", "dAICc", "Weight", "Status", ""}) ImGui::TableSetupColumn(h);
        ImGui::TableHeadersRow();
        int rank = 0;
        for (std::size_t i = 0; i < ui.shortlist.size(); ++i) {
            const auto &e = ui.shortlist[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); if (e.eligible) ImGui::Text("%d", ++rank); else ImGui::TextUnformatted("-");
            ImGui::TableNextColumn(); ImGui::TextUnformatted(e.topology.c_str());
            ImGui::TableNextColumn(); ImGui::Text("%zu", e.freeParameters);
            ImGui::TableNextColumn(); if (e.error.empty()) ImGui::Text("%.4g", e.score); else ImGui::TextUnformatted("-");
            ImGui::TableNextColumn(); if (e.eligible) ImGui::Text("%.2f%s", e.deltaAicc, e.tie ? " (tie)" : ""); else ImGui::TextUnformatted("-");
            ImGui::TableNextColumn(); if (e.eligible) ImGui::Text("%.2f", e.weight); else ImGui::TextUnformatted("-");
            ImGui::TableNextColumn();
            std::string status = !e.error.empty() ? "error: " + e.error : e.eligible ? e.stop : "not ranked (" + e.stop + ")";
            ImGui::TextUnformatted(status.c_str());
            if (!e.flags.empty() && ImGui::IsItemHovered()) {
                std::string tip; for (const auto &f : e.flags) tip += f + "\n";
                ImGui::SetTooltip("%s", tip.c_str());
            }
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(e.fitted.schematic.elements.empty() || state->activeJob != 0);
            if (ImGui::SmallButton("Use")) {
                CircuitEdit request; request.name = "Shortlist " + e.topology; request.schematic = e.fitted.schematic; request.sample_id = m.metadata.sample_id;
                ui.pendingCircuit = std::move(request);
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
}
}
