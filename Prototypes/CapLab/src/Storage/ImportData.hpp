#pragma once
#include <nlohmann/json.hpp>
#include "IO/MeasurementMetadataJson.hpp"
#include "Storage/ImportOptions.hpp"
#include "IO/ImportOptionsJson.hpp"
#include "IO/SampleMetadataJson.hpp"
#include "IO/SourceColumnDataJson.hpp"
#include <sst/plotlab/ImportWorkflow.hpp>
#include <sst/plotlab/edges/ImportMetadataJson.hpp>
#include <sst/plotlab/edges/ImportRecipeJson.hpp>
#include <memory>
#include <vector>
#include <limits>
#include <cmath>

namespace SST::Prototypes::CapLab {
// Numeric buffers cross the binding/workflow boundary once and remain immutable.
struct ImportedMeasurement {
    ImportedMeasurement() = default;
    ImportedMeasurement(nlohmann::json);
    MeasurementMetadata metadata;
    std::shared_ptr<const SourceColumnData> sourceColumns;
    std::optional<MeasurementImportOptions> parserOptions;
    std::vector<sst::plotlab::MetadataField> metadataFields;
    std::vector<std::shared_ptr<const std::vector<double>>> columns;
};
struct ImportedSample {
    std::string name;
    std::optional<double> areaM2;
    SampleMetadata metadata, extensions;
    std::vector<ImportedMeasurement> measurements;
};
struct ImportData {
    ImportData() = default;
    ImportData(nlohmann::json);
    ImportProvenance metadata;
    std::vector<ImportedSample> samples;
    ImportedMeasurement measurement;
    bool bundle = false, fullyValidated = true;
    std::string path, fingerprint;
    std::vector<sst::plotlab::ImportFileFingerprint> constituentFiles;
    sst::plotlab::ImportRecipe recipe;
};
struct RecordedImport {
    std::string path,targetSampleName;
    char decimal='.';
    MeasurementImportOptions options;
    sst::plotlab::ImportRecipe recipe;
    std::optional<double> temperatureK;
    sst::plotlab::Id targetSample=0;
    bool confirmMetadata=false;
    sst::plotlab::Id refreshMeasurement=0;
    bool replaceLocal=false,acceptGrid=false;
};
// File/Python compatibility codecs. Production parsers construct ImportData at the binding edge.
inline ImportedSample ImportSampleFromJson(const nlohmann::json& value) {
    ImportedSample result;
    result.name=value.at("name").get<std::string>();
    if(!value.at("area_m2").is_null())result.areaM2=value.at("area_m2").get<double>();
    result.metadata=SampleMetadataFromJson(value.at("metadata"));
    for(const auto& [key,item]:value.items())
        if(key!="name" && key!="area_m2" && key!="metadata" && key!="measurements")result.extensions.emplace(key,ImportExtensionFromJson(item));
    return result;
}
inline ImportedMeasurement ImportMeasurementFromJson(nlohmann::json value) {
    ImportedMeasurement result;
    result.sourceColumns=SourceColumnsFromJson(value);
    value.erase("source_columns");value.erase("source_column_rows");
    if(value.contains("parser_options")){result.parserOptions=ImportOptionsFromJson(value.at("parser_options"));value.erase("parser_options");}
    if(value.contains("shared_metadata")){result.metadataFields=sst::plotlab::edges::metadataFromJson(value.at("shared_metadata"));value.erase("shared_metadata");}
    for (const auto& column:value.value("columns",nlohmann::json::array())) {
        std::vector<double> numbers; numbers.reserve(column.size());
        for(const auto& v:column)numbers.push_back(v.is_null()?std::numeric_limits<double>::quiet_NaN():v.get<double>());
        result.columns.push_back(std::make_shared<const std::vector<double>>(std::move(numbers)));
    }
    value.erase("columns");result.metadata=MeasurementMetadataFromJson(value);return result;
}
inline ImportData ImportDataFromJson(nlohmann::json value) {
    ImportData result;
    if(value.contains("shared_profile")){result.recipe=sst::plotlab::edges::importRecipeFromJson(value.at("shared_profile"));value.erase("shared_profile");}
    if(value.contains("prepared_source")){const auto& source=value.at("prepared_source");result.path=source.at("path");result.fingerprint=source.at("fingerprint");
        for(const auto& file:source.value("files",nlohmann::json::array()))result.constituentFiles.push_back({file.at("path"),file.at("fingerprint")});value.erase("prepared_source");}
    result.bundle=value.contains("samples");
    if(result.bundle) {
        for(auto& s:value.at("samples")) {
            auto sample=ImportSampleFromJson(s);
            for(auto& m:s.at("measurements"))sample.measurements.push_back(ImportMeasurementFromJson(std::move(m)));
            result.samples.push_back(std::move(sample));
        }
        value.erase("samples");ReadRecordField(value,result.metadata);
    } else {result.measurement=ImportMeasurementFromJson(std::move(value));}
    return result;
}
inline ImportedMeasurement::ImportedMeasurement(nlohmann::json value) : ImportedMeasurement(ImportMeasurementFromJson(std::move(value))) {}
inline ImportData::ImportData(nlohmann::json value) : ImportData(ImportDataFromJson(std::move(value))) {}
inline nlohmann::json ImportMeasurementJson(const ImportedMeasurement& value) {
    auto result=MeasurementMetadataJson(value.metadata);if(value.parserOptions)result["parser_options"]=ImportOptionsJson(*value.parserOptions);if(!value.metadataFields.empty())result["shared_metadata"]=sst::plotlab::edges::metadataJson(value.metadataFields);result["columns"]=nlohmann::json::array();
    WriteSourceColumns(result,value.sourceColumns);
    for(const auto& column:value.columns) {
        auto numbers=nlohmann::json::array();for(double n:*column)numbers.push_back(std::isfinite(n)?nlohmann::json(n):nlohmann::json(nullptr));
        result["columns"].push_back(std::move(numbers));
    }
    return result;
}
inline nlohmann::json ImportDataJson(const ImportData& value) {
    auto result=value.bundle?RecordFieldJson(value.metadata):ImportMeasurementJson(value.measurement);
    if(value.recipe!=sst::plotlab::ImportRecipe{})result["shared_profile"]=sst::plotlab::edges::importRecipeJson(value.recipe);
    if(!value.path.empty()) {
        result["prepared_source"]={{"path",value.path},{"fingerprint",value.fingerprint}};
        for(const auto& file:value.constituentFiles)result["prepared_source"]["files"].push_back({{"path",file.path},{"fingerprint",file.fingerprint}});
    }
    if(!value.bundle)return result;
    result["samples"]=nlohmann::json::array();
    for(const auto& s:value.samples) {
        auto sample=SampleMetadataJson(s.extensions);sample["name"]=s.name;
        sample["area_m2"]=s.areaM2?nlohmann::json(*s.areaM2):nlohmann::json(nullptr);
        sample["metadata"]=SampleMetadataJson(s.metadata);sample["measurements"]=nlohmann::json::array();
        for(const auto& m:s.measurements)sample["measurements"].push_back(ImportMeasurementJson(m));
        result["samples"].push_back(std::move(sample));
    }
    return result;
}
}
