#pragma once
#include "Storage/MeasurementMetadata.hpp"
#include "IO/SampleMetadataJson.hpp"

namespace SST::Prototypes::CapLab {
template<class T> void ReadRecordField(const nlohmann::json& j,T& out);
template<class T> nlohmann::json RecordFieldJson(const T& value);
template<class T> void ReadRecordField(const nlohmann::json& j,T& out) {
    out=T{};
    if constexpr(std::is_same_v<T,nlohmann::json>)out=j;
    else if constexpr(std::is_base_of_v<RecordFields,T>) {
        if(!j.is_object())throw std::invalid_argument("Expected record object.");
        out.fields([&](const char* key,auto& field) {
            if(j.contains(key)){ReadRecordField(j.at(key),field);out.include(key);if(j.at(key).is_number_integer())out.integerFields.insert(key);out.extensions.erase(key);}
        });
        for(const auto& [key,v]:j.items())if(!out.present.contains(key))out.extensions.emplace(key,ImportExtensionFromJson(v));
    } else if constexpr(requires {typename T::element_type;}) {
        auto value=std::make_shared<std::remove_const_t<typename T::element_type>>();ReadRecordField(j,*value);out=std::move(value);
    } else if constexpr(requires {typename T::value_type; out.has_value();}) {
        if(j.is_null())out.reset();else {out.emplace();ReadRecordField(j,*out);}
    } else if constexpr(requires {typename T::mapped_type;}) {
        if(!j.is_object())throw std::invalid_argument("Expected record map.");
        for(const auto& [key,v]:j.items())ReadRecordField(v,out[key]);
    } else if constexpr(requires {typename T::value_type; out.push_back(typename T::value_type{});} && !std::is_same_v<T,std::string>) {
        if(!j.is_array())throw std::invalid_argument("Expected record array.");
        out.reserve(j.size());for(const auto& v:j){out.emplace_back();ReadRecordField(v,out.back());}
    } else if constexpr(std::is_same_v<T,HistoricalSource>) {
        if(j.is_string())out=j.get<std::string>();else {HistoricalMeasurementSource source;ReadRecordField(j,source);out=std::move(source);}
    } else if constexpr(std::is_same_v<T,sst::plotlab::MetadataValue>) {
        if(j.is_number())out=j.get<double>();else if(j.is_string())out=j.get<std::string>();
        else throw std::invalid_argument("Expected numeric/text metadata.");
    } else if constexpr(std::is_same_v<T,ImportExtensionValue>)out=ImportExtensionFromJson(j);
    else {
        if constexpr(std::is_integral_v<T> && !std::is_same_v<T,bool>) {
            if(!j.is_number_integer())throw std::invalid_argument("Expected integer metadata.");
            if constexpr(std::is_unsigned_v<T>)if(!j.is_number_unsigned() && j.get<std::int64_t>()<0)throw std::invalid_argument("Negative metadata index.");
        }
        if constexpr(std::is_floating_point_v<T>)if(!j.is_number())throw std::invalid_argument("Expected numeric metadata.");
        out=j.get<T>();
        if constexpr(std::is_floating_point_v<T>)if(!std::isfinite(out))throw std::invalid_argument("Nonfinite metadata.");
    }
}
template<class T> nlohmann::json RecordFieldJson(const T& value) {
    if constexpr(std::is_base_of_v<RecordFields,T>) {
        auto out=SampleMetadataJson(value.extensions);
        value.fields([&](const char* key,const auto& field){if(value.contains(key)) {
            auto v=RecordFieldJson(field);
            if(value.integerFields.contains(key) && v.is_number_float()) {
                const auto n=v.get<double>();
                if(n>=static_cast<double>((std::numeric_limits<std::int64_t>::min)()) && n<static_cast<double>((std::numeric_limits<std::int64_t>::max)()))v=static_cast<std::int64_t>(n);
            }
            out[key]=std::move(v);
        }});
        return out;
    } else if constexpr(requires {typename T::element_type;})return value?RecordFieldJson(*value):nlohmann::json(nullptr);
    else if constexpr(requires {value.has_value();})return value?RecordFieldJson(*value):nlohmann::json(nullptr);
    else if constexpr(requires {typename T::mapped_type;}) {
        auto out=nlohmann::json::object();for(const auto& [key,v]:value)out[key]=RecordFieldJson(v);return out;
    } else if constexpr(requires {typename T::value_type; value.capacity();} && !std::is_same_v<T,std::string>) {
        auto out=nlohmann::json::array();for(const auto& v:value)out.push_back(RecordFieldJson(v));return out;
    } else if constexpr(std::is_same_v<T,HistoricalSource>)return std::visit([](const auto& v){return RecordFieldJson(v);},value);
    else if constexpr(std::is_same_v<T,sst::plotlab::MetadataValue>)return std::visit([](const auto& v){return nlohmann::json(v);},value);
    else if constexpr(std::is_same_v<T,ImportExtensionValue>)return ImportExtensionJson(value);
    else return value;
}
inline MeasurementMetadata MeasurementMetadataFromJson(const nlohmann::json& j) {
    MeasurementMetadata value;ReadRecordField(j,value);return value;
}
inline nlohmann::json MeasurementMetadataJson(const MeasurementMetadata& value) {return RecordFieldJson(value);}
}
