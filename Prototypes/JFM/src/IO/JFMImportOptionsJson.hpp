#pragma once
#include "Domain/JFMTypes.hpp"
#include <sst/plotlab/edges/ImportRecipeJson.hpp>

namespace SST::Prototypes::JFM::ImportEdge {
using Json=nlohmann::json;
inline Json Options(const JFMImportOptions& o) {
    Json value={{"parser",o.parser},{"name_pattern",o.namePattern},{"short_name_pattern",o.shortNamePattern},
        {"variable_delimiter",o.variableDelimiter},{"delimiter",o.delimiter},{"decimal_separator",o.decimalSeparator},
        {"temperature_extraction",o.temperatureExtraction},{"series_layout",o.seriesLayout},{"split_forward_reverse",o.splitForwardReverse},
        {"series_temperatures_K",o.seriesTemperaturesK},{"custom_script_path",o.customScriptPath},{"custom_variables",Json::array()}};
    for(const auto& r:o.customVariables)value["custom_variables"].push_back({{"name",r.name},{"source",r.source},{"token_index",r.tokenIndex},{"substring_start",r.substringStart},{"substring_length",r.substringLength}});
    if(o.measurementProfile)value["measurement_profile"]=sst::plotlab::edges::importRecipeJson(*o.measurementProfile);
    return value;
}
inline JFMImportOptions Options(const Json& value) {
    if(!value.is_object())throw std::invalid_argument("JFM import options must be an object.");
    JFMImportOptions o;
    o.parser=value.value("parser",o.parser);o.namePattern=value.value("name_pattern",o.namePattern);o.shortNamePattern=value.value("short_name_pattern",o.shortNamePattern);
    o.variableDelimiter=value.value("variable_delimiter",o.variableDelimiter);o.delimiter=value.value("delimiter",o.delimiter);o.decimalSeparator=value.value("decimal_separator",o.decimalSeparator);
    o.temperatureExtraction=value.value("temperature_extraction",o.temperatureExtraction);o.seriesLayout=value.value("series_layout",o.seriesLayout);o.splitForwardReverse=value.value("split_forward_reverse",o.splitForwardReverse);
    o.seriesTemperaturesK=value.value("series_temperatures_K",o.seriesTemperaturesK);o.customScriptPath=value.value("custom_script_path",o.customScriptPath);
    for(const auto& r:value.value("custom_variables",Json::array()))o.customVariables.push_back({r.at("name"),r.value("source",std::string("stem")),r.value("token_index",-1),r.value("substring_start",0),r.value("substring_length",-1)});
    if(value.contains("measurement_profile"))o.measurementProfile=sst::plotlab::edges::importRecipeFromJson(value.at("measurement_profile"));
    return o;
}
inline Json Record(const JFMRecordedImport& record) {
    if(!record.reimportIds.empty())return {{"selection",record.reimportIds},{"replace_local",record.replaceLocal},{"accept_grid",record.acceptGrid},{"as_new",record.asNew},{"preview_only",false}};
    Json paths=Json::array();for(const auto& p:record.paths)paths.push_back(p.Utf8());
    return {{"paths",paths},{"options",Options(record.options)},{"target_series_id",record.targetSeriesId},
        {"series_name",record.seriesName},{"group_path",record.groupPath},{"target_group_id",record.targetGroupId}};
}
inline JFMRecordedImport Record(const Json& value) {
    JFMRecordedImport r;
    if(value.contains("selection")) {r.reimportIds=value.at("selection").get<std::vector<CharacteristicId>>();r.replaceLocal=value.value("replace_local",false);r.acceptGrid=value.value("accept_grid",false);r.asNew=value.value("as_new",false);return r;}
    for(const auto& path:value.at("paths"))r.paths.emplace_back(path.get<std::string>());
    r.options=Options(value.at("options"));r.targetSeriesId=value.value("target_series_id",std::string{});r.seriesName=value.value("series_name",std::string{});
    r.groupPath=value.value("group_path",std::vector<std::string>{});r.targetGroupId=value.value("target_group_id",std::string{});return r;
}
}
