#include "Domain/ISStarts.hpp"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <set>

namespace SST::Prototypes::CapLab {
std::vector<RcPair> FindRcPairs(const ccui::CircuitDocument &d) {
    const auto groups = ccui::connectedNodes(d);
    auto node = [&](int n) {
        const auto it = std::find(d.nodes.begin(), d.nodes.end(), n);
        return it == d.nodes.end() ? -1 : groups[static_cast<std::size_t>(it - d.nodes.begin())];
    };
    auto ends = [&](const ccui::Element &e) { auto a = node(e.nodes[0]), b = node(e.nodes[1]); return std::make_pair(std::min(a, b), std::max(a, b)); };
    std::vector<RcPair> pairs;
    std::set<std::size_t> used;
    for (std::size_t c = 0; c < d.elements.size(); ++c) {
        const auto kind = d.elements[c].kind;
        if (kind != ccui::Kind::C && kind != ccui::Kind::CPE) continue;
        for (std::size_t r = 0; r < d.elements.size(); ++r)
            if (d.elements[r].kind == ccui::Kind::R && !used.contains(r) && ends(d.elements[r]) == ends(d.elements[c]) && ends(d.elements[c]).first != ends(d.elements[c]).second) {
                pairs.push_back({r, c, kind == ccui::Kind::CPE}); used.insert(r); break;
            }
    }
    return pairs;
}

std::vector<std::vector<double>> DerivedStarts(const ccui::CircuitDocument &d, std::span<const AnalysisFitParameter> specs, const DrtResult &drt, std::size_t maxStarts) {
    std::vector<std::vector<double>> out;
    const auto pairs = FindRcPairs(d);
    if (drt.status != DrtStatus::Ok || drt.peaks.empty() || pairs.empty() || !maxStarts) return out;
    auto spec = [&](std::size_t element, const char *field) -> int {
        for (std::size_t i = 0; i < specs.size(); ++i) if (specs[i].element == d.elements[element].name && specs[i].field == field) return static_cast<int>(i);
        return -1;
    };
    auto current = [&](std::size_t element, const char *field) {
        const int i = spec(element, field);
        if (i >= 0) return specs[static_cast<std::size_t>(i)].start;
        return std::string_view(field) == "value" ? d.elements[element].value : d.elements[element].secondary;
    };
    // Peaks: when there are more peaks than pairs keep the largest-R ones, in ascending tau.
    std::vector<DrtPeak> peaks = drt.peaks;
    if (peaks.size() > pairs.size()) {
        std::sort(peaks.begin(), peaks.end(), [](const auto &a, const auto &b) { return a.R_Ohm > b.R_Ohm; });
        peaks.resize(pairs.size());
        std::sort(peaks.begin(), peaks.end(), [](const auto &a, const auto &b) { return a.tau_s < b.tau_s; });
    }
    std::vector<double> tauNow;
    for (const auto &p : pairs) {
        const double r = current(p.resistor, "value"), v = current(p.capacitive, "value"), n = p.cpe ? current(p.capacitive, "secondary") : 1.;
        tauNow.push_back(p.cpe ? std::pow(std::max(r * v, 1e-300), 1. / std::max(n, 1e-3)) : r * v);
    }
    std::vector<std::size_t> byTau(pairs.size()), circuit(pairs.size());
    std::iota(byTau.begin(), byTau.end(), std::size_t{0}); circuit = byTau;
    std::sort(byTau.begin(), byTau.end(), [&](auto a, auto b) { return tauNow[a] < tauNow[b]; });
    std::vector<std::vector<std::size_t>> orders{byTau, {byTau.rbegin(), byTau.rend()}, circuit, {circuit.rbegin(), circuit.rend()}};
    // Peaks ascending are matched to the first peaks.size() pairs of each ordering (descending for the reversed orderings).
    std::set<std::vector<std::size_t>> seen;
    const int rinfSpec = [&] {
        std::set<std::size_t> paired; for (const auto &p : pairs) paired.insert(p.resistor);
        std::vector<std::size_t> loose;
        for (std::size_t e = 0; e < d.elements.size(); ++e) if (d.elements[e].kind == ccui::Kind::R && !paired.contains(e)) loose.push_back(e);
        return loose.size() == 1 ? spec(loose[0], "value") : -1;
    }();
    int inductorSpec = -1;
    for (std::size_t e = 0; e < d.elements.size() && inductorSpec < 0; ++e) if (d.elements[e].kind == ccui::Kind::L) inductorSpec = spec(e, "value");
    for (std::size_t variant = 0; variant < orders.size() && out.size() < maxStarts; ++variant) {
        const auto &order = orders[variant];
        std::vector<std::size_t> assigned(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(peaks.size()));
        std::vector<std::size_t> key = assigned;
        if (!seen.insert(key).second) continue;
        std::vector<double> values(specs.size());
        for (std::size_t i = 0; i < specs.size(); ++i) values[i] = specs[i].start;
        auto put = [&](int i, double v) {
            if (i < 0 || !std::isfinite(v) || !(v > 0)) return;
            const auto &s = specs[static_cast<std::size_t>(i)];
            if (s.free) values[static_cast<std::size_t>(i)] = std::clamp(v, s.min, s.max);
        };
        // Peaks ascending in tau go to the assigned pairs in the listed order (the reversed variants thus invert the pairing).
        for (std::size_t k = 0; k < assigned.size(); ++k) {
            const auto &pair = pairs[assigned[k]];
            const auto &peak = peaks[k];
            put(spec(pair.resistor, "value"), peak.R_Ohm);
            const double n = pair.cpe ? current(pair.capacitive, "secondary") : 1.;
            put(spec(pair.capacitive, "value"), pair.cpe ? std::pow(peak.tau_s, n) / peak.R_Ohm : peak.tau_s / peak.R_Ohm);
        }
        put(rinfSpec, drt.Rinf_Ohm);
        put(inductorSpec, drt.inductance_H);
        out.push_back(std::move(values));
    }
    return out;
}
}
