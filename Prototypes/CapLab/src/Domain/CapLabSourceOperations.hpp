#pragma once
#include "Domain/CapLabBundleImport.hpp"
#include "Domain/CapLabAnalysis.hpp"
#include "Storage/ImportDiff.hpp"
namespace SST::Prototypes::CapLab {
inline MeasurementMetadata SourceMetadata(const Project &p, pl::Id id) {
    (void)AnalysisMeasurement(p,id);
    const auto &source=std::get<pl::Worksheet>(p.engine->object(id).data).source;
    const auto &fields=p.sources.at(id);
    if (fields.provenance) return *fields.provenance;
    MeasurementMetadata value;value.source=source.at("path");value.sha256=source.at("sha256");value.profile=source.at("profile");
    value.decimal=source.at("decimal");value.temperature_K=fields.temperatures.at("temperature_K");
    value.present={"source","sha256","profile","decimal","temperature_K"};return value;
}
inline void ConfirmMetadata(const ImportData &preview, bool confirmed) {
    auto check=[&](const ImportedMeasurement &m) {
        for(const auto& f:m.metadataFields)if(f.status==pl::MetadataStatus::Conflict && !confirmed)throw std::runtime_error("Resolve metadata conflicts before importing.");
        if(!confirmed)for(const auto& conflict:m.metadata.metadata_conflicts) {
            auto field=std::find_if(m.metadataFields.begin(),m.metadataFields.end(),[&](const auto& f){return f.name==conflict.field;});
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
        for(const auto& conflict:m.metadata.metadata_conflicts) {
            const auto key=conflict.field;
            auto field=std::find_if(m.metadataFields.begin(),m.metadataFields.end(),[&](const auto& f){return f.name==key;});
            if(field==m.metadataFields.end()){m.metadataFields.push_back({key,{}});field=std::prev(m.metadataFields.end());}
            if(const auto value=m.metadata.physicalValue(key)) {
                field->value=*value;
                field->status=pl::MetadataStatus::Confirmed;field->resolution="Reviewed: use the parser's confirmed/header value";
                const auto path=m.metadata.source;
                std::erase_if(preview.recipe.resolutions,[&](const auto& v){return v.path==path && v.field==key;});
                preview.recipe.resolutions.push_back({path,key,{},field->resolution,field->value});
            }
        }
    };
    if(preview.bundle)for(auto& sample:preview.samples)for(auto& m:sample.measurements)record(m);else record(preview.measurement);
    return preview;
}
inline ImportSourceDiff ReplaceMeasurement(Project &p, pl::Id id, const ImportData &preview) {
    if (preview.samples.size()!=1 || !preview.metadata.historical.empty())
        throw std::runtime_error("Re-import requires one source sample, without historical results.");
    auto old=AnalysisMeasurement(p,id);
    const auto origin=SourceMetadata(p,id);
    std::vector<pl::Id> legacyColumns;
    for (const auto &s:p.sweeps) if (s.id==id) {
        legacyColumns={s.frequency,s.capacitance,s.resistance};
        for (auto cid:p.engine->children(id)) if (std::find(legacyColumns.begin(),legacyColumns.end(),cid)==legacyColumns.end()) {
            const auto &object=p.engine->object(cid);
            if (const auto *column=std::get_if<pl::Column>(&object.data)) {
                legacyColumns.push_back(cid); old.metadata.names.push_back(object.name); old.metadata.units.push_back(column->units);
                old.columns.emplace_back(p.engine->objects().at(cid),&std::get<std::vector<double>>(column->values()));
            }
        }
    }
    const auto &items=preview.samples.at(0).measurements;
    const auto block=origin.block_index.value_or(0);
    if (block>=items.size()) throw std::runtime_error("Source block no longer exists.");
    const auto &imported=items.at(block);
    const auto &m=imported.metadata;
    ImportSourceDiff diff;diff.measurementId=id;diff.oldRows=old.columns.at(0)->size();diff.newRows=imported.columns.at(0)->size();
    diff.oldSha256=origin.sha256;diff.newSha256=m.sha256;diff.names=m.names;diff.units=m.units;
    if (m.kind!=old.metadata.kind || m.variant!=old.metadata.variant || m.names!=old.metadata.names || m.units!=old.metadata.units)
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
    for(const auto* key:{"temperature_K","frequency_Hz","bias_V"})if(origin.physicalValue(key)!=m.physicalValue(key))diff.changes.metadataChanged=true;
    if(!m.metadata_conflicts.empty())diff.changes.metadataChanged=true;
    diff.changes.unchanged=diff.oldSha256==diff.newSha256 && !diff.changes.changedCells && !diff.changes.metadataChanged && !diff.changes.localEdits;
    if(diff.changes.unchanged)return diff;
    auto table=MeasurementTable(imported);
    auto object=p.engine->object(id);
    auto &sheet=std::get<pl::Worksheet>(object.data);
    auto fields=imported.metadataFields;
    for(const auto& field:object.tags)
        if(std::none_of(fields.begin(),fields.end(),[&](const auto& fresh){return fresh.name==field.name;}))fields.push_back(field);
    object.tags=std::move(fields);
    const bool gridChanged=old.metadata.sourceRows()!=m.sourceRows() || *old.columns.at(0)!=*imported.columns.at(0);
    diff.changes.gridChanged=gridChanged;
    if (gridChanged) {
        sheet.rows.clear();
        for (std::size_t i=0;i<m.sourceRows().size();++i) sheet.rows.push_back(p.engine->reserveId());
        sheet.masks.clear(); sheet.filters.clear(); sheet.filterFileText.clear(); sheet.fileFilters.clear(); sheet.visibleRows.clear();
    }
    auto meta=m;CompleteMeasurementMetadata(meta,origin);
    for(const auto& item:p.measurements)if(item.id==id)CompleteMeasurementMetadata(meta,item.metadata);
    meta.normalization_area_m2=origin.contains("normalization_area_m2")?origin.normalization_area_m2:old.metadata.area_m2;meta.include("normalization_area_m2");
    for(auto* groups:{&meta.groups,&meta.sweep_segments})if(*groups)for(auto& group:**groups)if(group.rows) {
        group.row_ids.emplace();for(auto r:*group.rows)group.row_ids->push_back(sheet.rows.at(r));
        group.rows.reset();group.present.erase("rows");group.include("row_ids");
    }
    p.sources[id]=WorksheetSource{};
    p.sources[id].provenance=std::make_shared<const MeasurementMetadata>(meta);
    p.sources[id].sourceColumns=imported.sourceColumns;
    p.sources[id].measurementSourceColumns=imported.sourceColumns;
    p.sources[id].importColumns=imported.columns;
    p.sources[id].parserOptions=imported.parserOptions;p.sources[id].profile=m.profile;p.sources[id].decimal=m.decimal[0];
    if(preview.recipe!=pl::ImportRecipe{})p.sources[id].measurementProfile=preview.recipe;
    sheet.source=table.source;
    std::vector<pl::Id> columns;
    for (const auto &item:p.measurements) if (item.id==id) columns=item.columns;
    if (columns.empty()) columns=legacyColumns;
    std::vector<pl::Object> objects{std::move(object)};
    for (std::size_t i=0;i<columns.size();++i) {
        auto column=p.engine->object(columns[i]);
        column.name=table.names[i]; column.data=table.columns[i]; objects.push_back(std::move(column));
    }
    auto label=[](const std::string& source,std::optional<double> temperature,bool integer) {
        auto name=Path::FromResolved(std::filesystem::u8path(source).stem()).Utf8();
        if(temperature)name+=", T = "+PhysicalText(temperature,integer)+" K";
        return name;
    };
    const auto oldLabel=label(origin.source,old.metadata.temperature_K,old.metadata.integerFields.contains("temperature_K")),newLabel=label(m.source,m.temperature_K,m.integerFields.contains("temperature_K"));
    if (oldLabel!=newLabel) for (const auto &[key,value]:p.engine->objects())
        if (const auto *plot=std::get_if<pl::Plot>(&value->data); plot && plot->worksheet==id && plot->x==columns[0] && plot->y==columns[1] && value->name==oldLabel) {
            auto object=*value; object.name=newLabel; objects.push_back(std::move(object));
        }
    p.engine->change("Re-import measurement",std::move(objects)).apply(*p.engine);
    bool found=false;
    for (auto &item:p.measurements) if (item.id==id) {item.metadata=meta; found=true;}
    if (!found) {
        p.measurements.push_back(MakeMeasurement(id,old.metadata.sample_id,columns,meta));
        std::erase_if(p.sweeps,[&](const auto &s) {return s.id==id;});
    }
    if (gridChanged) {
        // Changed grids never silently bind approved defect points to different rows.
        for (auto &d:p.defects) for (auto &point:d.points) if (point.measurement_id==id) {
            point.extensions["previous_measurement_id"]={id};
            point.extensions["previous_row_id"]=point.row_id?ImportExtensionValue{*point.row_id}:ImportExtensionValue{};
            point.measurement_id.reset(); point.row_id.reset(); point.enabled=false;
            point.extensions["origin"]={std::string("reimport_unresolved")};
        }
        for(auto& h:p.historical)HistoricalReferences(h.data,[&](auto& value) {
            if constexpr(requires {value.row_id;})if(value.measurement_id==id && value.contains("row_id")) {
                value.row_id.reset();value.reference_status="unresolved";value.include("reference_status");
            }
        });
    }
    RefreshAnalyses(p); Validate(p);
    return diff;
}
inline void RelinkSource(Project &p, pl::Id id, const ImportData &imported) {
    const auto& preview=imported.metadata;
    const auto origin=SourceMetadata(p,id);
    if (preview.sha256!=origin.sha256) throw std::runtime_error("Relink requires the same source hash; use re-import for changed data.");
    const auto old=origin.source, replacement=preview.source;
    auto relink=[&](auto& records) {
        auto visit=[&](std::string_view key,auto& field) {
            using T=std::decay_t<decltype(field)>;
            if constexpr(std::is_same_v<T,std::string>) {if(key=="source" && field==old)field=replacement;}
            else if constexpr(std::is_same_v<T,ImportExtensionValue>)if(key=="source")if(auto* text=std::get_if<std::string>(&field.value);text && *text==old)*text=replacement;
        };
        VisitAnalysisValue(records,"",visit);
    };
    for (auto &m:p.measurements) RelinkMeasurementMetadata(m.metadata,old,replacement);
    for(auto& a:p.analyses)RelinkAnalysisRecord(a,old,replacement); relink(p.imports); relink(p.historical); for(auto& c:p.comparisons){auto visit=[&](std::string_view key,auto& field){using T=std::decay_t<decltype(field)>;if constexpr(std::is_same_v<T,std::string>)if(key=="source" && field==old)field=replacement;};VisitAnalysisValue(c,"",visit);}
    for (auto &[record,inputs]:p.analysisInputs) for (auto &input:inputs) RelinkMeasurementMetadata(input.metadata,old,replacement);
    std::vector<pl::Object> objects;
    for (const auto &[key,value]:p.engine->objects()) if (const auto *sheet=std::get_if<pl::Worksheet>(&value->data)) {
        auto object=*value; auto &source=std::get<pl::Worksheet>(object.data).source;
        if (auto found=p.sources.find(key); found!=p.sources.end() && found->second.provenance) {
            auto meta=*found->second.provenance; RelinkMeasurementMetadata(meta,old,replacement);
            found->second.provenance=std::make_shared<const MeasurementMetadata>(std::move(meta));
            if (found->second.encoded) {
                auto encoded=*found->second.encoded; encoded.erase("provenance");
                found->second.encoded=std::make_shared<const pl::Parameters>(std::move(encoded));
            }
        }
        if (source.contains("path") && source.at("path")==old) source["path"]=replacement;
        if (source!=sheet->source) objects.push_back(std::move(object));
    }
    if (!objects.empty()) p.engine->change("Relink source",std::move(objects)).apply(*p.engine);
    Validate(p);
}
}
