#pragma once
#include "Presentation/JFMPlotDocument.hpp"
#include <nlohmann/json.hpp>
#include <cmath>

namespace SST::Prototypes::JFM {
inline void ValidateSessionColor(const std::array<float,4>& color) {
    for(const float value:color)if(!std::isfinite(value) || value<0 || value>1)
        throw std::invalid_argument("Invalid saved plot color");
}
// Used only by the project window-session file codec.
inline void to_json(nlohmann::json& out, const Ref<JFMPlotDocument>& document) {
    out = document->project.toJson();
}
inline void from_json(const nlohmann::json& in, Ref<JFMPlotDocument>& document) {
    auto loaded = CreateRef<JFMPlotDocument>();
    loaded->RestoreProject(sst::plotlab::Project::fromJson(in.get<std::string>()));
    document = std::move(loaded);
}
}
