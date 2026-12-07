#pragma once
#include <map>
#include <optional>
#include <set>
#include <string>
#include <variant>
#include <vector>
#include <cstdint>
#include <cstddef>
#include <type_traits>

namespace SST::Prototypes::CapLab {
// Unknown instrument fields remain lossless without a JSON DOM in the domain model.
struct ImportExtensionValue {
    using Array=std::vector<ImportExtensionValue>;
    using Object=std::map<std::string,ImportExtensionValue>;
    std::variant<std::monostate,bool,std::int64_t,std::uint64_t,double,std::string,Array,Object> value;
    bool operator==(const ImportExtensionValue&) const = default;
    std::size_t storedBytes() const {
        return sizeof(*this)+std::visit([](const auto& v)->std::size_t {
            using T=std::decay_t<decltype(v)>;
            if constexpr(std::is_same_v<T,std::string>)return v.capacity();
            else if constexpr(std::is_same_v<T,Array>){std::size_t bytes=v.capacity()*sizeof(ImportExtensionValue);for(const auto& item:v)bytes+=item.storedBytes();return bytes;}
            else if constexpr(std::is_same_v<T,Object>){std::size_t bytes=0;for(const auto& [key,item]:v)bytes+=64+key.capacity()+item.storedBytes();return bytes;}
            else return 0;
        },value);
    }
};
struct ImportVariableRule {
    std::string name,source="stem";
    int tokenIndex=-1,substringStart=0,substringLength=-1;
    bool operator==(const ImportVariableRule&) const = default;
};
struct MeasurementImportOptions {
    MeasurementImportOptions() = default;
    std::optional<std::string> profile,baseDir,asProfile,imaginarySign,amplitudeDefinition,biasDefinition,variableDelimiter;
    std::optional<double> areaM2,temperatureK,frequencyHz,biasV;
    std::optional<bool> constantMaximumVoltage,useMetadataCandidates;
    std::optional<std::vector<int>> excludeRows;
    std::optional<std::map<std::string,int>> mapping;
    std::optional<std::map<std::string,std::string>> units,metadataRules;
    std::optional<std::vector<ImportVariableRule>> customVariables;
    std::map<std::string,ImportExtensionValue> extensions;
    std::set<std::string> nullFields;
    bool operator==(const MeasurementImportOptions&) const = default;
    bool empty() const {return *this==MeasurementImportOptions{};}
    std::size_t storedBytes() const {
        std::size_t bytes=sizeof(*this);
        for(const auto* text:{&profile,&baseDir,&asProfile,&imaginarySign,&amplitudeDefinition,&biasDefinition,&variableDelimiter})if(*text)bytes+=(*text)->capacity();
        if(excludeRows)bytes+=excludeRows->capacity()*sizeof(int);
        if(mapping)for(const auto& [key,value]:*mapping)bytes+=64+key.capacity()+sizeof(value);
        for(const auto* fields:{&units,&metadataRules})if(*fields)for(const auto& [key,value]:**fields)bytes+=64+key.capacity()+value.capacity();
        if(customVariables){bytes+=customVariables->capacity()*sizeof(ImportVariableRule);for(const auto& r:*customVariables)bytes+=r.name.capacity()+r.source.capacity();}
        for(const auto& [key,value]:extensions)bytes+=64+key.capacity()+value.storedBytes();
        for(const auto& key:nullFields)bytes+=64+key.capacity();return bytes;
    }
};
}
