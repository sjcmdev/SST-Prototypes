#include "Presentation/CapLabPrototypePanel.hpp"
#include "Presentation/CapLabISPlot.hpp"
#include "Domain/CapLabAnalysis.hpp"
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <algorithm>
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
    const auto project = state->workspace.active;
    const auto revision = state->Document().revision;
    if (ui.measurement != circuitMeasurement || ui.project != project || ui.revision != revision) {
        ui.measurement = circuitMeasurement; ui.project = project; ui.revision = revision;
        ui.error.clear(); ui.full = {}; ui.key.clear();
        try {
            ui.full = ISSpectrumFromMeasurement(m);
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
    sst::ui::widgets::SliderFloat("Pass band, residual RMS [%]", &ui.bandPercent, .1f, 10.f, "%.2f");
    sst::ui::widgets::SliderFloat("mu threshold c (paper 0.85, provisional)", &ui.muThreshold, .5f, .99f, "%.2f");
    sst::ui::widgets::Checkbox("Series inductance L", &ui.inductance);
    sst::ui::widgets::Checkbox("Series capacitance C", &ui.capacitance);
    const std::string key = std::to_string(ui.lgLow) + "|" + std::to_string(ui.lgHigh) + "|" + std::to_string(ui.bandPercent) + "|" +
        std::to_string(ui.muThreshold) + "|" + std::to_string(ui.inductance) + std::to_string(ui.capacitance) + "|" + std::to_string(ui.measurement) + "|" + std::to_string(ui.revision);
    if (key != ui.key) {
        ui.key = key;
        ui.range = ISSpectrumInRange(ui.full, std::pow(10., ui.lgLow) * (1 - 1e-6), std::pow(10., ui.lgHigh) * (1 + 1e-6));  // float slider endpoints
        LinKKOptions options;
        options.muThreshold = ui.muThreshold; options.passBand = ui.bandPercent / 100.;
        options.fitInductance = ui.inductance; options.fitCapacitance = ui.capacitance;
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
    DrawAutoPlot("##KKResiduals", "Frequency [Hz]", "(Z - Z_KK) / |Z| [%]", true, false, lines, {-ui.bandPercent, 0., ui.bandPercent}, ui.kkView, 220.f);
        ImGui::PopID();
    ImGui::Spacing(); ImGui::SeparatorText("Distribution of relaxation times (DRT)");
    sst::ui::widgets::Combo("DRT data", &ui.drtData, "Re and Im (combined)\0Real part only\0");
    sst::ui::widgets::Combo("DRT penalty", &ui.drtOrder, "1st derivative of gamma\0002nd derivative of gamma\0");
    sst::ui::widgets::Checkbox("Automatic regularisation (GCV)", &ui.drtAuto);
    ImGui::BeginDisabled(ui.drtAuto);
    sst::ui::widgets::SliderFloat("Regularisation log10(lambda)", &ui.drtLogLambda, -9.f, 1.f, "%.2f");
    ImGui::EndDisabled();
    const std::string drtKey = key + "|" + std::to_string(ui.drtData) + std::to_string(ui.drtOrder) + std::to_string(ui.drtAuto) + "|" + std::to_string(ui.drtLogLambda);
    if (drtKey != ui.drtKey) {
        ui.drtKey = drtKey;
        DrtOptions options;
        options.data = ui.drtData ? DrtData::Real : DrtData::Combined;
        options.derivativeOrder = ui.drtOrder + 1;
        options.lambda = ui.drtAuto ? 0. : std::pow(10., ui.drtLogLambda);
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
}
}
