#pragma once
#include "Core/IO/TextFileIO.hpp"
#include <sst/plotlab/edges/ImportRecipeJson.hpp>
#include <set>

namespace SST {
inline void SaveMeasurementImportProfiles(const Path& path,const std::map<std::string,sst::plotlab::ImportRecipe>& profiles) {
    using nlohmann::json;
    if(!path.filename().Utf8().ends_with(".plotimport.json"))throw std::invalid_argument("Use a .plotimport.json preset file");
    json bundle={{"format","sst.plotlab.imports"},{"version",1},{"presets",json::object()}};
    for(const auto& [name,recipe]:profiles){if(name!=recipe.name)throw std::invalid_argument("Preset key/name mismatch");bundle["presets"][name]=sst::plotlab::edges::importRecipeJson(recipe);}
    std::string error;if(!TextFileIO::Save(path,bundle.dump(2),error))throw std::runtime_error(error);
}
inline std::map<std::string,sst::plotlab::ImportRecipe> LoadMeasurementImportProfiles(const Path& path) {
    using nlohmann::json;std::string text,error;if(!TextFileIO::Load(path,text,error))throw std::runtime_error(error);
    std::vector<std::set<std::string>> keys;
    const auto bundle=json::parse(text,[&](int,json::parse_event_t event,json& value){
        if(event==json::parse_event_t::object_start)keys.emplace_back();
        if(event==json::parse_event_t::key && !keys.back().insert(value.get<std::string>()).second)throw std::invalid_argument("Duplicate import preset field");
        if(event==json::parse_event_t::object_end)keys.pop_back();return true;
    });
    sst::plotlab::edges::importRecipeKeys(bundle,{"format","version","presets","ui","recipes"});
    if(bundle.at("format")!="sst.plotlab.imports" || !bundle.at("version").is_number_integer() || bundle.at("version")!=1 || !bundle.at("presets").is_object())throw std::invalid_argument("Unsupported import preset schema");
    std::map<std::string,sst::plotlab::ImportRecipe> result;
    for(auto it=bundle.at("presets").begin();it!=bundle.at("presets").end();++it){auto recipe=sst::plotlab::edges::importRecipeFromJson(it.value());if(recipe.name!=it.key())throw std::invalid_argument("Preset key/name mismatch");result.emplace(it.key(),std::move(recipe));}
    if(result.empty())throw std::invalid_argument("Expected named import presets");return result;
}
}
