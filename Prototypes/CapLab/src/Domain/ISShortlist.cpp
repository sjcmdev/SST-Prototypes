#include "Domain/ISShortlist.hpp"
#include "Domain/ISSpectrum.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <execution>
#include <numeric>
#include <limits>
#include <numbers>
#include <atomic>
#include <set>
#include <variant>

namespace SST::Prototypes::CapLab {
std::vector<std::string> ISShortlistTopologies(int maxArcs, bool inductor) {
    std::vector<std::string> out;
    for (int arcs = 1; arcs <= std::clamp(maxArcs, 1, 3); ++arcs)
        for (int cpes = 0; cpes <= arcs; ++cpes) {   // arcs are interchangeable: only the number of CPE arcs differs
            std::string t = inductor ? "L0-R0" : "R0";
            for (int a = 1; a <= arcs; ++a) t += "-p(R" + std::to_string(a) + "," + (a <= cpes ? "CPE" : "C") + std::to_string(a) + ")";
            out.push_back(std::move(t));
        }
    return out;
}

double ISAicc(double score, std::size_t residuals, std::size_t parameters, bool knownNoise) {
    const double k = double(parameters) + (knownNoise ? 0. : 1.), m = double(residuals);
    if (!std::isfinite(score) || score < 0 || (!knownNoise && score == 0) || !(m > k + 1)) return std::numeric_limits<double>::infinity();
    return (knownNoise ? score : m * std::log(score / m)) + 2 * k + 2 * k * (k + 1) / (m - k - 1);
}

void RankISShortlist(std::vector<ISShortlistEntry> &entries, bool knownNoise) {
    double best = std::numeric_limits<double>::infinity();
    for (auto &e : entries) {
        e.aicc = e.eligible ? ISAicc(e.score, e.residuals, e.freeParameters, knownNoise) : std::numeric_limits<double>::infinity();
        if (!std::isfinite(e.aicc)) e.eligible = false;
        else best = std::min(best, e.aicc);
    }
    double sum = 0;
    std::size_t near = 0;
    for (auto &e : entries) {
        e.deltaAicc = e.eligible ? e.aicc - best : std::numeric_limits<double>::quiet_NaN();
        e.weight = e.eligible ? std::exp(-.5 * e.deltaAicc) : 0.;
        sum += e.weight;
        near += e.eligible && e.deltaAicc < 2;
    }
    for (auto &e : entries) { if (sum > 0) e.weight /= sum; e.tie = near > 1 && e.eligible && e.deltaAicc < 2; }
    std::stable_sort(entries.begin(), entries.end(), [](const ISShortlistEntry &a, const ISShortlistEntry &b) {
        if (a.eligible != b.eligible) return a.eligible;
        if (a.eligible) return a.aicc < b.aicc;
        if (a.error.empty() != b.error.empty()) return a.error.empty();
        return a.score < b.score;
    });
}

std::vector<ISShortlistEntry> RunISShortlist(const AnalysisMeasurementData &measurement, const ISShortlistOptions &o, JobContext &context) {
    const auto spectrum = ISSpectrumFromMeasurement(measurement);
    std::vector<std::size_t> inRange;
    for (std::size_t i = 0; i < spectrum.size(); ++i)
        if (spectrum.frequency_Hz[i] >= o.frequencyMin_Hz && spectrum.frequency_Hz[i] <= o.frequencyMax_Hz) inRange.push_back(i);
    if (inRange.size() < 4) throw std::runtime_error("The shortlist needs at least 4 frequencies in the fit range");
    const auto [lowIt, highIt] = std::minmax_element(inRange.begin(), inRange.end(),
        [&](std::size_t a, std::size_t b) { return spectrum.frequency_Hz[a] < spectrum.frequency_Hz[b]; });
    const double fLow = spectrum.frequency_Hz[*lowIt], fHigh = spectrum.frequency_Hz[*highIt];
    const auto zHigh = spectrum.z[*highIt], zLow = spectrum.z[*lowIt];
    double zMax = 0;
    for (const auto i : inRange) zMax = std::max(zMax, std::abs(spectrum.z[i]));
    const bool inductive = o.inductor == 1 || (o.inductor < 0 && zHigh.imag() > 0);
    // Start values from the data only (DRT starts are added by FitIS's multistart): series R from the high-frequency real
    // part, arc resistances share the low-frequency real part, time constants spread log-evenly over the measured band.
    const double rSeries = std::max(zHigh.real(), 1e-6 * zMax), arcTotal = std::max(zLow.real() - rSeries, 1e-3 * zMax);
    const double tauFast = 1 / (2 * std::numbers::pi * fHigh), tauSlow = 1 / (2 * std::numbers::pi * fLow);
    const double cpeStartN = .9;
    // ponytail: bounds are wide generic decades around |Z|; refine per material if fits hit them often.
    auto bounds = [&](ccui::Kind kind, const std::string &field) -> std::pair<double, double> {
        if (field == "secondary") return {.3, 1.};
        if (kind == ccui::Kind::R) return {1e-6 * zMax, 1e3 * zMax};
        if (kind == ccui::Kind::L) return {1e-15, 1e-2};
        return {1e-18, 1e2};   // C [F], CPE Q [F s^(n-1)]
    };
    const bool knownNoise = o.sigmaAbsolute && !o.sigma_Ohm.empty();
    const auto topologies = ISShortlistTopologies(o.maxArcs, inductive);
    std::vector<ISShortlistEntry> entries(topologies.size());
    std::atomic_bool cancelled{false};
    auto fitOne = [&](std::size_t index) {
        auto &e = entries[index];
        const auto &topology = topologies[index];
        e.topology = topology;
        if (cancelled || context.IsCancellationRequested()) { cancelled = true; return; }
        const auto t0 = std::chrono::steady_clock::now();
        try {
            CircuitRecord c;
            c.id = 1; c.sample_id = measurement.metadata.sample_id; c.name = "Shortlist " + topology;
            const auto document = ccui::importString(topology);
            c.schematic = CircuitSchematicFromDocument(document);
            for (const char *key : {"id", "sample_id", "name", "schematic"}) c.include(key);
            int arcs = 0;
            for (const auto &el : c.schematic.elements) arcs += el.name[0] == 'R' && el.name != "R0";
            std::vector<AnalysisFitParameter> specs;
            for (std::size_t i = 0; i < c.schematic.elements.size(); ++i) {
                auto &el = c.schematic.elements[i];
                const auto kind = document.elements[i].kind;
                const int arc = el.name == "R0" || el.name == "L0" ? 0 : std::atoi(el.name.c_str() + (kind == ccui::Kind::CPE ? 3 : 1));
                const double tau = arc > 0 ? tauFast * std::pow(tauSlow / tauFast, (arc - .5) / arcs) : 0., rArc = arcTotal / std::max(arcs, 1);
                if (el.name == "R0") el.value = rSeries;
                else if (kind == ccui::Kind::L) el.value = zHigh.imag() > 0 ? zHigh.imag() / (2 * std::numbers::pi * fHigh) : 1e-9;
                else if (kind == ccui::Kind::R) el.value = rArc;
                else if (kind == ccui::Kind::C) el.value = tau / rArc;
                else if (kind == ccui::Kind::CPE) { el.value = std::pow(tau, cpeStartN) / rArc; el.secondary = cpeStartN; }
                std::vector<std::string> fields{"value"};
                if (kind == ccui::Kind::CPE) fields.push_back("secondary");
                for (const auto &field : fields) {
                    const auto [lo, hi] = bounds(kind, field);
                    double &start = field == "value" ? el.value : el.secondary;
                    start = std::clamp(start, lo, hi);
                    AnalysisFitParameter p;
                    p.element = el.name; p.field = field; p.unit = field == "value" ? ccui::unit(kind) : "1";
                    p.min = lo; p.max = hi; p.free = true;
                    for (const char *key : {"element", "field", "unit", "min", "max", "free"}) p.include(key);
                    specs.push_back(std::move(p));
                }
            }
            AnalysisSettings s;
            s.parameters = std::move(specs); s.Z_floor_Ohm = o.floor_Ohm; s.max_iterations = 500; s.fit_method = "lm";
            s.multistart = std::clamp(o.starts, 1, 8); s.frequency_min_Hz = o.frequencyMin_Hz; s.frequency_max_Hz = o.frequencyMax_Hz;
            for (const char *key : {"parameters", "Z_floor_Ohm", "max_iterations", "fit_method", "multistart", "frequency_min_Hz", "frequency_max_Hz"}) s.include(key);
            if (!o.sigma_Ohm.empty()) { s.sigma_Ohm = o.sigma_Ohm; s.sigma_absolute = o.sigmaAbsolute; s.include("sigma_Ohm"); s.include("sigma_absolute"); }
            // Own context per worker: progress/stage callbacks of the caller are not thread-safe; cancellation is forwarded.
            JobContext local({}, {}, {}, {}, [&] { return cancelled.load() || context.IsCancellationRequested(); });
            const auto result = FitIS(measurement, c, s, local);
            const auto &r = result.record;
            e.score = r.score; e.stop = r.stop_status; e.covarianceStatus = r.covariance_status;
            e.residuals = 2 * AnalysisValues(r.frequency_Hz).size();
            for (const auto &p : r.parameters) e.freeParameters += p.free;
            std::set<std::string> codes;
            for (const auto &entry : r.diagnostics)
                if (const auto *d = std::get_if<AnalysisDiagnostic>(&entry); d && d->code.rfind("is_", 0) == 0 && codes.insert(d->code).second) e.flags.push_back(d->code);
            static const std::set<std::string> converged{"score_tolerance", "cost_tolerance", "step_tolerance", "stationary"};
            e.eligible = converged.contains(e.stop) && e.covarianceStatus == "estimated_from_jacobian" &&
                !codes.contains("is_parameters_not_identifiable") && !codes.contains("is_multistart_disagreement") && !codes.contains("is_parameter_not_determined");
            if (e.covarianceStatus != "estimated_from_jacobian") e.flags.push_back("covariance_" + e.covarianceStatus);
            if (result.circuitData.circuit) e.fitted = *result.circuitData.circuit;
        } catch (const JobCancelledException &) { cancelled = true; }   // never let an exception escape a parallel worker
        catch (const std::exception &ex) { e.error = ex.what(); }
        catch (...) { e.error = "unknown error"; }
        e.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    };
    std::vector<std::size_t> order(topologies.size());
    std::iota(order.begin(), order.end(), 0);
    // Candidates are independent fits with their own model state: one coarse parallel level, results in fixed order.
    if (o.parallel) std::for_each(std::execution::par, order.begin(), order.end(), fitOne);
    else std::for_each(order.begin(), order.end(), fitOne);
    if (cancelled) context.ThrowIfCancellationRequested();
    if (cancelled) throw JobCancelledException("IS shortlist cancelled");
    RankISShortlist(entries, knownNoise);
    return entries;
}
}
