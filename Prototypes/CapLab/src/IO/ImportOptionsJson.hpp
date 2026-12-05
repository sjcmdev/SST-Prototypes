#pragma once
#include "Storage/ImportOptions.hpp"
#include <nlohmann/json.hpp>

namespace SST::Prototypes::CapLab {
inline ImportExtensionValue ImportExtensionFromJson(const nlohmann::json& j) {
    ImportExtensionValue result;
    if(j.is_object()){ImportExtensionValue::Object values;for(const auto& [key,v]:j.items())values.emplace(key,ImportExtensionFromJson(v));result.value=std::move(values);}
    else if(j.is_array()){ImportExtensionValue::Array values;for(const auto& v:j)values.push_back(ImportExtensionFromJson(v));result.value=std::move(values);}
    else if(j.is_boolean())result.value=j.get<bool>();
    else if(j.is_number_unsigned())result.value=j.get<std::uint64_t>();
    else if(j.is_number_integer())result.value=j.get<std::int64_t>();
    else if(j.is_number_float())result.value=j.get<double>();
    else if(j.is_string())result.value=j.get<std::string>();
    return result;
}
inline nlohmann::json ImportExtensionJson(const ImportExtensionValue& value) {
    return std::visit([](const auto& v)->nlohmann::json {
        using T=std::decay_t<decltype(v)>;
        if constexpr(std::is_same_v<T,std::monostate>)return nullptr;
        else if constexpr(std::is_same_v<T,ImportExtensionValue::Object>){auto j=nlohmann::json::object();for(const auto& [key,item]:v)j[key]=ImportExtensionJson(item);return j;}
        else if constexpr(std::is_same_v<T,ImportExtensionValue::Array>){auto j=nlohmann::json::array();for(const auto& item:v)j.push_back(ImportExtensionJson(item));return j;}
        else return v;
    },value.value);
}
inline nlohmann::json ImportOptionsJson(const MeasurementImportOptions& o) {
    using Json=nlohmann::json;Json j=Json::object();
    for(const auto& [key,value]:o.extensions)j[key]=ImportExtensionJson(value);
    for(const auto& key:o.nullFields)j[key]=nullptr;
    auto add=[&](const char* key,const auto& value){if(value)j[key]=*value;};
    add("profile",o.profile);add("base_dir",o.baseDir);add("as_profile",o.asProfile);add("imaginary_sign",o.imaginarySign);
    add("amplitude_definition",o.amplitudeDefinition);add("bias_definition",o.biasDefinition);add("variable_delimiter",o.variableDelimiter);
    add("area_m2",o.areaM2);add("temperature_K",o.temperatureK);add("frequency_Hz",o.frequencyHz);add("bias_V",o.biasV);
    add("constant_maximum_voltage",o.constantMaximumVoltage);add("use_metadata_candidates",o.useMetadataCandidates);
    add("exclude_rows",o.excludeRows);add("mapping",o.mapping);add("units",o.units);add("metadata_rules",o.metadataRules);
    if(o.customVariables){j["custom_variables"]=Json::array();for(const auto& r:*o.customVariables)j["custom_variables"].push_back({{"name",r.name},{"source",r.source},{"token_index",r.tokenIndex},{"substring_start",r.substringStart},{"substring_length",r.substringLength}});}
    return j;
}
inline MeasurementImportOptions ImportOptionsFromJson(nlohmann::json j) {
    using Json=nlohmann::json;if(!j.is_object())throw std::invalid_argument("Parser options must be an object.");
    MeasurementImportOptions o;
    auto take=[&](const char* key,auto& target){if(!j.contains(key))return;if(j.at(key).is_null())o.nullFields.insert(key);else target=j.at(key).template get<typename std::decay_t<decltype(target)>::value_type>();j.erase(key);};
    take("profile",o.profile);take("base_dir",o.baseDir);take("as_profile",o.asProfile);take("imaginary_sign",o.imaginarySign);
    take("amplitude_definition",o.amplitudeDefinition);take("bias_definition",o.biasDefinition);take("variable_delimiter",o.variableDelimiter);
    take("area_m2",o.areaM2);take("temperature_K",o.temperatureK);take("frequency_Hz",o.frequencyHz);take("bias_V",o.biasV);
    take("constant_maximum_voltage",o.constantMaximumVoltage);take("use_metadata_candidates",o.useMetadataCandidates);
    take("exclude_rows",o.excludeRows);take("mapping",o.mapping);take("units",o.units);take("metadata_rules",o.metadataRules);
    if(j.contains("custom_variables")) {
        if(j.at("custom_variables").is_null())o.nullFields.insert("custom_variables");
        else {if(!j.at("custom_variables").is_array())throw std::invalid_argument("Custom variables must be an array.");o.customVariables.emplace();for(const auto& r:j.at("custom_variables"))o.customVariables->push_back({r.at("name"),r.value("source",std::string("stem")),r.value("token_index",-1),r.value("substring_start",0),r.value("substring_length",-1)});}
        j.erase("custom_variables");
    }
    for(const auto& [key,value]:j.items())o.extensions.emplace(key,ImportExtensionFromJson(value));
    return o;
}
}
