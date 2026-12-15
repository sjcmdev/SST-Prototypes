#pragma once
#include <cmath>
#include <algorithm>
#include <optional>
#include <set>
#include <nlohmann/json.hpp>
#include "Storage/AnalysisData.hpp"
#include "Storage/CapLabPanelDefaults.hpp"
#include "Storage/ImportData.hpp"
#include "IO/ImportHistoryJson.hpp"
#include "IO/CircuitJson.hpp"
#include <sst/plotlab/Extensions.hpp>
#include <sst/plotlab/edges/ImportRecipeJson.hpp>
#include "Core/Utils/Memory.hpp"
#include "Core/App/DocumentState.hpp"
#include "Core/Undo/UndoStack.hpp"
#include "Core/Utils/Path.hpp"

namespace SST::Prototypes::CapLab
{
    namespace pl = sst::plotlab;
    using Json = nlohmann::json;
    struct Sample { pl::Id id; std::string name; std::optional<double> area_m2; SampleMetadata metadata, extensions; };
    struct FrequencySweep
    {
        pl::Id id, sample_id, frequency, capacitance, resistance;
        std::optional<double> temperature_K;
        SampleMetadata extensions;
    };
    struct ImportProfile
    {
        pl::ImportOptions parser;
        MeasurementImportOptions options;
        std::optional<std::string> encodedOptions;
        pl::ImportRecipe measurementProfile;
    };
    struct WorksheetSource
    {
        std::vector<std::size_t> rows;
        bool hasRows = false;
        std::optional<MeasurementImportOptions> parserOptions;
        std::string profile;
        char decimal='.';
        std::map<std::string,std::optional<double>> temperatures;
        std::map<std::string,std::uint64_t> integerTemperatures;
        std::shared_ptr<const MeasurementMetadata> provenance;
        std::shared_ptr<const SourceColumnData> sourceColumns;
        // Legacy files can store distinct raw arrays in metadata and provenance.
        std::shared_ptr<const SourceColumnData> measurementSourceColumns;
        bool storeSourceColumnsInProvenance=false;
        std::vector<std::shared_ptr<const std::vector<double>>> importColumns;
        std::optional<pl::ImportRecipe> measurementProfile;
        std::shared_ptr<const pl::Parameters> encoded;
    };
    struct Project
    {
        Ref<pl::Project> engine = CreateRef<pl::Project>("CapLab");
        SampleMetadata extensions;
        std::vector<Sample> samples;
        std::vector<FrequencySweep> sweeps;
        std::vector<MeasurementRecord> measurements;
        std::vector<HistoricalRecord> historical;
        std::vector<ImportProvenance> imports;
        std::vector<DefectRecord> defects;
        std::vector<ComparisonRecord> comparisons;
        std::vector<AnalysisRecord> analyses;
        std::vector<CircuitRecord> circuits;
        std::map<pl::Id,AnalysisCircuitData> analysisCircuits;
        std::map<pl::Id,std::vector<AnalysisMeasurementData>> analysisInputs;
        pl::Id graph = 0;
        std::map<std::string,ImportProfile> importProfiles;
        std::map<pl::Id,WorksheetSource> sources;
        std::vector<RecordedImport> importHistory;
        CapLabPanelDefaults panelDefaults;   // AS / IS / Walter panel values, saved per project
    };
    // These codecs are used only when reading/writing files or the Python schema.
    inline Json MeasurementHeaderFromJson(const Json &value) {
        Json header=Json::object();
        for(const auto &[key,v]:value.items())if(key!="columns" && key!="row_ids" && key!="parser_options" && key!="sample_metadata" && key!="source_columns" && key!="source_column_rows")header[key]=v;
        return header;
    }
    inline bool MatchesStoredMeasurement(const AnalysisMeasurementData &input, const Json &value) {
        if(!value.is_object() || MeasurementMetadataFromJson(MeasurementHeaderFromJson(value))!=input.metadata || !value.contains("columns") || !value.at("columns").is_array() || value.at("columns").size()!=input.columns.size())return false;
        if(input.sampleMetadata.has_value()!=value.contains("sample_metadata"))return false;
        if(input.sampleMetadata && *input.sampleMetadata!=SampleMetadataFromJson(value.at("sample_metadata")))return false;
        if(!SameSourceColumns(input.sourceColumns,SourceColumnsFromJson(value)))return false;
        if(input.rowIds && (!value.contains("row_ids") || value.at("row_ids")!=Json(*input.rowIds)))return false;
        if(!input.rowIds && value.contains("row_ids"))return false;
        if(input.parserOptions.has_value()!=value.contains("parser_options"))return false;
        if(input.parserOptions && *input.parserOptions!=ImportOptionsFromJson(value.at("parser_options")))return false;
        for(std::size_t i=0;i<input.columns.size();++i) {
            const auto &values=value.at("columns")[i];const auto &stored=*input.columns[i];
            if(!values.is_array() || values.size()!=stored.size())return false;
            for(std::size_t j=0;j<stored.size();++j) {
                if(values[j].is_null()) {if(!std::isnan(stored[j]))return false;}
                else if(!values[j].is_number() || values[j].get<double>()!=stored[j])return false;
            }
        }
        return true;
    }
    inline AnalysisMeasurementData MeasurementFromJson(const Json &value) {
        if (value.is_null()) return {};
        AnalysisMeasurementData result; result.metadata=MeasurementMetadataFromJson(MeasurementHeaderFromJson(value));
        result.sourceColumns=SourceColumnsFromJson(value);
        if(value.contains("sample_metadata"))result.sampleMetadata=SampleMetadataFromJson(value.at("sample_metadata"));
        if(value.contains("parser_options"))result.parserOptions=ImportOptionsFromJson(value.at("parser_options"));
        for (const auto &column:value.at("columns")) {
            auto values=std::make_shared<std::vector<double>>(); values->reserve(column.size());
            for (const auto &v:column) values->push_back(v.is_null()?std::numeric_limits<double>::quiet_NaN():v.get<double>());
            result.columns.push_back(std::move(values));
        }
        if (value.contains("row_ids")) result.rowIds=std::make_shared<const std::vector<pl::Id>>(value.at("row_ids").get<std::vector<pl::Id>>());
        return result;
    }
    inline Json MeasurementJson(const AnalysisMeasurementData &value) {
        if (value.empty()) return nullptr;
        auto result=MeasurementMetadataJson(value.metadata); result["columns"]=Json::array();
        WriteSourceColumns(result,value.sourceColumns);
        if(value.sampleMetadata)result["sample_metadata"]=SampleMetadataJson(*value.sampleMetadata);
        if(value.parserOptions)result["parser_options"]=ImportOptionsJson(*value.parserOptions);
        for (const auto &column:value.columns) result["columns"].push_back(*column);
        if (value.rowIds) result["row_ids"]=*value.rowIds;
        return result;
    }
    inline void ReadAnalysisInputs(Project &p, Json &records) {
        if (records.is_array()) {for(auto &r:records)ReadAnalysisInputs(p,r);return;}
        if (!records.is_object() || !records.contains("inputs") || (!records.contains("id") && !records.contains("graph_id"))) return;
        const auto id=records.at(records.contains("id")?"id":"graph_id").get<pl::Id>();
        for(const auto* key:{"circuit","initial_circuit"})if(records.contains(key)) {
            auto value=std::make_shared<const CircuitRecord>(CircuitRecordFromJson(records.at(key)));
            auto& target=std::string_view(key)=="circuit" ? p.analysisCircuits[id].circuit : p.analysisCircuits[id].initial;
            if(target && *target!=*value)throw std::runtime_error("Conflicting analysis circuit snapshots.");
            target=std::move(value);records.erase(key);
        }
        auto [stored,inserted]=p.analysisInputs.try_emplace(id);
        auto &inputs=stored->second;
        if(inserted)for(const auto &value:records.at("inputs")) {
            auto input=MeasurementFromJson(value);
            if(value.contains("id"))if(const auto source=p.sources.find(value.at("id").get<pl::Id>());source!=p.sources.end()) {
                if(SameSourceColumns(input.sourceColumns,source->second.measurementSourceColumns))input.sourceColumns=source->second.measurementSourceColumns;
                else if(SameSourceColumns(input.sourceColumns,source->second.sourceColumns))input.sourceColumns=source->second.sourceColumns;
            }
            inputs.push_back(std::move(input));
        }
        else {
            if(records.at("inputs").size()!=inputs.size())throw std::runtime_error("Conflicting analysis input snapshots.");
            for(std::size_t i=0;i<inputs.size();++i)if(!MatchesStoredMeasurement(inputs[i],records.at("inputs")[i]))throw std::runtime_error("Conflicting analysis input snapshots.");
        }
        for(auto &value:records.at("inputs")) {value.erase("columns");value.erase("row_ids");value.erase("sample_metadata");value.erase("source_columns");value.erase("source_column_rows");}
        if(records.contains("settings") && records.at("settings").is_object()) {
            auto &settings=records.at("settings");
            for(const char *key:{"measurements","point_inputs"})if(settings.contains(key) && settings.at(key).is_array()) {
                for(auto &m:settings.at(key))if(m.is_object() && m.contains("id")) {
                    const auto found=std::find_if(inputs.begin(),inputs.end(),[&](const auto &input){return input.metadata.id==m.at("id");});
                    if(found!=inputs.end() && MatchesStoredMeasurement(*found,m))m=MeasurementMetadataJson(found->metadata);
                }
            }
            if(settings.contains("source_analyses"))ReadAnalysisInputs(p,settings.at("source_analyses"));
        }
        if(records.contains("source_analyses"))ReadAnalysisInputs(p,records.at("source_analyses"));
    }
    inline void WriteAnalysisInputs(const Project &p, Json &records) {
        if (records.is_array()) {for(auto &r:records)WriteAnalysisInputs(p,r);return;}
        if (!records.is_object() || !records.contains("inputs") || (!records.contains("id") && !records.contains("graph_id"))) return;
        const auto id=records.at(records.contains("id")?"id":"graph_id").get<pl::Id>();
        if(const auto c=p.analysisCircuits.find(id);c!=p.analysisCircuits.end()) {
            if(c->second.circuit)records["circuit"]=RecordFieldJson(*c->second.circuit);
            if(c->second.initial)records["initial_circuit"]=RecordFieldJson(*c->second.initial);
        }
        const auto stored=p.analysisInputs.find(id);
        if(stored!=p.analysisInputs.end()) {
            records["inputs"]=Json::array();for(const auto &m:stored->second)records["inputs"].push_back(MeasurementJson(m));
        }
        if(records.contains("settings") && records.at("settings").is_object()) {
            auto &settings=records.at("settings");
            for(const char *key:{"measurements","point_inputs"})if(stored!=p.analysisInputs.end() && settings.contains(key) && settings.at(key).is_array()) {
                for(auto &m:settings.at(key)) {
                    const auto found=std::find_if(stored->second.begin(),stored->second.end(),[&](const auto &input){return input.metadata==MeasurementMetadataFromJson(m);});
                    if(found!=stored->second.end())m=MeasurementJson(*found);
                }
            }
            if(settings.contains("source_analyses"))WriteAnalysisInputs(p,settings.at("source_analyses"));
        }
        if(records.contains("source_analyses"))WriteAnalysisInputs(p,records.at("source_analyses"));
    }
    inline pl::Id NextEntityId(const pl::Project &p)
    {
        // PlotLab exposes reservations through its detached operation snapshot.
        try { return p.operationSnapshot()->reserveId(); }
        catch (const std::overflow_error &) { return (std::numeric_limits<pl::Id>::max)(); }
    }
    inline Ref<pl::Project> CloneEngine(const pl::Project &p)
    {
        Ref<pl::Project> result=p.operationSnapshot();
        result->setAutoRecompute(p.autoRecompute());
        return result;
    }
    inline Project CloneProject(const Project &p, pl::Id minimumNextId = 0)
    {
        auto result=p;
        result.engine=CloneEngine(*p.engine);
        for (auto next=NextEntityId(*p.engine); next<minimumNextId; ++next) result.engine->reserveId();
        return result;
    }
    inline Json Nullable(std::optional<double> value) { return value ? Json(*value) : Json(nullptr); }
    inline std::optional<double> Optional(const Json &value)
    {
        if (value.is_null()) return {};
        const double v = value.get<double>();
        if (!std::isfinite(v) || v <= 0) throw std::runtime_error("Expected positive finite metadata.");
        return v;
    }
    inline void Validate(const Project &p)
    {
        for (const auto &[name,profile]:p.importProfiles) {
            const auto &parser=profile.parser;
            if (name.empty() || name.size()>128 || static_cast<unsigned>(parser.header)>2 || static_cast<unsigned>(parser.units)>2 ||
                (parser.decimal && parser.decimal!='.' && parser.decimal!=',')) throw std::runtime_error("Invalid import profile.");
            if (profile.options.nullFields.contains("profile"))
                throw std::runtime_error("Invalid CapLab format profile options.");
        }
        std::set<pl::Id> samples, sweeps;
        for (const auto &s : p.samples)
        {
            if (!samples.insert(s.id).second || !std::holds_alternative<pl::Workbook>(p.engine->object(s.id).data))
                throw std::runtime_error("Invalid sample ID.");
            if (s.name != p.engine->object(s.id).name) throw std::runtime_error("Sample name mismatch.");
            if(s.area_m2 && (!std::isfinite(*s.area_m2) || *s.area_m2<=0))throw std::runtime_error("Expected positive finite metadata.");
        }
        for (const auto &s : p.sweeps)
        {
            if (!sweeps.insert(s.id).second || !samples.contains(s.sample_id) || p.engine->object(s.id).parent != s.sample_id)
                throw std::runtime_error("Invalid sweep/sample reference.");
            const auto &sheet = std::get<pl::Worksheet>(p.engine->object(s.id).data);
            if (sheet.source.at("profile") != "lab_as_cp_rp") throw std::runtime_error("Unsupported frequency sweep variant.");
            if (sheet.rows.empty()) throw std::runtime_error("Empty sweep.");
            const auto &rows = p.sources.at(s.id).rows;
            if (rows.size() != sheet.rows.size() || std::set<std::size_t>(rows.begin(), rows.end()).size() != rows.size() || rows.front() == 0) throw std::runtime_error("Invalid source row mapping.");
            std::set<pl::Id> columns;
            for (const auto &[id, unit] : {std::pair{s.frequency, "Hz"}, {s.capacitance, "F"}, {s.resistance, "Ohm"}})
            {
                const auto &o = p.engine->object(id);
                const auto &c = std::get<pl::Column>(o.data);
                if (!columns.insert(id).second || o.parent != s.id || c.units != unit || c.formula)
                    throw std::runtime_error("Invalid measurement column.");
                const auto &values = std::get<std::vector<double>>(c.values());
                if (values.size() != sheet.rows.size()) throw std::runtime_error("Unequal measurement columns.");
                for (double v : values)
                    if (!std::isfinite(v) || (id != s.capacitance && v <= 0))
                        throw std::runtime_error("Invalid measurement data.");
            }
            Optional(Nullable(s.temperature_K));
        }
        for (const auto &m : p.measurements)
        {
            const auto id = m.id, sample = m.sample_id;
            if (!sweeps.insert(id).second || !samples.contains(sample) || p.engine->object(id).parent != sample)
                throw std::runtime_error("Invalid measurement reference.");
            const auto &sheet = std::get<pl::Worksheet>(p.engine->object(id).data);
            const auto &meta = m.metadata;
            for(const auto* key:{"names","units","source_rows","variant","kind","temperature_K","frequency_Hz"})if(!meta.contains(key))throw std::runtime_error("Missing measurement metadata field.");
            const auto names = meta.names;
            const auto units = meta.units;
            const auto& rows = meta.sourceRows();
            if (rows.empty() || rows.size() != sheet.rows.size() || std::set<std::size_t>(rows.begin(), rows.end()).size() != rows.size() ||
                std::any_of(rows.begin(), rows.end(), [](auto r) { return r == 0; }) ||
                names.size() != units.size() || names.size() != m.columns.size())
                throw std::runtime_error("Invalid measurement columns/row mapping.");
            std::set<pl::Id> columnIds;
            for (std::size_t i = 0; i < names.size(); ++i)
            {
                auto cid = m.columns.at(i);
                const auto &o = p.engine->object(cid);
                const auto &c = std::get<pl::Column>(o.data);
                const auto &values = std::get<std::vector<double>>(c.values());
                if (!columnIds.insert(cid).second || o.parent != id || c.units != units[i] || c.formula || values.size() != rows.size())
                    throw std::runtime_error("Invalid measurement column.");
                for (std::size_t r = 0; r < values.size(); ++r)
                {
                    const double v = values[r];
                    bool historicalInvalid = false;
                    for (const auto &q : meta.quality)
                        if (q.column == i && q.source_row == rows[r])
                            historicalInvalid = (meta.contains("historical_source") && std::isnan(v) && q.reason == "historical_nonfinite" && !q.value) ||
                                (names[i] == "Rp" && v <= 0 && q.reason == "nonpositive_Rp" && q.value == v);
                    if ((!std::isfinite(v) || ((names[i] == "f" || names[i] == "Rp" || names[i] == "temperature_K" || names[i] == "frequency_Hz") && v <= 0)) && !historicalInvalid)
                        throw std::runtime_error("Invalid measurement value.");
                }
                if (names[i] == "f" && std::set<double>(values.begin(), values.end()).size() != values.size())
                    throw std::runtime_error("Duplicate frequencies.");
            }
            const auto variant = meta.variant;
            const auto kindName = meta.kind;
            std::vector<std::pair<std::string,std::string>> required;
            if (kindName == "FrequencySweep")
            {
                required = {{"f","Hz"}};
                if (variant == "Cp_Rp") { required.push_back({"C","F"}); required.push_back({"Rp","Ohm"}); }
                else if (variant == "C_G") { required.push_back({"C","F"}); required.push_back({"G","S"}); }
                else if (variant == "ReZ_ImZ") { required.push_back({"ReZ","Ohm"}); required.push_back({"ImZ","Ohm"}); }
                else throw std::runtime_error("Unsupported frequency variant.");
            }
            else if (kindName == "CVSweep") required = {{"V","V"},{"C","F"}};
            else if (kindName == "DLCPRaw") required = {{"V_bias","V"},{"deltaV","V"},{"C","F"}};
            else required = {{"W","m"},{"N_DL","m^-3"},{"V","V"},{"C0","F"},{"C1","F/V"},{"C2","F/V^2"},{"A2_C02","m^4/F^2"},{"W_CV","m"},{"N_CV","m^-3"}};
            for (const auto &[name,unit] : required)
            {
                const auto it = std::find(names.begin(),names.end(),name);
                if (it == names.end() || units[std::distance(names.begin(),it)] != unit)
                    throw std::runtime_error("Missing measurement column or invalid SI unit.");
            }
            if (std::set<std::string>(names.begin(),names.end()).size() != names.size()) throw std::runtime_error("Duplicate column names.");
            Optional(Nullable(meta.temperature_K)); Optional(Nullable(meta.frequency_Hz));
            const auto kind = meta.kind;
            if (kind != "FrequencySweep" && kind != "CVSweep" && kind != "DLCPRaw" && kind != "DLCPProfile" && kind != "CV-derived")
                throw std::runtime_error("Unsupported measurement kind.");
        }
        std::set<pl::Id> historicalIds;
        for (const auto &h : p.historical)
        {
            const auto sample=h.sample_id;
            if(!h.contains("data") || !h.contains("sample_id") || h.status!="historical" || !samples.contains(sample))throw std::runtime_error("Invalid historical result.");
            std::set<pl::Id> inputs,references;
            for(const auto& m:p.measurements)if(m.sample_id==sample)inputs.insert(m.id);
            for(const auto& [id,object]:p.engine->objects())if(object->parent==sample && std::holds_alternative<pl::Worksheet>(object->data))inputs.insert(id);
            references=inputs;
            const auto& data=h.data;
            auto entities=[&](const auto& items) {
                if(items)for(const auto& item:*items) {
                    if(!item.contains("id") || !historicalIds.insert(item.id).second || p.engine->objects().contains(item.id) || item.status!="historical")throw std::runtime_error("Invalid historical entity.");
                    references.insert(item.id);
                }
            };
            entities(data.defects);if(data.walter)entities(data.walter->fits);
            auto reference=[&](std::optional<pl::Id> id,const auto& allowed) {
                if(id && !allowed.contains(*id))throw std::runtime_error("Invalid historical reference.");
            };
            HistoricalReferences(data,[&](const auto& value) {
                reference(value.measurement_id,inputs);
                if constexpr(requires {value.row_id;})if(value.row_id) {
                    if(!value.measurement_id)throw std::runtime_error("Orphan historical row.");
                    const auto& rows=std::get<pl::Worksheet>(p.engine->object(*value.measurement_id).data).rows;
                    if(std::find(rows.begin(),rows.end(),*value.row_id)==rows.end())throw std::runtime_error("Invalid historical row.");
                }
            });
            for(const auto& [key,id]:data.selections)reference(id,references);
            if(data.walter)for(const auto& [key,id]:data.walter->selections)reference(id,references);
            if(data.plot_browser_settings)for(const auto& [key,ids]:*data.plot_browser_settings)if(ids)for(const auto& value:*ids) {
                if(std::holds_alternative<std::monostate>(value.value))continue;
                const auto* id=std::get_if<std::uint64_t>(&value.value);
                if(!id)throw std::runtime_error("Invalid historical reference.");reference(*id,references);
            }
        }
        auto require=[](const RecordFields& record,std::initializer_list<const char*> keys) {
            for(const auto* key:keys)if(!record.contains(key))throw std::runtime_error(std::string("Missing record field: ")+key);
        };
        std::set<pl::Id> defectIds, pointIds;
        for(const auto& d:p.defects) {
            require(d,{"id","sample_id","name","points"});
            if(!d.id || !defectIds.insert(d.id).second || p.engine->objects().contains(d.id) || historicalIds.contains(d.id) || !samples.contains(d.sample_id) || d.name.empty())throw std::runtime_error("Invalid defect identity/sample.");
            for(const auto& point:d.points) {
                require(point,{"id","measurement_id","row_id","temperature_K","frequency_Hz","enabled","provenance"});
                if(!point.id || !pointIds.insert(point.id).second || p.engine->objects().contains(point.id) || historicalIds.contains(point.id))throw std::runtime_error("Invalid point ID.");
                if(!point.temperature_K || !point.frequency_Hz)throw std::runtime_error("Missing point T/f.");
                for(auto v:{point.temperature_K,point.frequency_Hz})if(!std::isfinite(*v) || *v<=0)throw std::runtime_error("Expected positive finite metadata.");
                if(!point.contains("enabled") || point.provenance.empty())throw std::runtime_error("Missing point provenance.");
                if(!point.measurement_id){if(point.row_id)throw std::runtime_error("Orphan point row.");}
                else {
                    const auto mid=*point.measurement_id;
                    for(const auto& m:p.measurements)if(m.id==mid && m.sample_id!=d.sample_id)throw std::runtime_error("Cross-sample defect point.");
                    for(const auto& m:p.sweeps)if(m.id==mid && m.sample_id!=d.sample_id)throw std::runtime_error("Cross-sample defect point.");
                    if(sweeps.contains(mid)){const auto& rows=std::get<pl::Worksheet>(p.engine->object(mid).data).rows;if(!point.row_id || std::find(rows.begin(),rows.end(),*point.row_id)==rows.end())throw std::runtime_error("Invalid defect row.");}
                }
            }
        }
        for (auto id : pointIds) if (defectIds.contains(id)) throw std::runtime_error("Conflicting defect/point ID.");
        std::set<pl::Id> circuitIds;
        for (const auto &c : p.circuits) {
            const auto id=c.id;
            if (!id || !circuitIds.insert(id).second || p.engine->objects().contains(id) || historicalIds.contains(id) ||
                defectIds.contains(id) || pointIds.contains(id) || !samples.contains(c.sample_id) ||
                c.name.empty()) throw std::runtime_error("Invalid circuit identity/sample");
            (void)CircuitDocument(c.schematic);
        }
        std::set<pl::Id> analysisIds;
        auto positive=[](std::optional<double> v) {return v && std::isfinite(*v) && *v>0;};
        auto finiteArray=[](const AnalysisNumbers& values) {if(!values)throw std::runtime_error("Missing analysis array.");for(double v:*values)if(!std::isfinite(v))throw std::runtime_error("Invalid analysis value.");};
        auto covariance=[](const AnalysisCovariance& v) {if(v)std::visit([](const auto& data) {
            using T=std::decay_t<decltype(data)>;
            if constexpr(std::is_same_v<T,AnalysisNumbers>) {for(double v:AnalysisValues(data))if(std::isinf(v))throw std::runtime_error("Invalid covariance.");}
            else for(const auto& row:data)for(double v:AnalysisValues(row))if(!std::isfinite(v))throw std::runtime_error("Nonfinite covariance.");
        },*v);};
        for (const auto& a:p.analyses) {
            const auto id=a.id;
            require(a,{"id","status","kernel_version","type","inputs","settings","graphs"});
            if(!id || !analysisIds.insert(id).second || p.engine->objects().contains(id) || historicalIds.contains(id) || defectIds.contains(id) || pointIds.contains(id) || circuitIds.contains(id))throw std::runtime_error("Invalid analysis identity.");
            if(a.status!="valid" && a.status!="conditional" && a.status!="invalid" && a.status!="stale" && a.status!="missing_input")throw std::runtime_error("Invalid analysis status.");
            if(a.kernel_version!=1 || (a.type!="CV" && a.type!="DLCPPolynomial" && a.type!="AS" && a.type!="Arrhenius" && a.type!="Circuit" && a.type!="Walter" && a.type!="WalterSaved") ||
                (a.inputs.empty() && a.type!="Arrhenius" && a.type!="WalterSaved" && !(a.type=="Circuit" && a.grid_source=="model")))throw std::runtime_error("Invalid analysis contract.");
            if(a.type=="Walter" || a.type=="WalterSaved") {
                require(a,{"sample_id","model","spectra"});
                if(!samples.contains(a.sample_id) || (a.model!="Walter1996-linear-field" && a.model!="ProPho-compat") || a.spectra.empty())throw std::runtime_error("Invalid Walter result");
                if(a.type=="Walter") {
                    if(!positive(a.V_b_V) || !positive(a.model=="ProPho-compat"?a.B_s_1:a.zeta_s_1_K_2) || !a.E_F_eV || !std::isfinite(*a.E_F_eV) || !a.contains("source_analyses"))throw std::runtime_error("Invalid Walter parameters/sources");
                    for(const auto& source:a.source_analyses)if(!source.contains("id") || (source.type!="CV" && source.type!="Arrhenius" && source.type!="DLCPPolynomial") || source.status!="valid")throw std::runtime_error("Invalid Walter source snapshot");
                } else if(a.compatibility!="saved-spectrum-integral-only" || !a.historical.contains("sample_id") || a.historical.sample_id!=a.sample_id)throw std::runtime_error("Invalid historical Walter scope");
                for(const auto& spectrum:a.spectra) {
                    require(spectrum,{"energy_eV","density_cm3_eV","quality","integral"});require(spectrum.integral,{"range_eV","semantics","density_cm3"});
                    const auto n=AnalysisValues(spectrum.energy_eV).size();finiteArray(spectrum.energy_eV);
                    if(n<2 || AnalysisValues(spectrum.density_cm3_eV).size()!=n || spectrum.quality.size()!=n)throw std::runtime_error("Unequal Walter arrays");
                    for(std::size_t i=0;i<n;++i) {
                        const auto v=spectrum.density_cm3_eV->at(i);
                        if(spectrum.quality[i].empty())throw std::runtime_error("Missing Walter quality reason");
                        if(std::isinf(v) || (std::isnan(v) && spectrum.quality[i]=="valid"))throw std::runtime_error("Invalid Walter quality/value");
                    }
                    const auto& integral=spectrum.integral;const auto& range=integral.range_eV;
                    if(range.size()!=2 || !std::isfinite(range[0]) || !std::isfinite(range[1]) || range[0]>=range[1] || (integral.semantics!="ProPho-minus-trapz" && integral.semantics!="ascending-clipped-trapezoids") || (integral.density_cm3 && !std::isfinite(*integral.density_cm3)))throw std::runtime_error("Invalid Walter integration metadata");
                    if(a.type=="Walter") {
                        if(!positive(spectrum.x_d.value_m) || (spectrum.x_d.source!="CV" && spectrum.x_d.source!="DLCP" && spectrum.x_d.source!="manual") || (spectrum.x_d.policy!="block" && spectrum.x_d.policy!="linear" && spectrum.x_d.policy!="nearest"))throw std::runtime_error("Invalid Walter width source/policy");
                        if(spectrum.row_ids.size()!=n || AnalysisValues(spectrum.frequency_Hz).size()!=n || AnalysisValues(spectrum.D_c_F_m2).size()!=n || AnalysisValues(spectrum.field_factor_V_m_C).size()!=n)throw std::runtime_error("Unequal Walter provenance arrays");
                    }
                }
            }
            if(a.type=="Circuit") {
                require(a,{"sample_id","model","frequency_Hz","row_ids","diagnostics","temperature_K","bias_V"});
                const auto snapshot=p.analysisCircuits.find(id);
                if(snapshot==p.analysisCircuits.end() || !snapshot->second.circuit || (a.model=="CircuitCore-AC-fit" && !snapshot->second.initial))throw std::runtime_error("Missing analysis circuit snapshot");
                const auto& frequencies=AnalysisValues(a.frequency_Hz);const auto n=frequencies.size();
                const auto grid=a.contains("grid_source")?a.grid_source:"measurement";const bool modelOnly=grid=="model";
                if((grid!="model" && grid!="measurement") || (modelOnly && a.model=="CircuitCore-AC-fit") || !samples.contains(a.sample_id) || n==0 || n>1201 || a.row_ids.size()!=(modelOnly?0:n) || (a.model!="CircuitCore-AC" && a.model!="CircuitCore-AC-fit") || !a.contains("diagnostics"))throw std::runtime_error("Invalid circuit result");
                if(a.model=="CircuitCore-AC-fit") {
                    require(a,{"score","initial_score","Z_floor_Ohm","weighting","stop_status","covariance","parameters","scale_Ohm","iterations","invalid_evaluations"});
                    if(!std::isfinite(a.score) || a.score<0 || !std::isfinite(a.initial_score) || a.initial_score<0 || !std::isfinite(a.Z_floor_Ohm) || a.Z_floor_Ohm<=0)throw std::runtime_error("Invalid IS fit score/floor");
                    if((a.weighting!="modulus_floor" && a.weighting!="sigma_Ohm") || !std::set<std::string>{"score_tolerance","max_iterations","cost_tolerance","step_tolerance","stationary","damping_exhausted"}.contains(a.stop_status) || a.parameters.empty() || AnalysisValues(a.scale_Ohm).size()!=n || a.iterations<0 || a.invalid_evaluations<0)throw std::runtime_error("Invalid IS fit metadata");
                    for(double v:AnalysisValues(a.scale_Ohm))if(!std::isfinite(v) || v<=0)throw std::runtime_error("Invalid IS weighting scale");
                    (void)CircuitDocument(snapshot->second.initial->schematic);
                    if(snapshot->second.initial->id!=snapshot->second.circuit->id)throw std::runtime_error("Mismatched IS fit circuit");
                    std::set<std::pair<std::string,std::string>> parameters;std::size_t freeCount=0;
                    for(const auto& v:a.parameters) {
                        require(v,{"element","field","free","start","fitted","min","max","unit"});
                        freeCount+=v.free;
                        if(!std::isfinite(v.start) || !std::isfinite(v.fitted) || !std::isfinite(v.min) || !std::isfinite(v.max) || v.min>v.max || v.start<v.min || v.start>v.max || v.fitted<v.min || v.fitted>v.max || (v.free && v.min==v.max) || (!v.free && v.start!=v.fitted) || !parameters.emplace(v.element,v.field).second || v.unit.empty())throw std::runtime_error("Invalid IS fitted parameter");
                        if(v.sigma && (!v.free || !std::isfinite(*v.sigma) || *v.sigma<0))throw std::runtime_error("Invalid IS parameter uncertainty");
                        bool found=false;
                        for(const auto& e:snapshot->second.circuit->schematic.elements)if(e.name==v.element) {
                            found=true;if(CircuitParameter(e,v.field)!=v.fitted)throw std::runtime_error("IS fitted parameter differs from schematic");
                            const auto unit=v.field=="value"?e.value_unit:v.field=="secondary"?e.secondary_unit:CircuitParameterUnits().at(v.field);
                            if(v.unit!=unit)throw std::runtime_error("Invalid IS fit parameter unit");
                            for(const auto& initial:snapshot->second.initial->schematic.elements)if(initial.name==v.element && CircuitParameter(initial,v.field)!=v.start)throw std::runtime_error("Invalid IS fit start");
                        }
                        if(!found)throw std::runtime_error("Missing IS fitted element");
                    }
                    if(!freeCount)throw std::runtime_error("No free IS fit parameters");
                    if(a.covariance) {
                        const auto* rows=std::get_if<std::vector<AnalysisNumbers>>(&*a.covariance);
                        if(!rows || rows->size()!=freeCount)throw std::runtime_error("Invalid covariance dimension");
                        for(std::size_t i=0;i<rows->size();++i) {const auto& row=AnalysisValues(rows->at(i));if(row.size()!=freeCount)throw std::runtime_error("Invalid covariance row");for(double v:row)if(!std::isfinite(v))throw std::runtime_error("Nonfinite covariance");if(row[i]<0)throw std::runtime_error("Negative covariance variance");}
                    }
                }
                if(!positive(a.temperature_K) || !a.bias_V || !std::isfinite(*a.bias_V))throw std::runtime_error("Invalid IS T/bias");
                (void)CircuitDocument(snapshot->second.circuit->schematic);
                for(const auto* values:{&a.measured_ReZ_Ohm,&a.measured_ImZ_Ohm,&a.model_ReZ_Ohm,&a.model_ImZ_Ohm,&a.residual_ReZ_Ohm,&a.residual_ImZ_Ohm}) {
                    const bool model=values==&a.model_ReZ_Ohm || values==&a.model_ImZ_Ohm;
                    if(!*values || (*values)->size()!=((modelOnly && !model)?0:n))throw std::runtime_error("Unequal circuit columns");
                    for(double v:**values)if(std::isinf(v))throw std::runtime_error("Invalid IS value");
                }
                for(double f:frequencies)if(!std::isfinite(f) || f<=0)throw std::runtime_error("Invalid IS frequency");
            }
            if(a.type=="AS" || a.type=="Arrhenius") {
                if(!samples.contains(a.sample_id))throw std::runtime_error("Invalid AS sample.");
                if(a.type=="AS") {
                    require(a,{"row_ids","smoothing","candidates"});
                    const auto n=AnalysisValues(a.frequency_Hz).size();
                    for(const auto* values:{&a.frequency_Hz,&a.capacitance_F,&a.processed_capacitance_F,&a.D_F,&a.raw_D_F}){finiteArray(*values);if((*values)->size()!=n)throw std::runtime_error("Unequal AS columns.");}
                    if(n<2 || a.row_ids.size()!=n || !a.contains("smoothing") || !a.contains("candidates"))throw std::runtime_error("Invalid AS preprocessing.");
                    for(const auto& c:a.candidates)if(!std::isfinite(c.frequency_Hz) || c.frequency_Hz<=0 || std::find(a.row_ids.begin(),a.row_ids.end(),c.row_id)==a.row_ids.end())throw std::runtime_error("Invalid candidate row/frequency.");
                } else {
                    if(!a.contains("defect") || a.fits.empty())throw std::runtime_error("Invalid Arrhenius result.");
                    for(const auto& fit:a.fits) {
                        require(fit,{"model","E_a_eV","prefactor","residuals","dof","covariance","linear_covariance"});
                        if((fit.model!="omega-T2" && fit.model!="ProPho-compat") || !std::isfinite(fit.E_a_eV) || !std::isfinite(fit.prefactor) || fit.prefactor<=0)throw std::runtime_error("Invalid Arrhenius parameter.");
                        finiteArray(fit.residuals);if(fit.dof==0 && (fit.covariance || fit.linear_covariance))throw std::runtime_error("Unavailable covariance must be null.");
                    }
                }
            }
            if(a.type=="CV" || a.type=="DLCPPolynomial") {
                require(a,{"x_d"});require(a.x_d,{"value_m","source","policy"});
                if(a.x_d.value_m && !positive(a.x_d.value_m))throw std::runtime_error("Invalid x_d value.");
                if((a.x_d.source!="manual" && a.x_d.source!="CV" && a.x_d.source!="DLCP") || (a.x_d.policy!="block" && a.x_d.policy!="linear" && a.x_d.policy!="nearest"))throw std::runtime_error("Invalid x_d source/policy.");
            }
            covariance(a.covariance);
            for(auto graph:a.graphs)if(!std::holds_alternative<pl::Graph>(p.engine->object(graph).data))throw std::runtime_error("Invalid analysis graph.");
        }
        if (p.graph && !std::holds_alternative<pl::Graph>(p.engine->object(p.graph).data))
            throw std::runtime_error("Invalid graph reference.");
        std::set<pl::Id> comparisons;
        for(const auto& c:p.comparisons) {
            if(!comparisons.insert(c.graph_id).second || !std::holds_alternative<pl::Graph>(p.engine->object(c.graph_id).data) || !c.contains("inputs") || !c.contains("analysis_ids"))throw std::runtime_error("Invalid comparison graph.");
            for(const auto& input:c.inputs)if(!input.contains("id"))throw std::runtime_error("Invalid comparison input ID.");
        }
    }
    inline std::string WriteImportProfiles(const std::map<std::string,ImportProfile> &value)
    {
        pl::ImportProfiles profiles;
        for (const auto &[name,profile]:value) {
            auto parser=profile.parser; parser.extra["options"]=profile.encodedOptions ? *profile.encodedOptions : ImportOptionsJson(profile.options).dump();
            if(profile.measurementProfile!=pl::ImportRecipe{})parser.extra["measurement_profile"]=pl::edges::importRecipeJson(profile.measurementProfile).dump();
            profiles.emplace(name,std::move(parser));
        }
        return pl::importProfilesJson(profiles);
    }
    inline std::map<std::string,ImportProfile> ReadImportProfiles(const std::string &text)
    {
        std::map<std::string,ImportProfile> result;
        for (auto &[name,parser]:pl::importProfilesFromJson(text)) {
            const auto encoded=parser.extra.at("options");
            auto options=ImportOptionsFromJson(Json::parse(encoded)); parser.extra.erase("options");
            pl::ImportRecipe recipe;if(parser.extra.contains("measurement_profile")){recipe=pl::edges::importRecipeFromJson(Json::parse(parser.extra.at("measurement_profile")));parser.extra.erase("measurement_profile");}
            result.emplace(name,ImportProfile{std::move(parser),std::move(options),encoded,std::move(recipe)});
        }
        return result;
    }
    // Legacy string fields belong to the file/Python schema, never the live worksheet.
    inline pl::Parameters SourceParameters(const Project &p, pl::Id id)
    {
        auto result=std::get<pl::Worksheet>(p.engine->object(id).data).source;
        if (const auto found=p.sources.find(id); found!=p.sources.end()) {
            const auto &source=found->second;
            auto encoded=[&](const std::string &key) {return source.encoded && source.encoded->contains(key);};
            if(source.measurementProfile && !encoded("measurement_profile"))result["measurement_profile"]=pl::edges::importRecipeJson(*source.measurementProfile).dump();
            if (source.hasRows && !encoded("source_rows")) result["source_rows"]=Json(source.rows).dump();
            for (const auto &[key,value]:source.temperatures) if (!encoded(key))
                result[key]=source.integerTemperatures.contains(key) ? Json(source.integerTemperatures.at(key)).dump() : Nullable(value).dump();
            if ((source.provenance || source.storeSourceColumnsInProvenance) && !encoded("provenance")) {
                auto metadata=source.provenance?MeasurementMetadataJson(*source.provenance):Json{{"source",result.at("path")},{"sha256",result.at("sha256")},
                    {"profile",source.profile},{"decimal",std::string(1,source.decimal)},{"temperature_K",Nullable(source.temperatures.at("temperature_K"))}};
                WriteSourceColumns(metadata,source.sourceColumns);
                if(source.parserOptions)metadata["parser_options"]=ImportOptionsJson(*source.parserOptions);
                if(!source.importColumns.empty()) {ImportedMeasurement value;value.metadata=MeasurementMetadataFromJson(metadata);value.parserOptions=source.parserOptions;value.columns=source.importColumns;metadata=ImportMeasurementJson(value);}
                result["provenance"]=metadata.dump();
            }
            if (source.encoded) for (const auto &[key,value]:*source.encoded) result[key]=value;
        }
        return result;
    }
    inline Json ProjectJson(const Project &p, bool includeEngine = true)
    {
        Validate(p);
        Json samples = Json::array(), sweeps = Json::array();
        for (const auto &s : p.samples) {
            auto value=SampleMetadataJson(s.extensions);
            value.update(Json{{"id",s.id},{"name",s.name},{"area_m2",Nullable(s.area_m2)},{"metadata",SampleMetadataJson(s.metadata)}});
            samples.push_back(std::move(value));
        }
        for (const auto &s : p.sweeps) {
            auto value=SampleMetadataJson(s.extensions);
            value.update(Json{{"id",s.id},{"sample_id",s.sample_id},{"variant","Cp_Rp"},
                {"frequency",s.frequency},{"capacitance",s.capacitance},{"resistance",s.resistance},{"temperature_K",Nullable(s.temperature_K)}});
            sweeps.push_back(std::move(value));
        }
        Json result{{"import_profiles",Json::parse(WriteImportProfiles(p.importProfiles))},{"circuits",RecordFieldJson(p.circuits)},{"schema_version",1},{"id",p.engine->id()},{"name",p.engine->name()},
            {"samples",samples},{"sweeps",sweeps},{"graph",p.graph},{"measurements",RecordFieldJson(p.measurements)},{"historical",RecordFieldJson(p.historical)},{"imports",RecordFieldJson(p.imports)},{"analyses",RecordFieldJson(p.analyses)},{"defects",RecordFieldJson(p.defects)}};
        for(const auto& [key,value]:p.extensions)result.emplace(key,ImportExtensionJson(value));
        if (includeEngine) {
            auto engine=p.engine->toJsonValue();
            for (auto &object:engine.at("objects")) if (object.contains("source")) object["source"]=SourceParameters(p,object.at("id"));
            result["engine"]=std::move(engine);
        }
        for(auto& measurement:result["measurements"]) {
            const auto found=p.sources.find(measurement.at("id").get<pl::Id>());
            if(found!=p.sources.end())WriteSourceColumns(measurement["metadata"],found->second.measurementSourceColumns);
            if(found!=p.sources.end() && found->second.parserOptions)measurement["metadata"]["parser_options"]=ImportOptionsJson(*found->second.parserOptions);
        }
        if (!p.comparisons.empty()) result["comparisons"]=RecordFieldJson(p.comparisons);
        if(!p.importHistory.empty()) {result["import_history"]=Json::array();for(const auto& r:p.importHistory)result["import_history"].push_back(ImportRecordJson(r));}
        WriteAnalysisInputs(p,result["analyses"]);
        if (result.contains("comparisons")) WriteAnalysisInputs(p,result["comparisons"]);
        // Written only when changed from the built-in values, so projects that never used these panels stay byte-identical.
        if (!(p.panelDefaults==CapLabPanelDefaults{})) result["panel_defaults"]=CapLabPanelDefaultsJson(p.panelDefaults);
        return result;
    }
    inline std::string Serialize(const Project &p) { return ProjectJson(p).dump(); }
    // Projects before capvint1 stored the fitted CV intercept as V_b_V (no Vbi model): it becomes V_int_V; Vbi waits for a named model.
    inline void UpgradeLegacyCV(AnalysisRecord& a) {
        if(a.type!="CV" || a.contains("V_int_V") || !a.contains("V_b_V"))return;
        a.V_int_V=a.V_b_V;a.V_int_standard_error_V=a.V_b_standard_error_V;a.V_b_V.reset();a.V_b_standard_error_V.reset();
        a.present.erase("V_b_V");a.present.erase("V_b_standard_error_V");a.present.insert({"V_int_V","V_int_standard_error_V"});
        a.diagnostics.emplace_back("Legacy CV: the stored V_b_V is the fitted intercept, now Vint; choose a Vbi model (lab setting) and re-run for Vbi");
    }
    inline Project ProjectFromJson(const Json &j)
    {
        if (j.at("schema_version") != 1) throw std::runtime_error("Unsupported CapLab schema; file will not be overwritten.");
        Project p;
        p.extensions=ExtraFieldsFromJson(j,{"schema_version","id","name","engine","graph","samples","sweeps","measurements",
            "historical","imports","analyses","defects","circuits","comparisons","import_profiles","import_history","panel_defaults"});
        p.importProfiles=ReadImportProfiles(j.value("import_profiles",Json::object()).dump());
        if (j.contains("panel_defaults")) p.panelDefaults=CapLabPanelDefaultsFromJson(j.at("panel_defaults"));
        for(const auto& r:j.value("import_history",Json::array()))p.importHistory.push_back(ImportRecordFromJson(r));
        auto engine=j.at("engine");
        for (auto &object:engine.at("objects")) if (object.contains("source")) {
            auto &fields=object.at("source");
            WorksheetSource source;
            pl::Parameters encoded;
            for (auto key:{"source_rows","temperature_K","temperature_header_K","temperature_filename_K","provenance","measurement_profile"})
                if (fields.contains(key)) encoded[key]=fields.at(key).get<std::string>();
            if (!encoded.empty()) source.encoded=std::make_shared<const pl::Parameters>(std::move(encoded));
            if(fields.contains("measurement_profile")){source.measurementProfile=pl::edges::importRecipeFromJson(Json::parse(fields.at("measurement_profile").get<std::string>()));fields.erase("measurement_profile");}
            if (fields.contains("source_rows")) {
                source.rows=Json::parse(fields.at("source_rows").get<std::string>()).get<std::vector<std::size_t>>();
                source.hasRows=true; fields.erase("source_rows");
            }
            for (auto key:{"temperature_K","temperature_header_K","temperature_filename_K"}) if (fields.contains(key)) {
                source.temperatures[key]=Optional(Json::parse(fields.at(key).get<std::string>())); fields.erase(key);
            }
            if (fields.contains("provenance")) {
                auto metadata=Json::parse(fields.at("provenance").get<std::string>());
                auto imported=ImportMeasurementFromJson(std::move(metadata));source.importColumns=std::move(imported.columns);source.parserOptions=std::move(imported.parserOptions);source.sourceColumns=std::move(imported.sourceColumns);
                source.profile=imported.metadata.profile;
                const auto decimal=imported.metadata.decimal;if(decimal!="." && decimal!=",")throw std::runtime_error("Invalid source decimal.");source.decimal=decimal[0];
                source.provenance=std::make_shared<const MeasurementMetadata>(std::move(imported.metadata));fields.erase("provenance");
            }
            if(source.profile.empty())source.profile=fields.value("profile",std::string{});
            if(!source.provenance && fields.contains("decimal")){const auto decimal=fields.at("decimal").get<std::string>();if(decimal!="." && decimal!=",")throw std::runtime_error("Invalid source decimal.");source.decimal=decimal[0];}
            p.sources.emplace(object.at("id").get<pl::Id>(),std::move(source));
        }
        p.engine = CreateRef<pl::Project>(pl::Project::fromJsonValue(engine));
        if (j.at("id") != p.engine->id() || j.at("name") != p.engine->name()) throw std::runtime_error("Project identity mismatch.");
        p.graph = j.at("graph").get<pl::Id>();
        for (const auto &s : j.at("samples")) p.samples.push_back({s.at("id").get<pl::Id>(),s.at("name").get<std::string>(),Optional(s.at("area_m2")),SampleMetadataFromJson(s.value("metadata",Json::object())),ExtraFieldsFromJson(s,{"id","name","area_m2","metadata"})});
        for (const auto &s : j.at("sweeps"))
        {
            if (s.at("variant") != "Cp_Rp") throw std::runtime_error("Unsupported sweep variant.");
            p.sweeps.push_back({s.at("id").get<pl::Id>(),s.at("sample_id").get<pl::Id>(),s.at("frequency").get<pl::Id>(),
                s.at("capacitance").get<pl::Id>(),s.at("resistance").get<pl::Id>(),Optional(s.at("temperature_K")),
                ExtraFieldsFromJson(s,{"id","sample_id","variant","frequency","capacitance","resistance","temperature_K"})});
        }
        for(auto m:j.value("measurements",Json::array())) {
            auto& metadata=m.at("metadata");auto raw=SourceColumnsFromJson(metadata);
            auto& source=p.sources[m.at("id").get<pl::Id>()];
            source.measurementSourceColumns=SameSourceColumns(raw,source.sourceColumns)?source.sourceColumns:std::move(raw);
            metadata.erase("source_columns");metadata.erase("source_column_rows");
            if(metadata.contains("parser_options")){source.parserOptions=ImportOptionsFromJson(metadata.at("parser_options"));metadata.erase("parser_options");}
            MeasurementRecord record;ReadRecordField(m,record);p.measurements.push_back(std::move(record));
        }
        ReadRecordField(j.value("historical",Json::array()),p.historical);
        ReadRecordField(j.value("imports",Json::array()),p.imports);
        auto analyses = j.value("analyses",Json::array());
        ReadRecordField(j.value("defects",Json::array()),p.defects);
        for(const auto& c:j.value("circuits",Json::array()))p.circuits.push_back(CircuitRecordFromJson(c));
        auto comparisons = j.value("comparisons",Json::array());
        ReadAnalysisInputs(p,analyses);ReadRecordField(analyses,p.analyses); ReadAnalysisInputs(p,comparisons);ReadRecordField(comparisons,p.comparisons);
        for(auto& a:p.analyses)UpgradeLegacyCV(a);
        Validate(p);
        return p;
    }
    inline Project Parse(const std::string &text) { return ProjectFromJson(Json::parse(text)); }
    struct CapLabDocument : DocumentState
    {
        std::uint64_t handle = 0;
        Project project;
        pl::Id selectedSample=0, selectedMeasurement=0, selectedDefect=0, selectedAnalysis=0, selectedCircuit=0;
        std::uint64_t selectionRevision=0;
        std::uint64_t inputRevision=0;
        std::string selectionKind;
        pl::Id identityHighWater=0;
        // Each document retains at most 50 steps / 128 MiB (Core keeps one oversized newest step).
        static constexpr std::size_t UndoSteps=50, UndoBytes=128*1024*1024;
        UndoStack history;
        CapLabDocument() {history.SetLimits(UndoSteps,UndoBytes);}
        void Changed() { ++revision; }
        void Saved(const Path &target, std::uint64_t expected) { MarkSaved(target, expected); }
        bool Opened(Project next, const Path &source, std::uint64_t expected)
        {
            if (revision != expected) return false;
            Validate(next);
            project = std::move(next); ++revision; MarkSaved(source, revision);
            return true;
        }
    };
}
