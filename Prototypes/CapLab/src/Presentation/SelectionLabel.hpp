#pragma once
#include "Storage/CapLabDocument.hpp"
#include <cstdio>

namespace SST::Prototypes::CapLab {
inline std::string WithStandardError(std::optional<double> value,std::optional<double> error) {
    if(!value)return "unavailable";
    char number[64];std::snprintf(number,sizeof(number),"%.6g",*value);std::string text=number;
    if(!error)return text+" (SE unavailable)";
    std::snprintf(number,sizeof(number),"%.3g",*error);return text+" +/- "+number+" (SE)";
}

inline std::string MeasurementSourceName(std::string source) {
    // Conversion annotations may contain slashes; they are not part of the filename.
    const auto annotation=source.find(" (Cp/Rp -> C/G)");
    if (annotation!=std::string::npos) source.resize(annotation);
    return Path::FromResolved(std::filesystem::u8path(source).stem()).Utf8();
}
inline std::string SelectionLabel(const Project &p, pl::Id id,
    const char *empty = "none — select") {
    if (!id) return empty;
    for (const auto &s : p.samples) if (s.id == id) {
        for (const auto& m : p.measurements) if (m.sample_id==id) {
            const auto source=m.metadata.source;
            if (source.find(" (Cp/Rp -> C/G)")!=std::string::npos &&
                s.name==Path::FromResolved(std::filesystem::u8path(source).stem()).Utf8())
                return MeasurementSourceName(source);
        }
        return s.name;
    }
    for (const auto &d : p.defects) if (d.id == id) return d.name;
    std::string name;
    std::optional<double> temperature;
    bool integerTemperature=false;
    for (const auto &m : p.measurements) if (m.id == id) {
        const auto &meta = m.metadata;
        name = MeasurementSourceName(meta.source);
        temperature=meta.temperature_K;integerTemperature=meta.integerFields.contains("temperature_K");
        break;
    }
    for (const auto &m : p.sweeps) if (m.id == id) {
        name = p.engine->object(m.sample_id).name;
        const auto& source=std::get<pl::Worksheet>(p.engine->object(m.id).data).source;
        if (const auto path=source.find("path"); path!=source.end() && !path->second.empty())
            name = Path::FromResolved(std::filesystem::u8path(path->second).stem()).Utf8();
        temperature=m.temperature_K;
        break;
    }
    if (name.empty()) return empty;
    if (temperature) name += ", T = " + PhysicalText(temperature,integerTemperature) + " K";
    return name;
}
}
