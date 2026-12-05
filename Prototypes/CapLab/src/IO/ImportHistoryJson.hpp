#pragma once
#include "Storage/ImportData.hpp"

namespace SST::Prototypes::CapLab {
inline nlohmann::json ImportRecordJson(const RecordedImport& r) {
    using Json=nlohmann::json;
    Json request={{"operation","import"},{"path",r.path},{"decimal",std::string(1,r.decimal)},
        {"options",ImportOptionsJson(r.options)},{"measurement_profile",sst::plotlab::edges::importRecipeJson(r.recipe)},
        {"confirm_metadata_conflicts",r.confirmMetadata}};
    if(r.temperatureK)request["temperature_override_K"]=*r.temperatureK;
    if(r.targetSample)request["target_sample_id"]=r.targetSample;
    if(!r.targetSampleName.empty())request["target_sample_name"]=r.targetSampleName;
    if(r.refreshMeasurement) {request["operation"]="reimport";request["measurement_id"]=r.refreshMeasurement;request["replace_local"]=r.replaceLocal;request["accept_grid"]=r.acceptGrid;}
    return request;
}
inline RecordedImport ImportRecordFromJson(const nlohmann::json& j) {
    RecordedImport r;r.path=j.at("path");r.options=ImportOptionsFromJson(j.at("options"));
    const auto decimal=j.at("decimal").get<std::string>();if(decimal!="." && decimal!=",")throw std::invalid_argument("Invalid recorded import decimal.");r.decimal=decimal[0];
    r.recipe=sst::plotlab::edges::importRecipeFromJson(j.at("measurement_profile"));r.confirmMetadata=j.value("confirm_metadata_conflicts",false);
    r.targetSample=j.value("target_sample_id",sst::plotlab::Id{});r.targetSampleName=j.value("target_sample_name",std::string{});
    if(j.contains("temperature_override_K"))r.temperatureK=j.at("temperature_override_K").get<double>();
    r.refreshMeasurement=j.value("measurement_id",sst::plotlab::Id{});r.replaceLocal=j.value("replace_local",false);r.acceptGrid=j.value("accept_grid",false);
    return r;
}
}
