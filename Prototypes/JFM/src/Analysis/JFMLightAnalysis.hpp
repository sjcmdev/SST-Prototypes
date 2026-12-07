#pragma once
#include "Domain/JFMTypes.hpp"
#include "Analysis/JFMFitEngine.hpp"
#include <algorithm>
#include <cmath>
#include <optional>

namespace SST::Prototypes::JFM
{
    struct JFMLightMetrics
    {
        double vocV, iscA, pmaxW, vmpV, impA, ff;
    };

    // Signed Isc/Imp follow the measurement; generated power is positive.
    inline std::optional<JFMLightMetrics> AnalyzeJFMLight(const JFMCharacteristicData &data)
    {
        const auto &v = data.voltage;
        const auto &i = data.current;
        if (v.size() != i.size() || v.size() < 3) return std::nullopt;
        std::vector<std::pair<double, double>> samples;
        for (std::size_t n = 0; n < v.size(); ++n)
            if (std::isfinite(v[n]) && std::isfinite(i[n])) samples.emplace_back(v[n], i[n]);
        std::sort(samples.begin(), samples.end());
        std::optional<double> voc, isc;
        for (std::size_t n = 1; n < samples.size(); ++n)
        {
            const auto [x0, y0] = samples[n-1];
            const auto [x1, y1] = samples[n];
            if (x1 <= x0) return std::nullopt; // A loop needs an explicitly selected sweep.
            if (x0 <= 0 && x1 >= 0) isc = y0 + (y1-y0) * (-x0)/(x1-x0);
            if (y0*y1 <= 0 && y0 != y1)
            {
                const double root = x0 - y0*(x1-x0)/(y1-y0);
                if (root > 0) voc = root;
            }
        }
        if (!voc || !isc || *isc == 0 || *voc <= 0) return std::nullopt;
        const double sign = *isc > 0 ? 1.0 : -1.0;
        double pmax = 0, vmp = 0, imp = 0;
        std::size_t peak = 0;
        for (std::size_t n = 0; n < samples.size(); ++n)
        {
            const auto [x, y] = samples[n];
            const double p = sign*x*y;
            if (x >= 0 && x <= *voc && p > pmax) { pmax = p; vmp = x; imp = y; peak = n; }
        }
        if (peak > 0 && peak+1 < samples.size())
        {
            const auto power = [&](std::size_t n) { return sign*samples[n].first*samples[n].second; };
            const double x0 = samples[peak-1].first, x1 = samples[peak].first, x2 = samples[peak+1].first;
            const double d0 = (power(peak)-power(peak-1))/(x1-x0);
            const double d1 = (power(peak+1)-power(peak))/(x2-x1);
            const double a = (d1-d0)/(x2-x0);
            if (a < 0)
            {
                const double x = (x0+x1-d0/a)/2;
                if (x >= x0 && x <= x2 && x > 0 && x <= *voc)
                {
                    const double p = power(peak-1)+d0*(x-x0)+a*(x-x0)*(x-x1);
                    if (p > pmax) { pmax = p; vmp = x; imp = sign*p/x; }
                }
            }
        }
        if (pmax <= 0) return std::nullopt;
        return JFMLightMetrics{*voc, *isc, pmax, vmp, imp, pmax/(*voc*std::abs(*isc))};
    }
    inline std::optional<JFMLightMetrics> AnalyzeJFMModelLight(const JFMCharacteristicRecord &record)
    {
        if (!record.data || !AnalyzeJFMLight(*record.data) || !record.info.fit || record.info.fit->status != "completed" ||
            !record.info.temperatureK || !record.info.fit->parameters.contains("I_ph")) return std::nullopt;
        std::unordered_map<std::string, double> parameters;
        for (const auto &[key, value] : record.info.fit->parameters) parameters[key] = value.value;
        const auto [lo, hi] = std::minmax_element(record.data->voltage.begin(), record.data->voltage.end());
        JFMCharacteristicData curve;
        for (int n = 0; n <= 512; ++n)
        {
            const double v = *lo + (*hi-*lo)*n/512;
            curve.voltage.push_back(v);
            curve.current.push_back(EvaluateJFMCurrent(record.info.fit->modelId, v, *record.info.temperatureK, parameters));
        }
        return AnalyzeJFMLight(curve);
    }
}
