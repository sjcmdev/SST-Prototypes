#pragma once
#if DS_PYTHON_CAPI_AVAILABLE
#include <nanobind/nanobind.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>
#include <nanobind/stl/map.h>
#include <cmath>
#include <algorithm>
#include <string_view>

namespace SST::Prototypes::PlotLab {
inline void RegisterMeasurementRecognitionPython(nanobind::module_& module) {
    namespace nb=nanobind;namespace pl=sst::plotlab;
    nb::enum_<pl::MeasurementEvidenceKind>(module,"MeasurementEvidenceKind")
        .value("Instrument",pl::MeasurementEvidenceKind::Instrument).value("Columns",pl::MeasurementEvidenceKind::Columns)
        .value("Units",pl::MeasurementEvidenceKind::Units).value("Values",pl::MeasurementEvidenceKind::Values)
        .value("Hint",pl::MeasurementEvidenceKind::Hint).value("Contradiction",pl::MeasurementEvidenceKind::Contradiction);
    nb::class_<pl::MeasurementEvidence>(module,"MeasurementEvidence").def_ro("kind",&pl::MeasurementEvidence::kind).def_ro("message",&pl::MeasurementEvidence::message);
    nb::class_<pl::MeasurementCandidate>(module,"MeasurementCandidate").def_ro("profile",&pl::MeasurementCandidate::profile).def_ro("label",&pl::MeasurementCandidate::label)
        .def_ro("rank",&pl::MeasurementCandidate::rank).def_ro("compatible",&pl::MeasurementCandidate::compatible).def_ro("contradiction",&pl::MeasurementCandidate::contradiction)
        .def_ro("columns",&pl::MeasurementCandidate::columns).def_ro("evidence",&pl::MeasurementCandidate::evidence);
    nb::class_<pl::MeasurementRecognition>(module,"MeasurementRecognition").def_ro("selected",&pl::MeasurementRecognition::selected).def_ro("group",&pl::MeasurementRecognition::group)
        .def_ro("manual",&pl::MeasurementRecognition::manual).def_ro("instrument",&pl::MeasurementRecognition::instrument).def_ro("processing_confirmed",&pl::MeasurementRecognition::processingConfirmed).def_ro("candidates",&pl::MeasurementRecognition::candidates);
    nb::class_<pl::MeasurementColumn>(module,"MeasurementColumn").def(nb::init<>()).def_rw("name",&pl::MeasurementColumn::name).def_rw("unit",&pl::MeasurementColumn::unit)
        .def_rw("aliases",&pl::MeasurementColumn::aliases).def_rw("positive",&pl::MeasurementColumn::positive);
    nb::class_<pl::MeasurementProfile>(module,"MeasurementProfile").def(nb::init<>()).def_rw("id",&pl::MeasurementProfile::id).def_rw("label",&pl::MeasurementProfile::label)
        .def_rw("columns",&pl::MeasurementProfile::columns).def_rw("signatures",&pl::MeasurementProfile::signatures).def_rw("source",&pl::MeasurementProfile::source);
    module.def("measurement_profiles",&pl::measurementProfiles);
    module.def("register_measurement_profile",&pl::registerMeasurementProfile);
}

namespace nb=nanobind;
inline nb::object MetadataPythonValue(const pl::MetadataValue& v) {return std::visit([](const auto& value){return nb::cast(value);},v);}
inline pl::MetadataValue MetadataPythonValue(nb::handle v) {
    if(nb::isinstance<nb::str>(v))return nb::cast<std::string>(v);
    if(nb::isinstance<nb::bool_>(v))throw std::invalid_argument("Metadata value must be number or text");
    auto number=nb::cast<double>(v);if(!std::isfinite(number))throw std::invalid_argument("Metadata must be finite");return number;
}
inline nb::list MetadataPython(const std::vector<pl::MetadataField>& fields) {
    nb::list result;
    for(const auto& f:fields) {
        nb::dict item;item["field"]=f.name;item["units"]=f.units.empty()?nb::none():nb::cast(f.units);item["status"]=static_cast<int>(f.status);item["resolution"]=f.resolution;item["value"]=f.value?MetadataPythonValue(*f.value):nb::none();nb::list candidates;
        for(const auto& c:f.candidates){nb::dict v;v["value"]=MetadataPythonValue(c.value);v["rule"]=c.rule;v["location"]=c.location;v["source"]=static_cast<int>(c.source);candidates.append(v);}item["candidates"]=candidates;result.append(item);
    }
    return result;
}
inline void WriteImportMetadataRecipe(nb::dict& d,const pl::ImportRecipe& r) {
    d["schema_version"]=r.schemaVersion;d["index_base"]=0;d["encoding"]=r.encoding;nb::list variables,resolutions;
    for(const auto& v:r.variables){nb::dict rule;rule["id"]=v.id;rule["field"]=v.field;rule["delimiter"]=v.delimiter;rule["prefix"]=v.prefix;rule["suffix"]=v.suffix;rule["key"]=v.key;rule["units"]=v.units;rule["source"]=static_cast<int>(v.source);rule["token"]=v.token;rule["start"]=v.start;rule["length"]=v.length;rule["line"]=v.line;rule["numeric"]=v.numeric;rule["required"]=v.required;rule["confirm"]=v.confirm;variables.append(rule);}
    for(const auto& v:r.resolutions){nb::dict resolution;resolution["path"]=v.path;resolution["field"]=v.field;resolution["rule"]=v.rule;resolution["reason"]=v.reason;resolution["manual"]=v.manual?MetadataPythonValue(*v.manual):nb::none();resolutions.append(resolution);}
    d["variables"]=variables;d["resolutions"]=resolutions;
}
inline void ReadImportMetadataRecipe(const nb::dict& d,pl::ImportRecipe& r) {
    auto keys=[](const nb::dict& value,std::initializer_list<std::string_view> allowed){for(auto [key,item]:value)if(std::find(allowed.begin(),allowed.end(),nb::cast<std::string>(key))==allowed.end())throw std::invalid_argument("Unknown metadata field: "+nb::cast<std::string>(key));};
    auto integer=[](const nb::dict& v,const char* key,int fallback){return v.contains(key)?nb::cast<int>(v[key]):fallback;};
    auto text=[](const nb::dict& v,const char* key,const char* fallback=""){return v.contains(key)?nb::cast<std::string>(v[key]):std::string(fallback);};
    auto flag=[](const nb::dict& v,const char* key,bool fallback){return v.contains(key)?nb::cast<bool>(v[key]):fallback;};
    r.schemaVersion=integer(d,"schema_version",1);if(r.schemaVersion<1 || r.schemaVersion>2 || integer(d,"index_base",0)!=0)throw std::invalid_argument("Unsupported profile schema_version/index_base");r.encoding=text(d,"encoding","UTF-8");
    if(d.contains("variables"))for(auto item:nb::cast<nb::list>(d["variables"])) {
        auto v=nb::cast<nb::dict>(item);keys(v,{"id","field","delimiter","prefix","suffix","key","units","source","token","start","length","line","numeric","required","confirm"});pl::MetadataRule rule;rule.id=text(v,"id");rule.field=text(v,"field");rule.delimiter=text(v,"delimiter","_");rule.prefix=text(v,"prefix");rule.suffix=text(v,"suffix");rule.key=text(v,"key");rule.units=text(v,"units");int source=integer(v,"source",0);if(source<0 || source>3)throw std::invalid_argument("Invalid metadata source");rule.source=static_cast<pl::MetadataSource>(source);
        rule.token=integer(v,"token",0);rule.start=integer(v,"start",0);rule.length=integer(v,"length",-1);rule.line=integer(v,"line",0);rule.numeric=flag(v,"numeric",false);rule.required=flag(v,"required",true);rule.confirm=flag(v,"confirm",false);r.variables.push_back(std::move(rule));
    }
    if(d.contains("resolutions"))for(auto item:nb::cast<nb::list>(d["resolutions"])){auto v=nb::cast<nb::dict>(item);keys(v,{"path","field","rule","reason","manual"});pl::MetadataResolution resolution;resolution.path=text(v,"path");resolution.field=text(v,"field");resolution.rule=text(v,"rule");resolution.reason=text(v,"reason");if(v.contains("manual") && !v["manual"].is_none())resolution.manual=MetadataPythonValue(v["manual"]);r.resolutions.push_back(std::move(resolution));}
}
}
#endif
