#pragma once
#include "Domain/CapLabImport.hpp"
namespace SST::Prototypes::CapLab
{
    inline pl::Table MeasurementTable(const ImportedMeasurement &imported)
    {
        const auto& m=imported.metadata;
        const auto names = m.names;
        const auto units = m.units;
        const auto& values=imported.columns;
        const auto& rows = m.sourceRows();
        if (names.empty() || names.size() != units.size() || names.size() != values.size() || rows.empty())
            throw std::runtime_error("Invalid import columns.");
        pl::Table table;table.metadata=imported.metadataFields;
        table.names = names;
        table.source = {{"profile",m.profile}};
        for (std::size_t i = 0; i < values.size(); ++i)
        {
            if (values[i]->size() != rows.size()) throw std::runtime_error("Unequal import columns.");
            pl::Column c;
            c.units = units[i]; c.longName = names[i]; c.values() = *values[i];
            c.role = i == 0 ? pl::Role::X : i == 1 ? pl::Role::Y : pl::Role::None;
            table.columns.push_back(std::move(c));
        }
        return table;
    }

    // A bundle is prepared on a detached project; one Core Undo entry publishes all of it.
    class BundleChange
    {
    public:
        BundleChange(Project &p, const ImportData &preview) : target(p), before(p)
        {
            auto draft = CloneProject(p);
            std::vector<pl::Id> sampleIds;
            std::vector<std::map<std::string,std::vector<pl::Id>>> legacy;
            for (const auto &s : preview.samples)
            {
                const auto book = draft.engine->reserveId();
                const auto& name = s.name;
                auto bookChange = draft.engine->change("Import sample",{{book,draft.engine->root(),name,0,pl::Workbook{}}});
                bookChange.apply(*draft.engine);
                draft.samples.push_back({book,name,s.areaM2,s.metadata,s.extensions});
                sampleIds.push_back(book); legacy.emplace_back();
                for (const auto &imported : s.measurements)
                {
                    const auto& m=imported.metadata;
                    const auto table = MeasurementTable(imported);
                    const auto sheet = draft.engine->reserveId();
                    draft.sources[sheet].provenance=std::make_shared<const MeasurementMetadata>(m);
                    draft.sources[sheet].sourceColumns=imported.sourceColumns;
                    draft.sources[sheet].measurementSourceColumns=imported.sourceColumns;
                    draft.sources[sheet].importColumns=imported.columns;
                    draft.sources[sheet].parserOptions=imported.parserOptions;draft.sources[sheet].profile=m.profile;draft.sources[sheet].decimal=m.decimal[0];
                    if(preview.recipe!=pl::ImportRecipe{})draft.sources[sheet].measurementProfile=preview.recipe;
                    pl::Worksheet worksheet; worksheet.source = table.source;
                    for (std::size_t r = 0; r < m.sourceRows().size(); ++r) worksheet.rows.push_back(draft.engine->reserveId());
                    const auto rowIds = worksheet.rows;
                    std::vector<pl::Object> objects{{sheet,book,m.kind,0,std::move(worksheet)}};
                    objects.front().tags=table.metadata;
                    std::vector<pl::Id> cols;
                    for (std::size_t c = 0; c < table.columns.size(); ++c)
                    {
                        const auto id = draft.engine->reserveId(); cols.push_back(id);
                        objects.push_back({id,sheet,table.names[c],0,table.columns[c],c});
                    }
                    auto op = draft.engine->change("Import measurement",std::move(objects)); op.apply(*draft.engine);
                    auto meta=m;meta.normalization_area_m2=s.areaM2;meta.include("normalization_area_m2");
                    for(auto* groups:{&meta.groups,&meta.sweep_segments})if(*groups)for(auto& group:**groups)if(group.rows) {
                        group.row_ids.emplace();for(auto r:*group.rows)group.row_ids->push_back(rowIds.at(r));
                        group.rows.reset();group.present.erase("rows");group.include("row_ids");
                    }
                    draft.measurements.push_back(MakeMeasurement(sheet,book,cols,std::move(meta)));
                    if (m.contains("legacy_collection")) legacy.back()[m.legacy_collection.value()].push_back(sheet);
                    if (m.kind == "FrequencySweep" && m.variant != "ReZ_ImZ")
                    {
                        auto opGraph = CFTemplate{}.instantiate(draft,sheet,
                            {{"x",cols.at(0)},{"y",cols.at(1)}},draft.graph);
                        opGraph.apply(*draft.engine);
                        draft.graph = MeasurementGraph(*draft.engine,sheet);
                    }
                }
            }
            for (auto h : preview.metadata.historical)
            {
                const auto si=h.sample_index;
                h.sample_id=sampleIds.at(si);h.include("sample_id");h.present.erase("sample_index");
                auto& refs=legacy.at(si);auto& data=h.data;
                h.source_data=std::make_shared<const HistoricalData>(data);h.include("source_data");
                data.present.insert({"defects","walter"});if(!data.walter)data.walter.emplace();
                data.walter->present.insert({"fits","dist"});
                if(data.defects)for(auto& item:*data.defects) {
                    item.id=draft.engine->reserveId();refs["defects"].push_back(item.id);
                    item.status="historical";item.model="ProPho-compat";item.present.insert({"id","status","model"});
                }
                if(data.walter && data.walter->fits)for(auto& item:*data.walter->fits) {
                    item.id=draft.engine->reserveId();refs["fits"].push_back(item.id);
                    item.status="historical";item.model="ProPho-compat";item.present.insert({"id","status","model"});
                }
                HistoricalReferences(data,[&](auto& value) {
                    using T=std::decay_t<decltype(value)>;
                    if constexpr(std::is_same_v<T,HistoricalFit>)Resolve(value,"dl_idx",value.dl_idx,refs["dl_data"]);
                    if constexpr(std::is_same_v<T,HistoricalSpectrum>) {
                        if((value.contains("E_w") && value.contains("N_T"))) {
                            value.status="historical";value.model="ProPho-compat";value.present.insert({"status","model"});
                        }
                        Resolve(value,"as_idx",value.as_idx,refs["as_data"]);
                    }
                });
                if(data.walter) {
                    auto& w=*data.walter;
                    if(w.contains("saved_coeff")){w.status="historical";w.model="ProPho-compat";w.present.insert({"status","model"});}
                    if(w.contains("saved_idx")) {
                        for(const auto& [key,v]:w.saved_idx)w.selections[key]=v.empty()?std::nullopt:Reference(v.front(),refs[key=="as_for_int"?"as_data":key]);
                        w.saved_idx.clear();w.present.erase("saved_idx");w.include("selections");
                    }
                }
                if(data.plot_browser_settings)for(auto& [key,v]:*data.plot_browser_settings) {
                    std::vector<ImportExtensionValue> resolved;
                    if(v && !v->empty())if(const auto* indices=std::get_if<ImportExtensionValue::Array>(&v->front().value))
                        for(const auto& index:*indices) {
                            const auto id=Reference(index,refs[key=="dlcp_cv"?"dl_data":key]);
                            resolved.push_back(id?ImportExtensionValue{*id}:ImportExtensionValue{});
                        }
                    v=std::move(resolved);
                }
                if(data.defects)for(auto& defect:*data.defects) {
                    defect.points.clear();
                    for(const auto& pair:defect.ft_points) {
                        if(!pair || pair->size()<2)throw std::runtime_error("Invalid historical point.");
                        HistoricalPoint point;point.temperature_K=(*pair)[0];point.frequency_Hz=(*pair)[1];point.origin="historical";
                        point.present={"temperature_K","frequency_Hz","origin","measurement_id","row_id","reference_status"};
                        const auto index=defect.points.size();const auto prefix="ft_points/"+std::to_string(index)+"/";
                        if(std::isnan(*point.temperature_K) && !defect.arrayMarkers.contains(prefix+"0"))point.temperature_K.reset();
                        if(std::isnan(*point.frequency_Hz) && !defect.arrayMarkers.contains(prefix+"1"))point.frequency_Hz.reset();
                        std::vector<std::pair<pl::Id,pl::Id>> matches;
                        for(const auto& measurement:draft.measurements) {
                            const auto& meta=measurement.metadata;
                            if(measurement.sample_id!=sampleIds[si] || meta.kind!="FrequencySweep" || meta.temperature_K!=point.temperature_K)continue;
                            const auto& freq=std::get<std::vector<double>>(std::get<pl::Column>(draft.engine->object(measurement.columns.at(0)).data).values());
                            const auto& rows=std::get<pl::Worksheet>(draft.engine->object(measurement.id).data).rows;
                            for(std::size_t i=0;i<freq.size();++i)if(freq[i]==point.frequency_Hz)matches.emplace_back(measurement.id,rows[i]);
                        }
                        if(matches.size()==1){point.measurement_id=matches[0].first;point.row_id=matches[0].second;}
                        point.reference_status=matches.size()==1?"resolved":"unresolved";
                        // Keep the original integer spelling of legacy temperature/frequency tokens.
                        if(defect.integerFields.contains("ft_points/"+std::to_string(index)+"/0"))point.integerFields.insert("temperature_K");
                        if(defect.integerFields.contains("ft_points/"+std::to_string(index)+"/1"))point.integerFields.insert("frequency_Hz");
                        auto retain=[&](const char* coordinate,const char* key,auto& value) {
                            if(const auto marker=defect.arrayMarkers.find(prefix+coordinate);marker!=defect.arrayMarkers.end()) {
                                value.reset();point.arrayMarkers.emplace(key,marker->second);
                            }
                        };
                        retain("0","temperature_K",point.temperature_K);retain("1","frequency_Hz",point.frequency_Hz);
                        defect.points.push_back(std::move(point));
                    }
                    defect.ft_points.clear();defect.present.erase("ft_points");defect.include("points");
                    std::erase_if(defect.arrayMarkers,[](const auto& entry){return entry.first.starts_with("ft_points/");});
                }
                if(data.walter) {data.walter->status="historical";data.walter->include("status");}
                draft.historical.push_back(std::move(h));
            }
            auto origin=preview.metadata;origin.historical.clear();origin.present.erase("historical");
            draft.imports.push_back(std::move(origin));
            Validate(draft);
            after = draft;
            target = std::move(draft);
        }
        void Undo() { target = before; }
        void Redo() { target = after; }
    private:
        Project &target;
        // Existing engine operations belong to an instance, so retain it across Undo/Redo.
        Project before, after;
        static std::optional<pl::Id> Reference(const ImportExtensionValue& index,const std::vector<pl::Id>& ids) {
            return std::visit([&](const auto& i)->std::optional<pl::Id> {
                using T=std::decay_t<decltype(i)>;
                if constexpr(std::is_same_v<T,std::int64_t> || std::is_same_v<T,std::uint64_t>)
                    if(i>=0 && static_cast<std::uint64_t>(i)<ids.size())return ids[static_cast<std::size_t>(i)];
                return {};
            },index.value);
        }
        template<class T> static void Resolve(T& value,const char* key,ImportExtensionValue& index,const std::vector<pl::Id>& ids) {
            if(!value.contains(key))return;
            value.measurement_id=Reference(index,ids);value.include("measurement_id");
            if(!value.measurement_id){value.input_status="missing_input";value.include("input_status");}
            index={};value.present.erase(key);
        }
    };
}
