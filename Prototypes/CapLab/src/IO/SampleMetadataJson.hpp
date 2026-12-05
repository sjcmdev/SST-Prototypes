#pragma once
#include "Storage/SampleMetadata.hpp"
#include "IO/ImportOptionsJson.hpp"

namespace SST::Prototypes::CapLab {
inline SampleMetadata SampleMetadataFromJson(const nlohmann::json& value) {
    if(!value.is_object())throw std::runtime_error("Sample metadata must be an object.");
    return std::get<SampleMetadata>(ImportExtensionFromJson(value).value);
}
inline nlohmann::json SampleMetadataJson(const SampleMetadata& value) {
    auto result=nlohmann::json::object();
    for(const auto& [key,item]:value)result[key]=ImportExtensionJson(item);
    return result;
}
}
