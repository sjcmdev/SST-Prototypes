#pragma once
#include "Domain/JFMTypes.hpp"
#include <yaml-cpp/yaml.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace SST::Prototypes::JFM {
// Persistence edge shared by the standalone manifest and directory bundle.
inline YAML::Node JFMDeterminabilityNode(const JFMDeterminability& value) {
    YAML::Node node;
    node["parameter_names"]=value.parameterNames;node["singular_values"]=value.singularValues;
    node["weakest_directions"]=value.weakestDirections;
    node["screening_ms"]=value.screeningMilliseconds;node["profile_ms"]=value.profileMilliseconds;
    node["profile_solves"]=value.profileSolves;node["minimum_profile_delta"]=value.minimumProfileDelta;
    node["adopted_lower_minima"]=value.adoptedLowerMinima;
    if(value.shuntSum)node["shunt_sum"]=*value.shuntSum;
    if(value.shuntSumStandardError)node["shunt_sum_standard_error"]=*value.shuntSumStandardError;
    for(const auto& [name,p]:value.parameters) {
        auto entry=node["parameters"][name];
        entry["class"]=static_cast<int>(p.classification);entry["reason"]=p.reason;
        entry["fixed"]=p.fixed;entry["profiled"]=p.profiled;entry["conductance"]=p.conductance;
        entry["confidence"]=p.confidence;entry["delta_chi_squared"]=p.deltaChiSquared;
        entry["nuisance_boundary"]=p.nuisanceBoundary;
        if(p.profileInterval68)entry["profile_interval68"]=std::vector<double>(p.profileInterval68->begin(),p.profileInterval68->end());
        if(p.profileInterval95)entry["profile_interval95"]=std::vector<double>(p.profileInterval95->begin(),p.profileInterval95->end());
        entry["coupling_partners"]=p.couplingPartners;
        if(p.relativeCrb)entry["relative_crb"]=*p.relativeCrb;
        if(p.lower)entry["lower"]=*p.lower;
        if(p.upper)entry["upper"]=*p.upper;
        if(p.bound95Lower)entry["bound95_lower"]=*p.bound95Lower;
        if(p.bound95Upper)entry["bound95_upper"]=*p.bound95Upper;
    }
    return node;
}
inline JFMDeterminability ReadJFMDeterminability(const YAML::Node& node) {
    JFMDeterminability out;
    if(!node || node.IsNull())return out;
    if(!node.IsMap())throw std::runtime_error("Invalid determinability map.");
    if(node["parameter_names"])out.parameterNames=node["parameter_names"].as<std::vector<std::string>>();
    if(node["singular_values"])out.singularValues=node["singular_values"].as<std::vector<double>>();
    if(node["weakest_directions"])out.weakestDirections=node["weakest_directions"].as<std::vector<double>>();
    if(out.parameterNames.size()>7 || out.singularValues.size()!=out.parameterNames.size()
        || out.weakestDirections.size()!=std::min<std::size_t>(2,out.parameterNames.size())*out.parameterNames.size()
        || std::any_of(out.singularValues.begin(),out.singularValues.end(),[](double v){return !std::isfinite(v) || v<0;})
        || std::any_of(out.weakestDirections.begin(),out.weakestDirections.end(),[](double v){return !std::isfinite(v);}))
        throw std::runtime_error("Invalid determinability SVD dimensions.");
    auto optional=[](const YAML::Node& n)->std::optional<double> {
        if(!n || n.IsNull())return {};
        const double value=n.as<double>();if(!std::isfinite(value))throw std::runtime_error("Nonfinite determinability value.");return value;
    };
    out.screeningMilliseconds=optional(node["screening_ms"]).value_or(0);
    out.profileMilliseconds=optional(node["profile_ms"]).value_or(0);
    out.minimumProfileDelta=optional(node["minimum_profile_delta"]).value_or(0);
    out.profileSolves=node["profile_solves"]?node["profile_solves"].as<int>():0;
    out.adoptedLowerMinima=node["adopted_lower_minima"]?node["adopted_lower_minima"].as<int>():0;
    out.shuntSum=optional(node["shunt_sum"]);out.shuntSumStandardError=optional(node["shunt_sum_standard_error"]);
    if(out.profileSolves<0 || out.screeningMilliseconds<0 || out.profileMilliseconds<0)throw std::runtime_error("Invalid diagnostic cost.");
    if(node["parameters"])for(const auto& item:node["parameters"]) {
        const auto n=item.second;JFMParameterDeterminability p;
        const int classification=n["class"].as<int>();
        if(classification<0 || classification>3)throw std::runtime_error("Invalid parameter class.");
        p.classification=static_cast<JFMParameterClass>(classification);p.reason=n["reason"].as<std::string>();
        p.fixed=n["fixed"].as<bool>();p.profiled=n["profiled"].as<bool>();p.conductance=n["conductance"].as<bool>();
        p.confidence=n["confidence"].as<double>();p.deltaChiSquared=n["delta_chi_squared"].as<double>();
        p.nuisanceBoundary=n["nuisance_boundary"] && n["nuisance_boundary"].as<bool>();
        const auto interval=[&](const char* key)->std::optional<std::array<double,2>> {
            if(!n[key])return {};
            const auto v=n[key].as<std::vector<double>>();
            if(v.size()!=2 || !std::isfinite(v[0]) || !std::isfinite(v[1]) || v[0]>v[1] || (p.conductance && v[0]<0))
                throw std::runtime_error("Invalid nuisance profile interval.");
            return std::array<double,2>{v[0],v[1]};
        };
        p.profileInterval68=interval("profile_interval68");p.profileInterval95=interval("profile_interval95");
        if(!(p.confidence>0 && p.confidence<1) || !(p.deltaChiSquared>0) || !std::isfinite(p.deltaChiSquared))throw std::runtime_error("Invalid profile confidence.");
        p.relativeCrb=optional(n["relative_crb"]);p.lower=optional(n["lower"]);p.upper=optional(n["upper"]);
        if((p.relativeCrb && *p.relativeCrb<0) || (p.lower && p.upper && *p.lower>*p.upper)
            || (p.conductance && ((p.lower && *p.lower<0) || (p.upper && *p.upper<0))))throw std::runtime_error("Invalid profile interval.");
        p.lowerClosed=p.lower.has_value();p.upperClosed=p.upper.has_value();
        p.bound95Lower=optional(n["bound95_lower"]);p.bound95Upper=optional(n["bound95_upper"]);
        if((p.bound95Lower && *p.bound95Lower<0) || (p.bound95Upper && *p.bound95Upper<0))throw std::runtime_error("Invalid profile bound.");
        if(n["coupling_partners"])p.couplingPartners=n["coupling_partners"].as<std::vector<std::string>>();
        out.parameters.emplace(item.first.as<std::string>(),std::move(p));
    }
    return out;
}
}
