#pragma once
#include "NativeGraph.hpp"
#include <nlohmann/json.hpp>
#include <limits>

namespace SST {
// Only project/default file adapters call these functions.
inline nlohmann::json EncodeNativeGraph(const NativeGraphState& s) {
    return {{"ranges",{s.ranges.minX,s.ranges.maxX,s.ranges.minY,s.ranges.maxY}},{"flags",s.flags},
        {"x_flags",s.xFlags},{"y_flags",s.yFlags},{"x_scale",s.xScale},{"y_scale",s.yScale},
        {"legend_flags",s.legendFlags},{"legend_location",s.legendLocation},{"visibility",s.visibility},{"saved",s.saved}};
}
inline NativeGraphState DecodeNativeGraph(const nlohmann::json& j) {
    const auto integer=[&](const char* key,int maximum=std::numeric_limits<int>::max()) {
        const auto& value=j.at(key);
        if(!value.is_number_integer() || value<0 || value>maximum)throw std::invalid_argument("Invalid native graph integer option");
        return value.get<int>();
    };
    if(!j.at("ranges").is_array() || j.at("ranges").size()!=4)throw std::invalid_argument("Invalid saved graph range");
    for(const auto& value:j.at("ranges"))if(!value.is_number())throw std::invalid_argument("Invalid saved graph range");
    NativeGraphState s;const auto b=j.at("ranges").get<std::array<double,4>>();
    for(auto v:b)if(!std::isfinite(v))throw std::invalid_argument("Invalid saved graph range");
    if(b[0]>=b[1] || b[2]>=b[3])throw std::invalid_argument("Invalid saved graph range");
    s.ranges={b[0],b[1],b[2],b[3]};s.flags=integer("flags");s.xFlags=integer("x_flags");s.yFlags=integer("y_flags");
    s.xScale=integer("x_scale",3);s.yScale=integer("y_scale",3);s.legendFlags=integer("legend_flags");s.legendLocation=integer("legend_location",15);
    if((s.legendLocation & 3)==3 || (s.legendLocation & 12)==12)
        throw std::invalid_argument("Invalid native graph options");
    s.visibility=j.at("visibility").get<std::map<std::string,bool>>();s.saved=j.at("saved");return s;
}
inline void to_json(nlohmann::json& j,const NativeGraphState& state) { j=EncodeNativeGraph(state); }
inline void from_json(const nlohmann::json& j,NativeGraphState& state) { state=DecodeNativeGraph(j); }
}
