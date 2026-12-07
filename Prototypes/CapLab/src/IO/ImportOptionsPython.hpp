#pragma once
#include "IO/RecordPython.hpp"

namespace SST::Prototypes::CapLab::Python {
namespace nb=nanobind;
template<class T,class F> void ImportOptionFields(T& o,F&& f) {
    f("profile",o.profile);f("base_dir",o.baseDir);f("as_profile",o.asProfile);f("imaginary_sign",o.imaginarySign);
    f("amplitude_definition",o.amplitudeDefinition);f("bias_definition",o.biasDefinition);f("variable_delimiter",o.variableDelimiter);
    f("area_m2",o.areaM2);f("temperature_K",o.temperatureK);f("frequency_Hz",o.frequencyHz);f("bias_V",o.biasV);
    f("constant_maximum_voltage",o.constantMaximumVoltage);f("use_metadata_candidates",o.useMetadataCandidates);
    f("exclude_rows",o.excludeRows);f("mapping",o.mapping);f("units",o.units);f("metadata_rules",o.metadataRules);
}
inline nb::dict ImportOptionsPython(const MeasurementImportOptions& o) {
    auto out=nb::cast<nb::dict>(RecordPython(o.extensions));
    for(const auto& key:o.nullFields)out[nb::cast(key)]=nb::none();
    ImportOptionFields(o,[&](const char* key,const auto& v){if(v)out[key]=RecordPython(*v);});
    if(o.customVariables) {
        nb::list rules;
        for(const auto& r:*o.customVariables) {
            nb::dict v;v["name"]=r.name;v["source"]=r.source;v["token_index"]=r.tokenIndex;
            v["substring_start"]=r.substringStart;v["substring_length"]=r.substringLength;rules.append(v);
        }
        out["custom_variables"]=rules;
    }
    return out;
}
inline MeasurementImportOptions ImportOptionsFromPython(nb::handle value) {
    if(!nb::isinstance<nb::dict>(value))throw std::invalid_argument("Parser options must be a dictionary.");
    auto dict=nb::cast<nb::dict>(value.attr("copy")());MeasurementImportOptions o;
    ImportOptionFields(o,[&](const char* key,auto& field) {
        if(!dict.contains(key))return;
        if(dict[key].is_none())o.nullFields.insert(key);else ReadPythonField(dict[key],field);
        dict.attr("pop")(key);
    });
    if(dict.contains("custom_variables")) {
        if(dict["custom_variables"].is_none())o.nullFields.insert("custom_variables");
        else {
            if(!nb::isinstance<nb::list>(dict["custom_variables"]) && !nb::isinstance<nb::tuple>(dict["custom_variables"]))throw std::invalid_argument("Custom variables must be an array.");
            o.customVariables.emplace();
            for(auto item:nb::borrow<nb::iterable>(dict["custom_variables"])) {
                if(!nb::isinstance<nb::dict>(item))throw std::invalid_argument("Expected variable rule dictionary.");
                const auto r=nb::borrow<nb::dict>(item);ImportVariableRule v;v.name=nb::cast<std::string>(r["name"]);
                if(r.contains("source"))ReadPythonField(r["source"],v.source);
                if(r.contains("token_index"))ReadPythonField(r["token_index"],v.tokenIndex);
                if(r.contains("substring_start"))ReadPythonField(r["substring_start"],v.substringStart);
                if(r.contains("substring_length"))ReadPythonField(r["substring_length"],v.substringLength);
                o.customVariables->push_back(std::move(v));
            }
        }
        dict.attr("pop")("custom_variables");
    }
    o.extensions=RecordFromPython<SampleMetadata>(dict);return o;
}
}
