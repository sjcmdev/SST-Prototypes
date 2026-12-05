#pragma once
#include "IO/ScientificPython.hpp"
#include "Storage/MeasurementMetadata.hpp"
#include <nanobind/stl/variant.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/vector.h>
#include <nanobind/stl/map.h>

namespace SST::Prototypes::CapLab::Python {
inline nb::object ExtensionPython(const ImportExtensionValue& value) {
    return std::visit([](const auto& v)->nb::object {
        using T=std::decay_t<decltype(v)>;
        if constexpr(std::is_same_v<T,std::monostate>)return nb::none();
        else if constexpr(std::is_same_v<T,ImportExtensionValue::Array>){nb::list out;for(const auto& item:v)out.append(ExtensionPython(item));return out;}
        else if constexpr(std::is_same_v<T,ImportExtensionValue::Object>){nb::dict out;for(const auto& [key,item]:v)out[nb::cast(key)]=ExtensionPython(item);return out;}
        else return nb::cast(v);
    },value.value);
}
inline ImportExtensionValue ExtensionFromPython(nb::handle value) {
    if(value.is_none())return {};
    if(nb::isinstance<nb::bool_>(value))return {nb::cast<bool>(value)};
    if(nb::isinstance<nb::int_>(value)) {
        if(nb::cast<bool>(value.attr("__lt__")(0)))return {nb::cast<std::int64_t>(value)};
        return {nb::cast<std::uint64_t>(value)};
    }
    if(nb::isinstance<nb::float_>(value)){const auto v=nb::cast<double>(value);if(!std::isfinite(v))throw std::invalid_argument("Nonfinite metadata.");return {v};}
    if(nb::isinstance<nb::str>(value))return {nb::cast<std::string>(value)};
    if(nb::isinstance<nb::dict>(value)) {
        ImportExtensionValue::Object out;
        for(const auto& [key,item]:nb::borrow<nb::dict>(value))out.emplace(nb::cast<std::string>(key),ExtensionFromPython(item));
        return {std::move(out)};
    }
    if(nb::isinstance<nb::list>(value) || nb::isinstance<nb::tuple>(value)) {
        ImportExtensionValue::Array out;for(auto item:nb::borrow<nb::iterable>(value))out.push_back(ExtensionFromPython(item));return {std::move(out)};
    }
    if(PyIndex_Check(value.ptr()))return ExtensionFromPython(nb::steal<nb::object>(PyNumber_Index(value.ptr())));
    throw std::invalid_argument("Unsupported metadata value.");
}
template<class T> nb::object RecordPython(const T& value) {
    if constexpr(std::is_base_of_v<RecordFields,T>) {
        nb::dict out;for(const auto& [key,item]:value.extensions)out[nb::cast(key)]=ExtensionPython(item);
        value.fields([&](const char* key,const auto& field){if(value.contains(key)) {
            auto v=RecordPython(field);
            if(value.integerFields.contains(key) && nb::isinstance<nb::float_>(v)) {
                auto integer=nb::steal<nb::object>(PyNumber_Long(v.ptr()));
                if(!integer.is_valid())throw nb::python_error();v=std::move(integer);
            }
            out[key]=std::move(v);
        }});return out;
    } else if constexpr(requires {typename T::element_type;})return value?nb::cast(View(value)):nb::none();
    else if constexpr(requires {value.has_value();})return value?RecordPython(*value):nb::none();
    else if constexpr(requires {typename T::mapped_type;}) {
        nb::dict out;for(const auto& [key,v]:value)out[nb::cast(key)]=RecordPython(v);return out;
    } else if constexpr(requires {typename T::value_type;value.capacity();} && !std::is_same_v<T,std::string>) {
        if constexpr(std::is_arithmetic_v<typename T::value_type>)return nb::cast(Copy<typename T::value_type>(value));
        else {nb::list out;for(const auto& v:value)out.append(RecordPython(v));return out;}
    } else if constexpr(std::is_same_v<T,HistoricalSource>)return std::visit([](const auto& v){return RecordPython(v);},value);
    else if constexpr(std::is_same_v<T,ImportExtensionValue>)return ExtensionPython(value);
    else return nb::cast(value);
}
template<class T> void ReadPythonField(nb::handle value,T& out) {
    out=T{};
    if constexpr(std::is_base_of_v<RecordFields,T>) {
        if(!nb::isinstance<nb::dict>(value))throw std::invalid_argument("Expected record dictionary.");
        auto dict=nb::dict(nb::borrow<nb::dict>(value));
        out.fields([&](const char* key,auto& field){if(dict.contains(key)){ReadPythonField(dict[key],field);out.include(key);if(nb::isinstance<nb::int_>(dict[key]) && !nb::isinstance<nb::bool_>(dict[key]))out.integerFields.insert(key);dict.attr("pop")(key);}});
        for(const auto& [key,item]:dict)out.extensions.emplace(nb::cast<std::string>(key),ExtensionFromPython(item));
    } else if constexpr(requires {typename T::element_type;}) {
        auto data=std::make_shared<std::remove_const_t<typename T::element_type>>();ReadPythonField(value,*data);out=std::move(data);
    } else if constexpr(requires {typename T::value_type;out.has_value();}) {
        if(value.is_none())out.reset();else{out.emplace();ReadPythonField(value,*out);}
    } else if constexpr(requires {typename T::mapped_type;}) {
        if(!nb::isinstance<nb::dict>(value))throw std::invalid_argument("Expected metadata dictionary.");
        for(const auto& [key,item]:nb::borrow<nb::dict>(value))ReadPythonField(item,out[nb::cast<std::string>(key)]);
    } else if constexpr(requires {typename T::value_type;out.push_back(typename T::value_type{});} && !std::is_same_v<T,std::string>) {
        for(auto item:nb::borrow<nb::iterable>(value)){typename T::value_type element{};ReadPythonField(item,element);out.push_back(std::move(element));}
    } else if constexpr(std::is_same_v<T,HistoricalSource>) {
        if(nb::isinstance<nb::str>(value))out=nb::cast<std::string>(value);
        else {HistoricalMeasurementSource source;ReadPythonField(value,source);out=std::move(source);}
    } else if constexpr(std::is_same_v<T,sst::plotlab::MetadataValue>) {
        if(nb::isinstance<nb::str>(value))out=nb::cast<std::string>(value);
        else {const auto v=nb::cast<double>(value);if(!std::isfinite(v))throw std::invalid_argument("Nonfinite metadata.");out=v;}
    } else if constexpr(std::is_same_v<T,ImportExtensionValue>)out=ExtensionFromPython(value);
    else {
        if constexpr(std::is_arithmetic_v<T> && !std::is_same_v<T,bool>)if(nb::isinstance<nb::bool_>(value))throw std::invalid_argument("Boolean is not numeric metadata.");
        out=nb::cast<T>(value);
        if constexpr(std::is_floating_point_v<T>)if(!std::isfinite(out))throw std::invalid_argument("Nonfinite metadata.");
    }
}
template<class T> T RecordFromPython(nb::handle value) {T out;ReadPythonField(value,out);return out;}
}
