#pragma once
#include "Storage/SampleMetadata.hpp"
#include <sst/plotlab/Extensions.hpp>
#include <string_view>
#include <charconv>
#include <memory>
#include <cmath>

namespace SST::Prototypes::CapLab {
// Presence is separate from nullable values so old files keep missing/null fields.
struct RecordFields {
    std::set<std::string> present,integerFields;
    SampleMetadata extensions;
    std::map<std::string,ImportExtensionValue> arrayMarkers;
    bool contains(std::string_view key) const { return present.contains(std::string(key)) || extensions.contains(std::string(key)); }
    void include(std::string key) { present.insert(std::move(key)); }
    bool operator==(const RecordFields& other) const {return present==other.present && extensions==other.extensions && arrayMarkers==other.arrayMarkers;}
    static std::string MarkerKey(std::string_view key) {
        std::string out;for(char c:key) {if(c=='~')out+="~0";else if(c=='/')out+="~1";else out+=c;}return out;
    }
};
inline std::string PhysicalText(std::optional<double> value,bool integer=false) {
    if(!value)return "null";
    char text[64];const auto result=std::to_chars(text,text+sizeof(text),*value);
    if(result.ec!=std::errc{})throw std::runtime_error("Cannot format physical value.");
    std::string out{text,result.ptr};
    if(!integer && out.find_first_of(".eE")==std::string::npos)out+=".0";
    return out;
}
template<class T> std::size_t RecordBytes(const T& value) {
    std::size_t bytes=sizeof(T);
    if constexpr(std::is_base_of_v<RecordFields,T>) {
        value.fields([&](const char*,const auto& field){bytes+=RecordBytes(field);});
        for(const auto& [key,v]:value.arrayMarkers)bytes+=64+key.capacity()+v.storedBytes();
        for(const auto& key:value.present)bytes+=64+key.capacity();
        for(const auto& key:value.integerFields)bytes+=64+key.capacity();
        for(const auto& [key,v]:value.extensions)bytes+=64+key.capacity()+v.storedBytes();
    } else if constexpr(requires {typename T::element_type;}) {if(value)bytes+=RecordBytes(*value);}
    else if constexpr(requires {value.has_value();}) {if(value)bytes+=RecordBytes(*value);}
    else if constexpr(std::is_same_v<T,ImportExtensionValue>)bytes+=value.storedBytes();
    else if constexpr(std::is_same_v<T,std::string>)bytes+=value.capacity();
    else if constexpr(requires {typename T::mapped_type;})for(const auto& [key,v]:value)bytes+=64+key.capacity()+RecordBytes(v);
    else if constexpr(requires {value.capacity();}) {bytes+=value.capacity()*sizeof(typename T::value_type);for(const auto& v:value)bytes+=RecordBytes(v);}
    else if constexpr(requires {std::variant_size<T>::value;})std::visit([&](const auto& v){bytes+=RecordBytes(v);},value);
    return bytes;
}
#define CAPLAB_RECORD_FIELDS(Fields) \
    template<class F> void fields(F&& f) { Fields(CAPLAB_VISIT_FIELD) } \
    template<class F> void fields(F&& f) const { Fields(CAPLAB_VISIT_FIELD) }
#define CAPLAB_VISIT_FIELD(name) f(#name,name);

struct MeasurementQuality : RecordFields {
    std::size_t column=0,source_row=0;
    std::optional<double> value;
    std::string reason;
#define CAPLAB_QUALITY_FIELDS(F) F(column) F(source_row) F(value) F(reason)
    CAPLAB_RECORD_FIELDS(CAPLAB_QUALITY_FIELDS)
    bool operator==(const MeasurementQuality&) const = default;
};
struct MeasurementGroup : RecordFields {
    std::optional<double> bias_V,temperature_K,frequency_Hz;
    std::optional<int> direction;
    std::optional<std::vector<std::size_t>> rows;
    std::optional<std::vector<sst::plotlab::Id>> row_ids;
#define CAPLAB_GROUP_FIELDS(F) F(bias_V) F(temperature_K) F(frequency_Hz) F(direction) F(rows) F(row_ids)
    CAPLAB_RECORD_FIELDS(CAPLAB_GROUP_FIELDS)
    bool operator==(const MeasurementGroup&) const = default;
};
struct MetadataConflict : RecordFields {
    std::string field;
    std::optional<sst::plotlab::MetadataValue> header,candidate;
#define CAPLAB_CONFLICT_FIELDS(F) F(field) F(header) F(candidate)
    CAPLAB_RECORD_FIELDS(CAPLAB_CONFLICT_FIELDS)
    bool operator==(const MetadataConflict&) const = default;
};
template<class T> bool SameMetadataField(const T& a,const T& b) {return a==b;}
template<class T> bool SameMetadataField(const std::shared_ptr<const std::vector<T>>& a,const std::shared_ptr<const std::vector<T>>& b) {
    if(a==b)return true;
    if(!a || !b || a->size()!=b->size())return false;
    for(std::size_t i=0;i<a->size();++i)if((*a)[i]!=(*b)[i]) {
        if constexpr(std::is_floating_point_v<T>) {if(std::isnan((*a)[i]) && std::isnan((*b)[i]))continue;}
        return false;
    }
    return true;
}
struct HistoricalMeasurementRecord : RecordFields {
    using Numbers=std::shared_ptr<const std::vector<double>>;
    Numbers freq,Cp,Rp,dC,mins_Hz,W_um,N,A_V,coeff_a,coeff_b,coeff_c,W_um_CV,N_CV,inverse_C2,inverse_C2_derivative;
    template<class F> void fields(F&& f) {
        f("freq",freq);f("Cp",Cp);f("Rp",Rp);f("dC",dC);f("mins_Hz",mins_Hz);f("W_um",W_um);f("N",N);f("A_V",A_V);
        f("coeff_a",coeff_a);f("coeff_b",coeff_b);f("coeff_c",coeff_c);f("W_um_CV",W_um_CV);f("N_CV",N_CV);
        f("1/C^2",inverse_C2);f("d1/C^2/dV",inverse_C2_derivative);
    }
    template<class F> void fields(F&& f) const {
        f("freq",freq);f("Cp",Cp);f("Rp",Rp);f("dC",dC);f("mins_Hz",mins_Hz);f("W_um",W_um);f("N",N);f("A_V",A_V);
        f("coeff_a",coeff_a);f("coeff_b",coeff_b);f("coeff_c",coeff_c);f("W_um_CV",W_um_CV);f("N_CV",N_CV);
        f("1/C^2",inverse_C2);f("d1/C^2/dV",inverse_C2_derivative);
    }
    bool operator==(const HistoricalMeasurementRecord& o) const {
        return RecordFields::operator==(o) && SameMetadataField(freq,o.freq) && SameMetadataField(Cp,o.Cp) && SameMetadataField(Rp,o.Rp) &&
            SameMetadataField(dC,o.dC) && SameMetadataField(mins_Hz,o.mins_Hz) && SameMetadataField(W_um,o.W_um) && SameMetadataField(N,o.N) &&
            SameMetadataField(A_V,o.A_V) && SameMetadataField(coeff_a,o.coeff_a) && SameMetadataField(coeff_b,o.coeff_b) && SameMetadataField(coeff_c,o.coeff_c) &&
            SameMetadataField(W_um_CV,o.W_um_CV) && SameMetadataField(N_CV,o.N_CV) && SameMetadataField(inverse_C2,o.inverse_C2) && SameMetadataField(inverse_C2_derivative,o.inverse_C2_derivative);
    }
};
struct HistoricalMeasurementSource : RecordFields {
    std::string status;
    HistoricalMeasurementRecord record;
#define CAPLAB_HISTORICAL_SOURCE_FIELDS(F) F(status) F(record)
    CAPLAB_RECORD_FIELDS(CAPLAB_HISTORICAL_SOURCE_FIELDS)
    bool operator==(const HistoricalMeasurementSource&) const = default;
};

using HistoricalSource=std::variant<std::string,HistoricalMeasurementSource>;
struct MeasurementMetadata : RecordFields {
    sst::plotlab::Id id=0,sample_id=0;
    std::string source,sha256,profile,kind,variant,header,decimal=".";
    std::vector<std::string> names,units,input_units,diagnostics;
    std::shared_ptr<const std::vector<std::size_t>> source_rows;
    std::vector<std::size_t> excluded_rows;
    std::vector<MeasurementQuality> quality;
    std::optional<double> temperature_K,frequency_Hz,bias_V,area_m2,normalization_area_m2;
    std::optional<double> header_temperature_K,header_frequency_Hz,header_bias_V;
    std::optional<double> suggested_temperature_K,suggested_frequency_Hz,suggested_bias_V;
    std::optional<std::string> temperature_K_source,frequency_Hz_source,bias_V_source;
    std::optional<std::string> sample_name,treatment,header_sample_name,header_treatment;
    std::map<std::string,std::string> metadata_variables;
    std::map<std::string,sst::plotlab::MetadataValue> metadata_candidates;
    std::vector<MetadataConflict> metadata_conflicts;
    std::map<std::string,double> conversions;
    std::vector<int> mapping;
    std::optional<std::vector<MeasurementGroup>> groups,sweep_segments;
    std::optional<std::size_t> block_index;
    std::optional<HistoricalSource> historical_source;
    std::optional<std::string> legacy_collection,amplitude_definition,bias_definition;
    std::optional<bool> constant_maximum_voltage;
#define CAPLAB_MEASUREMENT_FIELDS(F) \
    F(id) F(sample_id) F(source) F(sha256) F(profile) F(kind) F(variant) F(header) F(decimal) \
    F(names) F(units) F(input_units) F(diagnostics) F(source_rows) F(excluded_rows) F(quality) \
    F(temperature_K) F(frequency_Hz) F(bias_V) F(area_m2) F(normalization_area_m2) \
    F(header_temperature_K) F(header_frequency_Hz) F(header_bias_V) \
    F(suggested_temperature_K) F(suggested_frequency_Hz) F(suggested_bias_V) \
    F(temperature_K_source) F(frequency_Hz_source) F(bias_V_source) \
    F(sample_name) F(treatment) F(header_sample_name) F(header_treatment) \
    F(metadata_variables) F(metadata_candidates) F(metadata_conflicts) F(conversions) F(mapping) \
    F(groups) F(sweep_segments) F(block_index) F(historical_source) F(legacy_collection) \
    F(amplitude_definition) F(bias_definition) F(constant_maximum_voltage)
    CAPLAB_RECORD_FIELDS(CAPLAB_MEASUREMENT_FIELDS)
    bool operator==(const MeasurementMetadata& other) const {
        if(!RecordFields::operator==(other))return false;
#define CAPLAB_EQUAL_METADATA_FIELD(name) if(!SameMetadataField(name,other.name))return false;
        CAPLAB_MEASUREMENT_FIELDS(CAPLAB_EQUAL_METADATA_FIELD)
#undef CAPLAB_EQUAL_METADATA_FIELD
        return true;
    }
    const std::vector<std::size_t>& sourceRows() const {
        if(!source_rows)throw std::invalid_argument("Missing source rows.");return *source_rows;
    }
    std::optional<sst::plotlab::MetadataValue> physicalValue(std::string_view key) const {
        const auto numeric=[&](auto v)->std::optional<sst::plotlab::MetadataValue> { return v ? std::optional<sst::plotlab::MetadataValue>{*v} : std::nullopt; };
        if(key=="temperature_K")return numeric(temperature_K);
        if(key=="frequency_Hz")return numeric(frequency_Hz);
        if(key=="bias_V")return numeric(bias_V);
        if(key=="header_temperature_K")return numeric(header_temperature_K);
        if(key=="header_frequency_Hz")return numeric(header_frequency_Hz);
        if(key=="header_bias_V")return numeric(header_bias_V);
        if(key=="sample_name")return numeric(sample_name);
        if(key=="treatment")return numeric(treatment);
        if(key=="header_sample_name")return numeric(header_sample_name);
        if(key=="header_treatment")return numeric(header_treatment);
        return {};
    }
};
struct MeasurementRecord : RecordFields {
    sst::plotlab::Id id=0,sample_id=0;
    std::vector<sst::plotlab::Id> columns;
    MeasurementMetadata metadata;
#define CAPLAB_MEASUREMENT_RECORD_FIELDS(F) F(id) F(sample_id) F(columns) F(metadata)
    CAPLAB_RECORD_FIELDS(CAPLAB_MEASUREMENT_RECORD_FIELDS)
    bool operator==(const MeasurementRecord&) const = default;
};
inline MeasurementRecord MakeMeasurement(sst::plotlab::Id id,sst::plotlab::Id sample,
    std::vector<sst::plotlab::Id> columns,MeasurementMetadata metadata) {
    MeasurementRecord out;out.id=id;out.sample_id=sample;out.columns=std::move(columns);out.metadata=std::move(metadata);
    out.present={"id","sample_id","columns","metadata"};return out;
}
inline void CompleteMeasurementMetadata(MeasurementMetadata& target,const MeasurementMetadata& fallback) {
    fallback.fields([&](const char* key,const auto& value) {
        if(!fallback.contains(key) || target.contains(key))return;
        target.fields([&](const char* name,auto& field) {
            if constexpr(std::is_same_v<std::decay_t<decltype(field)>,std::decay_t<decltype(value)>>)
                if(std::string_view(name)==key)field=value;
        });
        target.include(key);if(fallback.integerFields.contains(key))target.integerFields.insert(key);
    });
    for(const auto& [key,value]:fallback.extensions)if(!target.contains(key))target.extensions.emplace(key,value);
}

template<class F> void VisitExtensionValue(ImportExtensionValue& value,std::string_view key,F& visit) {
    visit(key,value);
    if(auto* object=std::get_if<SampleMetadata>(&value.value))for(auto& [name,item]:*object)VisitExtensionValue(item,name,visit);
    else if(auto* array=std::get_if<ImportExtensionValue::Array>(&value.value))for(auto& item:*array)VisitExtensionValue(item,key,visit);
}
template<class F> void VisitMeasurementExtensions(MeasurementMetadata& metadata,F&& visit) {
    auto fields=[&](SampleMetadata& values){for(auto& [key,value]:values)VisitExtensionValue(value,key,visit);};
    fields(metadata.extensions);
    if(metadata.historical_source)if(auto* source=std::get_if<HistoricalMeasurementSource>(&*metadata.historical_source)){fields(source->record.extensions);fields(source->extensions);}
    for(auto* groups:{&metadata.groups,&metadata.sweep_segments})if(*groups)for(auto& group:**groups)fields(group.extensions);
    for(auto& quality:metadata.quality)fields(quality.extensions);
    for(auto& conflict:metadata.metadata_conflicts)fields(conflict.extensions);
}
inline void RelinkMeasurementMetadata(MeasurementMetadata& metadata,const std::string& old,const std::string& replacement) {
    if(metadata.source==old)metadata.source=replacement;
    VisitMeasurementExtensions(metadata,[&](std::string_view key,ImportExtensionValue& value) {
        if(key=="source")if(auto* text=std::get_if<std::string>(&value.value);text && *text==old)*text=replacement;
    });
    for(auto* values:{&metadata.metadata_variables})if(auto found=values->find("source");found!=values->end() && found->second==old)found->second=replacement;
    if(auto found=metadata.metadata_candidates.find("source");found!=metadata.metadata_candidates.end())if(auto* text=std::get_if<std::string>(&found->second);text && *text==old)*text=replacement;
}
template<class F> void RemapMeasurementMetadata(MeasurementMetadata& metadata,F&& mapped) {
    metadata.id=mapped(metadata.id);metadata.sample_id=mapped(metadata.sample_id);
    for(auto* groups:{&metadata.groups,&metadata.sweep_segments})if(*groups)for(auto& group:**groups)if(group.row_ids)for(auto& row:*group.row_ids)row=mapped(row);
    VisitMeasurementExtensions(metadata,[&](std::string_view key,ImportExtensionValue& value) {
        if(key=="id" || key.ends_with("_id") || key.ends_with("_ids") || key=="graphs" || key=="columns" || key=="selections" || key=="plot_browser_settings")
            if(auto* id=std::get_if<std::uint64_t>(&value.value))*id=mapped(*id);
    });
}

}
