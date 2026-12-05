#pragma once
#include "Domain/CapLabBundleImport.hpp"
#include "Domain/CapLabAnalysis.hpp"
#include "Storage/ImportDiff.hpp"
namespace SST::Prototypes::CapLab {
inline Json SourceMetadata(const Project &p, pl::Id id) {
    (void)AnalysisMeasurement(p,id);
    const auto &source=std::get<pl::Worksheet>(p.engine->object(id).data).source;
    const auto &fields=p.sources.at(id);
    if (fields.provenance) return *fields.provenance;
    return {{"source",source.at("path")},{"sha256",source.at("sha256")},{"profile",source.at("profile")},
        {"decimal",source.at("decimal")},{"temperature_K",Nullable(fields.temperatures.at("temperature_K"))}};
}
inline void ConfirmMetadata(const ImportData &preview, bool confirmed) {
    auto check=[&](const ImportedMeasurement &m) {
        for(const auto& f:m.metadataFields)if(f.status==pl::MetadataStatus::Conflict && !confirmed)throw std::runtime_error("Resolve metadata conflicts before importing.");
        if(!confirmed)for(const auto& conflict:m.metadata.value("metadata_conflicts",Json::array())) {
            auto field=std::find_if(m.metadataFields.begin(),m.metadataFields.end(),[&](const auto& f){return f.name==conflict.at("field").get<std::string>();});
            if(field==m.metadataFields.end() || field->status!=pl::MetadataStatus::Confirmed)throw std::runtime_error("Confirm metadata conflicts before importing.");
        }
        for(const auto& rule:preview.recipe.variables)if(rule.required) {
            const auto field=std::find_if(m.metadataFields.begin(),m.metadataFields.end(),[&](const auto& f){return f.name==rule.field;});
            if(field==m.metadataFields.end() || field->status==pl::MetadataStatus::Missing)throw std::runtime_error("Required metadata missing: "+rule.field);
        }
    };
    if(preview.bundle) {for(const auto& sample:preview.samples)for(const auto& m:sample.measurements)check(m);}
    else check(preview.measurement);
}
inline ImportData ReviewedImport(ImportData preview, bool confirmed) {
    ConfirmMetadata(preview,confirmed);
    auto record=[&](ImportedMeasurement& m) {
        if(!confirmed)return;
        for(const auto& conflict:m.metadata.value("metadata_conflicts",Json::array())) {
            const auto key=conflict.at("field").get<std::string>();
            auto field=std::find_if(m.metadataFields.begin(),m.metadataFields.end(),[&](const auto& f){return f.name==key;});
            if(field==m.metadataFields.end()){m.metadataFields.push_back({key,{}});field=std::prev(m.metadataFields.end());}
            if(m.metadata.contains(key) && !m.metadata.at(key).is_null()) {
                const auto& value=m.metadata.at(key);field->value=value.is_number()?pl::MetadataValue{value.get<double>()}:pl::MetadataValue{value.get<std::string>()};
                field->status=pl::MetadataStatus::Confirmed;field->resolution="Reviewed: use the parser's confirmed/header value";
                const auto path=m.metadata.value("source",std::string{});
                std::erase_if(preview.recipe.resolutions,[&](const auto& v){return v.path==path && v.field==key;});
                preview.recipe.resolutions.push_back({path,key,{},field->resolution,field->value});
            }
        }
    };
    if(preview.bundle)for(auto& sample:preview.samples)for(auto& m:sample.measurements)record(m);else record(preview.measurement);
    return preview;
}
inline ImportSourceDiff ReplaceMeasurement(Project &p, pl::Id id, const ImportData &preview) {
    if (preview.samples.size()!=1 || !preview.metadata.at("historical").empty())
        throw std::runtime_error("Re-import requires one source sample, without historical results.");
    auto old=AnalysisMeasurement(p,id);
    const auto origin=SourceMetadata(p,id);
    std::vector<pl::Id> legacyColumns;
    for (const auto &s:p.sweeps) if (s.id==id) {
        legacyColumns={s.frequency,s.capacitance,s.resistance};
        for (auto cid:p.engine->children(id)) if (std::find(legacyColumns.begin(),legacyColumns.end(),cid)==legacyColumns.end()) {
            const auto &object=p.engine->object(cid);
            if (const auto *column=std::get_if<pl::Column>(&object.data)) {
                legacyColumns.push_back(cid); old.metadata["names"].push_back(object.name); old.metadata["units"].push_back(column->units);
                old.columns.emplace_back(p.engine->objects().at(cid),&std::get<std::vector<double>>(column->values));
            }
        }
    }
    const auto &items=preview.samples.at(0).measurements;
    const auto block=origin.value("block_index",std::size_t{0});
    if (block>=items.size()) throw std::runtime_error("Source block no longer exists.");
    const auto &imported=items.at(block);
    const auto &m=imported.metadata;
    ImportSourceDiff diff;diff.measurementId=id;diff.oldRows=old.columns.at(0)->size();diff.newRows=imported.columns.at(0)->size();
    diff.oldSha256=origin.at("sha256");diff.newSha256=m.at("sha256");diff.names=m.at("names").get<std::vector<std::string>>();diff.units=m.at("units").get<std::vector<std::string>>();
    if (m.at("kind")!=old.metadata.at("kind") || m.at("variant")!=old.metadata.at("variant") || m.at("names")!=old.metadata.at("names") || m.at("units")!=old.metadata.at("units"))
        {diff.changes.schemaChanged=true;diff.changes.canApply=false;diff.changes.notes.push_back("Schema changed; import as a new measurement.");return diff;}
    const auto& baseline=p.sources.at(id).importColumns;
    for(std::size_t c=0;c<old.columns.size();++c) {
        if(c<baseline.size() && *baseline[c]!=*old.columns[c]){diff.changes.localEdits=true;++diff.changes.localColumns;}
        for(std::size_t r=0;r<std::max(old.columns[c]->size(),imported.columns[c]->size());++r) {
            const auto before=r<old.columns[c]->size()?std::optional<pl::CellValue>{old.columns[c]->at(r)}:std::nullopt;
            const auto after=r<imported.columns[c]->size()?std::optional<pl::CellValue>{imported.columns[c]->at(r)}:std::nullopt;
            if(before!=after){++diff.changes.changedCells;if(diff.changes.cells.size()<32)diff.changes.cells.push_back({r,c,before,after});}
        }
    }
    for(const auto* key:{"temperature_K","frequency_Hz","bias_V"})if(origin.value(key,Json(nullptr))!=m.value(key,Json(nullptr)))diff.changes.metadataChanged=true;
    if(!m.value("metadata_conflicts",Json::array()).empty())diff.changes.metadataChanged=true;
    diff.changes.unchanged=diff.oldSha256==diff.newSha256 && !diff.changes.changedCells && !diff.changes.metadataChanged && !diff.changes.localEdits;
    if(diff.changes.unchanged)return diff;
    auto table=MeasurementTable(imported);
    auto object=p.engine->object(id);
    auto &sheet=std::get<pl::Worksheet>(object.data);
    auto fields=imported.metadataFields;
    for(const auto& field:sheet.importMetadata)
        if(std::none_of(fields.begin(),fields.end(),[&](const auto& fresh){return fresh.name==field.name;}))fields.push_back(field);
    sheet.importMetadata=std::move(fields);
    const bool gridChanged=old.metadata.at("source_rows")!=m.at("source_rows") || *old.columns.at(0)!=*imported.columns.at(0);
    diff.changes.gridChanged=gridChanged;
    if (gridChanged) {
        sheet.rows.clear();
        for (std::size_t i=0;i<m.at("source_rows").size();++i) sheet.rows.push_back(p.engine->reserveId());
        sheet.masks.clear(); sheet.filters.clear(); sheet.filterFileText.clear(); sheet.fileFilters.clear(); sheet.visibleRows.clear();
    }
    auto meta=m; meta.erase("columns");
    for(const auto& [key,value]:origin.items())if(key!="columns" && !meta.contains(key))meta[key]=value;
    for(const auto& item:p.measurements)if(item.at("id")==id)
        for(const auto& [key,value]:item.at("metadata").items())if(!m.contains(key))meta[key]=value;
    meta["normalization_area_m2"]=origin.value("normalization_area_m2",old.metadata.at("area_m2"));
    for (auto key:{"groups","sweep_segments"}) if (meta.contains(key)) for (auto &group:meta[key]) {
        Json rows=Json::array(); for (const auto &r:group.at("rows")) rows.push_back(sheet.rows.at(r.get<std::size_t>()));
        group.erase("rows"); group["row_ids"]=std::move(rows);
    }
    p.sources[id]=WorksheetSource{};
    p.sources[id].provenance=std::make_shared<const Json>(meta);
    p.sources[id].sourceColumns=imported.sourceColumns;
    p.sources[id].measurementSourceColumns=imported.sourceColumns;
    p.sources[id].importColumns=imported.columns;
    p.sources[id].parserOptions=imported.parserOptions;p.sources[id].profile=m.at("profile").get<std::string>();p.sources[id].decimal=m.value("decimal",std::string("."))[0];
    if(preview.recipe!=pl::ImportRecipe{})p.sources[id].measurementProfile=preview.recipe;
    sheet.source=table.source;
    std::vector<pl::Id> columns;
    for (const auto &item:p.measurements) if (item.at("id")==id) columns=item.at("columns").get<std::vector<pl::Id>>();
    if (columns.empty()) columns=legacyColumns;
    std::vector<pl::Object> objects{std::move(object)};
    for (std::size_t i=0;i<columns.size();++i) {
        auto column=p.engine->object(columns[i]);
        column.name=table.names[i]; column.data=table.columns[i]; objects.push_back(std::move(column));
    }
    auto label=[](const Json &source, const Json &temperature) {
        auto name=Path::FromResolved(std::filesystem::u8path(source.get<std::string>()).stem()).Utf8();
        if (!temperature.is_null()) name+=", T = "+temperature.dump()+" K";
        return name;
    };
    const auto oldLabel=label(origin.at("source"),old.metadata.at("temperature_K")), newLabel=label(m.at("source"),m.at("temperature_K"));
    if (oldLabel!=newLabel) for (const auto &[key,value]:p.engine->objects())
        if (const auto *plot=std::get_if<pl::Plot>(&value->data); plot && plot->worksheet==id && plot->x==columns[0] && plot->y==columns[1] && value->name==oldLabel) {
            auto object=*value; object.name=newLabel; objects.push_back(std::move(object));
        }
    p.engine->change("Re-import measurement",std::move(objects)).apply(*p.engine);
    bool found=false;
    for (auto &item:p.measurements) if (item.at("id")==id) {item["metadata"]=meta; found=true;}
    if (!found) {
        p.measurements.push_back({{"id",id},{"sample_id",old.metadata.at("sample_id")},{"columns",columns},{"metadata",meta}});
        std::erase_if(p.sweeps,[&](const auto &s) {return s.id==id;});
    }
    if (gridChanged) {
        // Changed grids never silently bind approved defect points to different rows.
        for (auto &d:p.defects) for (auto &point:d.at("points")) if (point.at("measurement_id")==id) {
            point["previous_measurement_id"]=id; point["previous_row_id"]=point.at("row_id");
            point["measurement_id"]=nullptr; point["row_id"]=nullptr; point["enabled"]=false;
            point["origin"]="reimport_unresolved";
        }
        std::function<void(Json&)> unresolve=[&](Json &v) {
            if (v.is_array()) {for (auto &item:v) unresolve(item);}
            else if (v.is_object()) {
                if (v.value("measurement_id",Json(nullptr))==id && v.contains("row_id")) {v["row_id"]=nullptr; v["reference_status"]="unresolved";}
                for (auto &[key,item]:v.items()) unresolve(item);
            }
        };
        unresolve(p.historical);
    }
    RefreshAnalyses(p); Validate(p);
    return diff;
}
inline void RelinkSource(Project &p, pl::Id id, const ImportData &imported) {
    const auto& preview=imported.metadata;
    const auto origin=SourceMetadata(p,id);
    if (preview.at("sha256")!=origin.at("sha256")) throw std::runtime_error("Relink requires the same source hash; use re-import for changed data.");
    const auto old=origin.at("source"), replacement=preview.at("source");
    std::function<void(Json&)> relink=[&](Json &v) {
        if (v.is_array()) {for (auto &item:v) relink(item);}
        else if (v.is_object()) {
            if (v.contains("source") && v.at("source")==old) v["source"]=replacement;
            for (auto &[key,item]:v.items()) relink(item);
        }
    };
    for (auto &m:p.measurements) relink(m["metadata"]);
    relink(p.analyses); relink(p.imports); relink(p.historical); relink(p.comparisons);
    for (auto &[record,inputs]:p.analysisInputs) for (auto &input:inputs) relink(input.metadata);
    std::vector<pl::Object> objects;
    for (const auto &[key,value]:p.engine->objects()) if (const auto *sheet=std::get_if<pl::Worksheet>(&value->data)) {
        auto object=*value; auto &source=std::get<pl::Worksheet>(object.data).source;
        if (auto found=p.sources.find(key); found!=p.sources.end() && found->second.provenance) {
            auto meta=*found->second.provenance; relink(meta);
            found->second.provenance=std::make_shared<const Json>(std::move(meta));
            if (found->second.encoded) {
                auto encoded=*found->second.encoded; encoded.erase("provenance");
                found->second.encoded=std::make_shared<const pl::Parameters>(std::move(encoded));
            }
        }
        if (source.contains("path") && source.at("path")==old.get<std::string>()) source["path"]=replacement.get<std::string>();
        if (source!=sheet->source) objects.push_back(std::move(object));
    }
    if (!objects.empty()) p.engine->change("Relink source",std::move(objects)).apply(*p.engine);
    Validate(p);
}
}
