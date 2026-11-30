#pragma once
#include <array>
#include <string>
#include <optional>
#include <cstdio>
#include <cmath>
namespace SST {
using PlotColour = std::array<float,4>;
inline std::optional<PlotColour> ReadPlotColour(const std::string& text) {
    PlotColour colour{0,0,0,1};
    if(std::sscanf(text.c_str(),"%f,%f,%f,%f",&colour[0],&colour[1],&colour[2],&colour[3])<3)return {};
    for(float v:colour)if(!std::isfinite(v) || v<0 || v>1)return {};
    return colour;
}
inline std::string WritePlotColour(const PlotColour& colour) {
    char buffer[96]{};
    std::snprintf(buffer,sizeof(buffer),"%.6g,%.6g,%.6g,%.6g",colour[0],colour[1],colour[2],colour[3]);
    return buffer;
}
}
