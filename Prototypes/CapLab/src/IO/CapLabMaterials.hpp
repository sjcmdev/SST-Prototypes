#pragma once
#include "Storage/AnalysisRecord.hpp"
#include "Core/Platform/ProcessRunner.hpp"
#include <nlohmann/json.hpp>
#include <fstream>

namespace SST::Prototypes::CapLab {
inline std::filesystem::path MaterialDataPath(const char* name="caplab-materials.json") {
    const auto executable=Platform::CurrentExecutablePath();
    if(executable) {
        const auto local=executable.Value().parent_path().Join(name);
        if(std::filesystem::exists(local.Native()))return local.Native();
    }
    return std::filesystem::path(SST_CAPLAB_MATERIALS_JSON).parent_path()/name;
}
inline AnalysisMaterial ReadCapLabCompatMaterial() {
    std::ifstream input(MaterialDataPath("caplab-propho-compat.json"));
    if(!input)throw std::runtime_error("Missing sourced material data file");
    nlohmann::json data;input>>data; // Explicit material file edge.
    AnalysisMaterial mat;mat.name="ProPho-compat";mat.eps_r=data.at("eps_r").at("value");mat.source=data.at("eps_r").at("source");
    mat.N_ref_m3=data.at("N_ref_m3").at("value").get<double>();mat.reference_source=data.at("N_ref_m3").at("source").get<std::string>();mat.reference_band="compat";
    if(!std::isfinite(mat.eps_r) || mat.eps_r<=0 || !std::isfinite(*mat.N_ref_m3) || *mat.N_ref_m3<=0)throw std::runtime_error("Invalid sourced material values");
    mat.present={"name","eps_r","source","N_ref_m3","reference_source","reference_band"};return mat;
}
}
