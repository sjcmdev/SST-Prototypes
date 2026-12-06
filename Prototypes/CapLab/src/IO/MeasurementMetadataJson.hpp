#pragma once
#include "Storage/AnalysisRecord.hpp"
#include "IO/SampleMetadataJson.hpp"

namespace SST::Prototypes::CapLab {
template<class T> void ReadRecordField(const nlohmann::json& j,T& out);
template<class T> nlohmann::json RecordFieldJson(const T& value);
inline bool HistoricalNonfiniteJson(const nlohmann::json& value) {
    return value.is_object() && value.contains("value") && value.at("value").is_null() && value.value("reason",std::string{})=="historical_nonfinite";
}
// Legacy numeric arrays may contain integer tokens; retain their spelling at the file edge.
template<class T> void RememberArrayMarkers(const nlohmann::json& j,const T& value,const std::string& path,std::map<std::string,ImportExtensionValue>& markers) {
    if constexpr(std::is_same_v<T,AnalysisNumbers>) {if(value)RememberArrayMarkers(j,*value,path,markers);}
    else if constexpr(std::is_same_v<T,std::vector<double>> || std::is_same_v<T,std::vector<AnalysisNumbers>>) {
        for(std::size_t i=0;i<value.size();++i) {
            if(j[i].is_object())markers.emplace(path+"/"+std::to_string(i),ImportExtensionFromJson(j[i]));
            else if(j[i].is_array())RememberArrayMarkers(j[i],value[i],path+"/"+std::to_string(i),markers);
        }
    }
}
template<class T> void RememberArrayIntegers(const nlohmann::json& j,const T& value,const std::string& path,std::set<std::string>& fields) {
    if constexpr(std::is_floating_point_v<T>) {if(j.is_number_integer())fields.insert(path);}
    else if constexpr(std::is_same_v<T,AnalysisNumbers>) {if(value)RememberArrayIntegers(j,*value,path,fields);}
    else if constexpr(std::is_same_v<T,AnalysisCovariance>) {if(value)std::visit([&](const auto& v){RememberArrayIntegers(j,v,path,fields);},*value);}
    else if constexpr(std::is_same_v<T,std::vector<double>> || std::is_same_v<T,std::vector<AnalysisNumbers>>) {
        for(std::size_t i=0;i<value.size();++i)if(j[i].is_array() || j[i].is_number_integer())RememberArrayIntegers(j[i],value[i],path+"/"+std::to_string(i),fields);
    }
}
inline void RestoreArrayIntegers(nlohmann::json& value,const std::string& path,const std::set<std::string>& fields) {
    if(value.is_array())for(std::size_t i=0;i<value.size();++i)RestoreArrayIntegers(value[i],path+"/"+std::to_string(i),fields);
    else if(value.is_number_float() && fields.contains(path)) {
        const auto n=value.get<double>();
        if(std::trunc(n)==n && n>=static_cast<double>((std::numeric_limits<std::int64_t>::min)()) && n<static_cast<double>((std::numeric_limits<std::int64_t>::max)()))value=static_cast<std::int64_t>(n);
    }
}
template<class T> void ReadRecordField(const nlohmann::json& j,T& out) {
    out=T{};
    if constexpr(std::is_same_v<T,AnalysisNumbers>) {
        if(j.is_null()){out.reset();return;}
        if(!j.is_array())throw std::invalid_argument("Expected numeric analysis array.");
        auto values=std::make_shared<std::vector<double>>();values->reserve(j.size());
        for(const auto& v:j) {const bool marker=HistoricalNonfiniteJson(v);if(!v.is_null() && !v.is_number() && !marker)throw std::invalid_argument("Expected numeric analysis value.");values->push_back(v.is_null() || marker?std::numeric_limits<double>::quiet_NaN():v.get<double>());}
        out=std::move(values);
    } else if constexpr(std::is_same_v<T,std::variant<AnalysisNumbers,std::vector<AnalysisNumbers>>>) {
        if(!j.is_array())throw std::invalid_argument("Expected covariance array.");
        if(!j.empty() && j.front().is_array()){std::vector<AnalysisNumbers> v;ReadRecordField(j,v);out=std::move(v);}
        else {AnalysisNumbers v;ReadRecordField(j,v);out=std::move(v);}
    } else if constexpr(std::is_same_v<T,std::variant<std::string,AnalysisDiagnostic>>) {
        if(j.is_string())out=j.get<std::string>();else {AnalysisDiagnostic v;ReadRecordField(j,v);out=std::move(v);}
    } else if constexpr(std::is_same_v<T,nlohmann::json>)out=j;
    else if constexpr(std::is_base_of_v<RecordFields,T>) {
        if(!j.is_object())throw std::invalid_argument("Expected record object.");
        out.fields([&](const char* key,auto& field) {
            if constexpr(std::is_same_v<T,HistoricalPoint> && std::is_same_v<std::decay_t<decltype(field)>,std::optional<double>>) {
                if(j.contains(key) && HistoricalNonfiniteJson(j.at(key))) {
                    field.reset();out.include(key);out.arrayMarkers.emplace(key,ImportExtensionFromJson(j.at(key)));return;
                }
            }
            if(j.contains(key)){ReadRecordField(j.at(key),field);out.include(key);RememberArrayIntegers(j.at(key),field,key,out.integerFields);RememberArrayMarkers(j.at(key),field,RecordFields::MarkerKey(key),out.arrayMarkers);if(j.at(key).is_number_integer())out.integerFields.insert(key);out.extensions.erase(key);}
        });
        for(const auto& [key,v]:j.items())if(!out.present.contains(key))out.extensions.emplace(key,ImportExtensionFromJson(v));
    } else if constexpr(requires {typename T::element_type;}) {
        if(j.is_null()){out.reset();return;}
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
            const std::string prefix=std::string(key)+"/";
            const auto integers=value.integerFields.lower_bound(prefix);
            if(integers!=value.integerFields.end() && integers->starts_with(prefix))RestoreArrayIntegers(v,key,value.integerFields);
            if(value.integerFields.contains(key) && v.is_number_float()) {
                const auto n=v.get<double>();
                if(std::trunc(n)==n && n>=static_cast<double>((std::numeric_limits<std::int64_t>::min)()) && n<static_cast<double>((std::numeric_limits<std::int64_t>::max)()))v=static_cast<std::int64_t>(n);
            }
            out[key]=std::move(v);
        }});
        for(const auto& [path,marker]:value.arrayMarkers) {const auto pointer=nlohmann::json::json_pointer("/"+path);if(out.contains(pointer) && out.at(pointer).is_null())out[pointer]=ImportExtensionJson(marker);}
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
    else if constexpr(requires {std::variant_size<T>::value;})return std::visit([](const auto& v){return RecordFieldJson(v);},value);
    else if constexpr(std::is_floating_point_v<T>)return std::isfinite(value)?nlohmann::json(value):nlohmann::json(nullptr);
    else return value;
}
inline MeasurementMetadata MeasurementMetadataFromJson(const nlohmann::json& j) {
    MeasurementMetadata value;ReadRecordField(j,value);return value;
}
inline nlohmann::json MeasurementMetadataJson(const MeasurementMetadata& value) {return RecordFieldJson(value);}
}
