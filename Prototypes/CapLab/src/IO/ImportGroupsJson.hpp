#pragma once
#include "Storage/ImportGroups.hpp"
#include <nlohmann/json.hpp>

namespace SST::Prototypes::CapLab {
inline nlohmann::json ImportGroupsJson(const std::vector<ImportGroup>& groups) {
    using Json=nlohmann::json;
    const auto number=[](std::optional<double> v){return v?Json(*v):Json(nullptr);};
    auto result=Json::array();
    for(const auto& group:groups) {
        const auto& key=group.key;
        Json value{{"target_sample_id",key.targetSampleId},{"kind",key.kind},{"variant",key.variant},
            {"temperature_K",number(key.temperatureK)},{"frequency_Hz",number(key.frequencyHz)},
            {"bias_V",number(key.biasV)},{"sources",Json::array()}};
        for(const auto& source:group.sources)value["sources"].push_back({{"source_id",source.sourceId},
            {"sample_index",source.sampleIndex},{"measurement_index",source.measurementIndex},
            {"row_indices",source.rowIndices?Json(*source.rowIndices):Json(nullptr)}});
        result.push_back(std::move(value));
    }
    return result;
}
}
