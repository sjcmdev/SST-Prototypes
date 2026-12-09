#pragma once
#include "Analysis/JFMLightAnalysis.hpp"
#include <sst/math/linear_fit.hpp>
#include <charconv>
#include <map>

namespace SST::Prototypes::JFM
{
    // Light-intensity series and scan hysteresis from measured light J-V curves (measplan1 group E, owner 12-09).
    //   Voc = a + s ln(X):    s = n kT/q, so the ideality factor n = s / (kT/q) at one common temperature.
    //   |Isc| = b X^alpha:    alpha = 1 for a linear photocurrent; alpha < 1 points to bimolecular/space-charge losses.
    // X is any positive intensity variable (suns, mW/cm2, filter number in light units); slopes do not depend on its unit.
    //   HI = (Pmax_rev - Pmax_fwd) / Pmax_rev for the forward/reverse sweeps of one measurement at equal illumination;
    //   reverse = decreasing voltage (Voc -> Isc). HI > 0: reverse scan better (normal perovskite hysteresis).
    struct JFMLightSeriesPoint
    {
        CharacteristicId id = InvalidCharacteristicId;
        std::string name, direction;
        double x = 0;
        std::optional<double> temperatureK;
        JFMLightMetrics metrics{};
    };
    struct JFMSeriesLineFit
    {
        double slope = 0, intercept = 0, slopeStd = 0, rSquared = 0;
        int count = 0;
    };
    struct JFMLightSeriesResult
    {
        std::vector<JFMLightSeriesPoint> points;      // sorted by x
        std::optional<JFMSeriesLineFit> vocLnX;        // Voc vs ln X
        std::optional<JFMSeriesLineFit> lnIscLnX;      // ln|Isc| vs ln X (slope = alpha)
        std::optional<double> temperatureK;            // common T when all points agree within 1 K
        std::optional<double> ideality, idealityStd;   // only with a common temperature
        bool mixedDirections = false;                  // forward and reverse sweeps given together: no fits
    };
    struct JFMHysteresisPair
    {
        CharacteristicId forward = InvalidCharacteristicId, reverse = InvalidCharacteristicId;
        std::string name;
        double pmaxForwardW = 0, pmaxReverseW = 0, hysteresisIndex = 0;
    };

    inline std::optional<double> JFMNumericMetadata(const JFMCharacteristicInfo &info, const std::string &key)
    {
        const auto it = info.metadata.find(key);
        if (it == info.metadata.end()) return std::nullopt;
        std::string text = it->second;
        std::replace(text.begin(), text.end(), ',', '.');
        double value = 0;
        const char *begin = text.data(), *end = begin + text.size();
        while (begin < end && *begin == ' ') ++begin;
        const auto [ptr, ec] = std::from_chars(begin, end, value);
        if (ec != std::errc{} || ptr == begin || !std::isfinite(value)) return std::nullopt;
        return value;   // a trailing unit ("0.5suns") is allowed: the number is the leading part
    }

    // Metadata keys that hold a positive number in at least three light curves: candidates for the intensity variable.
    inline std::vector<std::string> JFMLightSeriesVariables(const std::vector<JFMCharacteristicRecord> &records)
    {
        std::map<std::string, int> counts;
        for (const auto &record : records)
            if (record.data && AnalyzeJFMLight(*record.data))
                for (const auto &[key, value] : record.info.metadata)
                    if (const auto x = JFMNumericMetadata(record.info, key); x && *x > 0) ++counts[key];
        std::vector<std::string> keys;
        for (const auto &[key, count] : counts) if (count >= 3) keys.push_back(key);
        return keys;
    }

    inline std::optional<JFMSeriesLineFit> FitJFMSeriesLine(const std::vector<double> &x, const std::vector<double> &y)
    {
        const auto fit = sst::math::weightedLinearFit(x, y, {}, false);
        if (fit.status != sst::math::LinearFitStatus::Success) return std::nullopt;
        double mean = 0, total = 0;
        for (double v : y) mean += v / double(y.size());
        for (double v : y) total += (v - mean) * (v - mean);
        return JFMSeriesLineFit{fit.slope, fit.intercept, std::sqrt(fit.covariance[3]),
                                total > 0 ? 1 - fit.chiSquared / total : 1., int(x.size())};
    }

    inline JFMLightSeriesResult AnalyzeJFMLightSeries(const std::vector<JFMCharacteristicRecord> &records, const std::string &variable)
    {
        JFMLightSeriesResult out;
        for (const auto &record : records)
        {
            const auto x = JFMNumericMetadata(record.info, variable);
            const auto metrics = record.data && x && *x > 0 ? AnalyzeJFMLight(*record.data) : std::nullopt;
            if (metrics) out.points.push_back({record.info.id, record.info.name, record.info.sweep.direction, *x, record.info.temperatureK, *metrics});
        }
        std::stable_sort(out.points.begin(), out.points.end(), [](const auto &a, const auto &b) { return a.x < b.x; });
        // One sweep direction per series: hysteresis shifts Voc, so a mixed set gives a meaningless n and alpha.
        out.mixedDirections = std::any_of(out.points.begin(), out.points.end(), [&](const auto &p) { return p.direction != out.points.front().direction; });
        if (out.mixedDirections) return out;
        std::vector<double> lnX, voc, lnIsc;
        for (const auto &p : out.points) { lnX.push_back(std::log(p.x)); voc.push_back(p.metrics.vocV); lnIsc.push_back(std::log(std::abs(p.metrics.iscA))); }
        out.vocLnX = FitJFMSeriesLine(lnX, voc);
        out.lnIscLnX = FitJFMSeriesLine(lnX, lnIsc);
        if (!out.points.empty() && std::all_of(out.points.begin(), out.points.end(), [](const auto &p) { return p.temperatureK.has_value(); }))
        {
            const auto [lo, hi] = std::minmax_element(out.points.begin(), out.points.end(), [](const auto &a, const auto &b) { return *a.temperatureK < *b.temperatureK; });
            if (*hi->temperatureK - *lo->temperatureK <= 1.0)
            {
                double t = 0;
                for (const auto &p : out.points) t += *p.temperatureK / double(out.points.size());
                out.temperatureK = t;
                if (out.vocLnX)
                {
                    const double vt = 8.617333262145e-5 * t;   // kT/q [V]
                    out.ideality = out.vocLnX->slope / vt;
                    out.idealityStd = out.vocLnX->slopeStd / vt;
                }
            }
        }
        return out;
    }

    // Pairs the forward (increasing V) and reverse (decreasing V) sweeps split from one source measurement:
    // same source path and record key except the sweep index, consecutive sweeps, opposite directions.
    // ponytail: separate files per scan direction are not paired; add a pairing variable when such data arrives.
    inline std::vector<JFMHysteresisPair> PairJFMHysteresis(const std::vector<JFMCharacteristicRecord> &records)
    {
        struct Sweep { const JFMCharacteristicRecord *record; int index; JFMLightMetrics metrics; };
        std::map<std::pair<std::string, std::string>, std::vector<Sweep>> groups;
        for (const auto &record : records)
        {
            const auto &key = record.info.sourceRecordKey;
            const auto cut = key.rfind(':');
            int index = 0;
            if (cut == std::string::npos || std::from_chars(key.data() + cut + 1, key.data() + key.size(), index).ec != std::errc{}) continue;
            const auto &direction = record.info.sweep.direction;
            if (direction != "increasing" && direction != "decreasing") continue;
            if (const auto metrics = record.data ? AnalyzeJFMLight(*record.data) : std::nullopt)
                groups[{record.info.sourcePath.Utf8(), key.substr(0, cut)}].push_back({&record, index, *metrics});
        }
        std::vector<JFMHysteresisPair> pairs;
        for (auto &[group, sweeps] : groups)
        {
            std::sort(sweeps.begin(), sweeps.end(), [](const Sweep &a, const Sweep &b) { return a.index < b.index; });
            for (std::size_t n = 0; n + 1 < sweeps.size(); ++n)
            {
                const auto &a = sweeps[n], &b = sweeps[n + 1];
                if (b.index != a.index + 1 || a.record->info.sweep.direction == b.record->info.sweep.direction) continue;
                const auto &forward = a.record->info.sweep.direction == "increasing" ? a : b;
                const auto &reverse = &forward == &a ? b : a;
                pairs.push_back({forward.record->info.id, reverse.record->info.id, reverse.record->info.name,
                                 forward.metrics.pmaxW, reverse.metrics.pmaxW, (reverse.metrics.pmaxW - forward.metrics.pmaxW) / reverse.metrics.pmaxW});
                ++n;   // a sweep belongs to one pair
            }
        }
        return pairs;
    }
}
