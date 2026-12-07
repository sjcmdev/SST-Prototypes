#pragma once
#include "Storage/SampleMetadata.hpp"
#include "IO/ImportOptionsJson.hpp"
#include <algorithm>
#include <initializer_list>
#include <string_view>

namespace SST::Prototypes::CapLab {
inline SampleMetadata SampleMetadataFromJson(const nlohmann::json& value) {
    if(!value.is_object())throw std::runtime_error("Sample metadata must be an object.");
    return std::get<SampleMetadata>(ImportExtensionFromJson(value).value);
}
inline SampleMetadata ExtraFieldsFromJson(const nlohmann::json& value,std::initializer_list<std::string_view> known) {
    SampleMetadata result;
    for(const auto& [key,item]:value.items())
        if(std::find(known.begin(),known.end(),key)==known.end())result.emplace(key,ImportExtensionFromJson(item));
    return result;
}
inline nlohmann::json SampleMetadataJson(const SampleMetadata& value) {
    auto result=nlohmann::json::object();
    for(const auto& [key,item]:value)result[key]=ImportExtensionJson(item);
    return result;
}
}
