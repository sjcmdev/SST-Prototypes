#pragma once
#include "Analysis/JFMLightSeries.hpp"
#include <sst/plotlab/Engine.hpp>
#include <sst/ui/Plot/Model.hpp>
#include <algorithm>
#include <cstdio>
#include <iterator>
#include <map>
#include <string>
#include <vector>

namespace SST::Prototypes::JFM
{
    // Results first step (owner 12-09, runs/resultsui1-final.md): a raw-plot legend names each measurement by its saved
    // conditions. Parts every plotted curve shares go to the plot header; a model curve is "<measurement label> · fit".
    enum class JFMCurveRole { Raw, Prefit, Fit, Tuned };

    struct JFMCurveConditions
    {
        CharacteristicId id = InvalidCharacteristicId;
        std::string series, name, temperature, light, sweep;   // display text; empty = unknown
    };
    struct JFMCurveLabels
    {
        std::string header;               // conditions shared by every curve, in label order
        std::vector<std::string> labels;  // one per input curve, unique when the ids are
    };

    // ponytail: same intensity keys as the light-series guess in JFMOverviewPanel; hoist both next to JFMLightSeriesVariables.
    inline constexpr const char *JFMLightKeys[] = {"suns", "intensity", "irradiance", "light"};

    inline JFMCurveConditions JFMConditionsOf(const JFMCharacteristicInfo &info, std::string series)
    {
        JFMCurveConditions c{info.id, std::move(series)};
        const auto shortName = info.metadata.find("short_name");
        c.name = shortName != info.metadata.end() && !shortName->second.empty() ? shortName->second : info.name.empty() ? std::to_string(info.id) : info.name;
        char text[64];
        if (info.temperatureK) { std::snprintf(text, sizeof text, "%.5g K", *info.temperatureK); c.temperature = text; }
        for (const std::string key : JFMLightKeys)
            if (const auto value = info.metadata.find(key); value != info.metadata.end())
            {
                const auto x = JFMNumericMetadata(info, key);
                if (!x) c.light = value->second;   // e.g. "dark", "AM1.5G"
                else if (*x == 0) c.light = "dark";
                else if (key == "suns") { std::snprintf(text, sizeof text, "%g suns", *x); c.light = text; }
                else { std::snprintf(text, sizeof text, "%s %g", key.c_str(), *x); c.light = text; }
                break;
            }
        // Same convention as the hysteresis pairing: forward = increasing voltage, reverse = decreasing.
        if (info.sweep.direction == "increasing") c.sweep = "forward";
        else if (info.sweep.direction == "decreasing") c.sweep = "reverse";
        return c;
    }

    inline JFMCurveLabels LabelJFMCurves(const std::vector<JFMCurveConditions> &curves)
    {
        static constexpr std::string JFMCurveConditions::*parts[] = {&JFMCurveConditions::series, &JFMCurveConditions::temperature,
                                                                     &JFMCurveConditions::light, &JFMCurveConditions::sweep};
        const auto join = [](std::string &text, const std::string &part) { if (!part.empty()) text += (text.empty() ? "" : " · ") + part; };
        JFMCurveLabels out;
        if (curves.empty()) return out;
        bool shared[std::size(parts)]{};
        for (std::size_t p = 0; p < std::size(parts); ++p)
        {
            const auto &first = curves.front().*parts[p];
            shared[p] = std::all_of(curves.begin(), curves.end(), [&](const auto &c) { return c.*parts[p] == first; });
            if (shared[p]) join(out.header, first);
        }
        std::map<std::string, int> uses;
        for (const auto &c : curves)
        {
            auto &label = out.labels.emplace_back();
            for (std::size_t p = 0; p < std::size(parts); ++p) if (!shared[p]) join(label, c.*parts[p]);
            ++uses[label];
        }
        // Repeated runs share every condition: the name tells them apart, the id when the names repeat too.
        for (std::size_t n = 0; n < curves.size(); ++n)
            if (out.labels[n].empty() || uses[out.labels[n]] > 1) join(out.labels[n], curves[n].name);
        uses.clear();
        for (const auto &label : out.labels) ++uses[label];
        for (std::size_t n = 0; n < curves.size(); ++n)
            if (uses[out.labels[n]] > 1) out.labels[n] += " #" + std::to_string(curves[n].id);
        return out;
    }

    // Plot series id = display label + stable key. The key never depends on the label, so relabelling keeps user overrides.
    inline std::string JFMCurveSeriesId(JFMCurveRole role, std::string label, const std::string &groupKey, CharacteristicId id)
    {
        // The first "##" starts the key: a label never holds one nor ends with '#'.
        for (auto at = label.find("##"); at != std::string::npos; at = label.find("##", at)) label.erase(at, 1);
        while (!label.empty() && label.back() == '#') label.pop_back();
        static constexpr const char *suffix[] = {"", " · prefit", " · fit", " · tuned"};
        static constexpr const char *key[] = {"###curve_", "##jfm_raw_prefit_", "##jfm_raw_fit_", "##jfm_raw_tuned_"};
        const auto r = static_cast<std::size_t>(role);
        return label + suffix[r] + key[r] + groupKey + "_" + std::to_string(id);
    }

    // Measured solid; models share the measurement's colour and differ by line style.
    inline sst::ui::plot::LineStyle JFMCurveLineStyle(JFMCurveRole role)
    {
        using sst::ui::plot::LineStyle;
        static constexpr LineStyle styles[] = {LineStyle::Solid, LineStyle::Dotted, LineStyle::Dashed, LineStyle::DashDot};
        return styles[static_cast<std::size_t>(role)];
    }

    // Fits saved before 12-09 were legend-hidden in one fixed colour, and a reopened figure keeps its stored style.
    // Move those app defaults to the linked style once; the worksheet marker keeps later user choices (legend off, own colour).
    inline void LinkJFMModelStyle(sst::plotlab::Project &project, sst::plotlab::Id plot, const sst::ui::plot::SeriesStyle &style,
                                  const sst::ui::plot::Color &legacyColor)
    {
        const auto worksheet = std::get<sst::plotlab::Plot>(project.object(plot).data).worksheet;
        if (std::get<sst::plotlab::Worksheet>(project.object(worksheet).data).source.contains("jfm_model_style")) return;
        auto sheet = project.object(worksheet);
        std::get<sst::plotlab::Worksheet>(sheet.data).source["jfm_model_style"] = "2";
        std::vector<sst::plotlab::Object> changes{std::move(sheet)};
        if (auto series = project.object(plot); !std::get<sst::plotlab::Plot>(series.data).style.legend)
        {
            auto &stored = std::get<sst::plotlab::Plot>(series.data).style;
            stored.legend = true;
            stored.lineStyle = style.lineStyle;
            if (stored.color == legacyColor) stored.color = style.color;
            changes.push_back(std::move(series));
        }
        project.change("Link model curve style", std::move(changes)).apply(project);
    }
}
