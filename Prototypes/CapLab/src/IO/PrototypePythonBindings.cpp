#include "Core/ScientificRuntime/Python/OperationErrorJson.hpp"
#include "IO/PrototypePythonBindings.hpp"
#include "IO/PythonSession.hpp"
#include "IO/CapLabMaterials.hpp"
#include <sst/plotlab/edges/ViewJson.hpp>
#include "IO/ImportGroupsJson.hpp"
#include "IO/ImportScript.hpp"
#include "Core/Platform/ProcessRunner.hpp"
#include "Domain/CapLabBundleImport.hpp"
#include "Domain/CapLabSourceOperations.hpp"
#include "Domain/CapLabAnalysis.hpp"
#include "IO/AnalysisResultJson.hpp"
#include "CapLabCommands.hpp"
#include "Core/Threading/ThreadAffinity.hpp"
#include "sst/plotlab/host/PlotExport.hpp"
#include "sst/plotlab/host/PlotRaster.hpp"
#include <thread>
#include <sst/plotlab/SnapshotJson.hpp>
#include <sst/physics/capacitance.hpp>
#include <sst/physics/arrhenius.hpp>
#include <sst/physics/materials.hpp>
#include <sst/physics/walter.hpp>
#include <sst/math/linear_fit.hpp>
#include <fstream>
#include <mutex>
#include <unordered_map>
#include "Core/ScientificRuntime/Python/PythonApi.hpp"
#include "Core/ScientificRuntime/Python/PythonGilScope.hpp"
#include "Core/ScientificRuntime/Python/PythonInterpreter.hpp"
#if DS_PYTHON_CAPI_AVAILABLE
#include <nanobind/nanobind.h>
#include "sst/plotlab/host/PlotEditingPython.hpp"
#include <nanobind/stl/string.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/function.h>
#include <nanobind/stl/vector.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/array.h>
#include <nanobind/stl/unique_ptr.h>
#include <nanobind/stl/map.h>
#include <nanobind/stl/variant.h>
#include "IO/ScientificPython.hpp"
#include "IO/RecordPython.hpp"
#include "IO/ImportOptionsPython.hpp"
namespace {
SST::Prototypes::CapLab::Json SourceDiffJson(const SST::Prototypes::CapLab::ImportSourceDiff& d,const SST::Prototypes::CapLab::Project& before,const SST::Prototypes::CapLab::Project& after) {
    using namespace SST::Prototypes::CapLab;
    if(!d.source.empty())return {{"measurement_id",d.measurementId},{"source",d.source},{"provenance_only",true}};
    Json cells=Json::array();
    auto value=[](const auto& v)->Json{if(!v)return nullptr;return std::visit([](const auto& n)->Json{return n;},*v);};
    auto metadata=[&](const Project& p) {auto result=MeasurementMetadataJson(SourceMetadata(p,d.measurementId));if(const auto source=p.sources.find(d.measurementId);source!=p.sources.end())WriteSourceColumns(result,source->second.sourceColumns);return result;};
    for(const auto& cell:d.changes.cells)cells.push_back({{"column",d.names.at(cell.column)},{"unit",d.units.at(cell.column)},{"row_index",cell.row},{"before",value(cell.before)},{"after",value(cell.after)}});
    return {{"measurement_id",d.measurementId},{"old_rows",d.oldRows},{"new_rows",d.newRows},{"changed_cells",d.changes.changedCells},
        {"cell_changes",cells},{"cell_changes_truncated",d.changes.changedCells>cells.size()},{"grid_changed",d.changes.gridChanged},
        {"unchanged",d.changes.unchanged},{"local_edits",d.changes.localEdits},{"schema_changed",d.changes.schemaChanged},{"can_apply",d.changes.canApply},
        {"old_sha256",d.oldSha256},{"new_sha256",d.newSha256},{"old_metadata",metadata(before)},{"new_metadata",metadata(after)}};
}
SST::Prototypes::CapLab::ImportSourceDiff SourceDiffFromJson(const SST::Prototypes::CapLab::Json& j) {
    using namespace SST::Prototypes::CapLab;ImportSourceDiff d;d.measurementId=j.at("measurement_id");d.source=j.value("source",std::string{});
    d.oldRows=j.value("old_rows",std::size_t{});d.newRows=j.value("new_rows",std::size_t{});d.changes.changedCells=j.value("changed_cells",std::size_t{});
    d.changes.gridChanged=j.value("grid_changed",false);d.changes.localEdits=j.value("local_edits",false);d.changes.unchanged=j.value("unchanged",false);
    d.changes.schemaChanged=j.value("schema_changed",false);d.changes.canApply=j.value("can_apply",true);return d;
}
nanobind::dict WalterSpectrumPython(sst::physics::WalterSpectrum result) {
    namespace nb=nanobind;
    auto array=[](std::vector<double> values) {
        return SST::Prototypes::CapLab::Python::View(std::make_shared<const std::vector<double>>(std::move(values)));
    };
    nb::dict out;
    out["energy_eV"]=array(std::move(result.energy_eV));
    out["field_factor_V_m_C"]=array(std::move(result.factor));
    out["density_cm3_eV"]=array(std::move(result.density_cm3_eV));
    out["quality"]=nb::cast(std::move(result.quality));
    return out;
}
nanobind::dict WalterIntegralPython(const sst::physics::WalterIntegral &r, double lo, double hi, bool compat) {
    namespace nb=nanobind;
    nb::dict out;
    out["density_cm3"]=nb::cast(r.density_cm3); out["segments"]=nb::cast(r.segments); out["gaps"]=nb::cast(r.gaps);
    out["range_eV"]=nb::cast(std::vector<double>{lo,hi}); out["semantics"]=compat ? "ProPho-minus-trapz" : "ascending-clipped-trapezoids";
    return out;
}
nanobind::object PythonValue(const SST::Prototypes::CapLab::Json &value) {
    namespace nb=nanobind;
    if (value.is_null()) return nb::none();
    if (value.is_boolean()) return nb::bool_(value.get<bool>());
    if (value.is_number_unsigned()) return nb::int_(value.get<std::uint64_t>());
    if (value.is_number_integer()) return nb::int_(value.get<std::int64_t>());
    if (value.is_number_float()) return nb::float_(value.get<double>());
    if (value.is_string()) return nb::cast(value.get_ref<const std::string &>());
    if (value.is_array()) {
        nb::list result;
        for (const auto &v : value) result.append(PythonValue(v));
        return result;
    }
    nb::dict result;
    for (const auto &[key,v] : value.items()) result[nb::cast(key)]=PythonValue(v);
    return result;
}
template<class T> SST::Prototypes::CapLab::Json ArrayValue(const nanobind::ndarray<nanobind::numpy,const T,nanobind::c_contig,nanobind::device::cpu>& array,std::size_t axis,std::size_t& offset) {
    using SST::Prototypes::CapLab::Json;
    if(axis==array.ndim()) {const T value=array.data()[offset++];if constexpr(std::is_floating_point_v<T>)if(!std::isfinite(value))return nullptr;return value;}
    auto result=Json::array();auto& values=result.get_ref<Json::array_t&>();values.reserve(array.shape(axis));
    for(std::size_t i=0;i<array.shape(axis);++i)values.push_back(ArrayValue(array,axis+1,offset));return result;
}
SST::Prototypes::CapLab::Json AnalysisValue(nanobind::handle value) {
    namespace nb=nanobind;
    using namespace SST::Prototypes::CapLab;
    if (value.is_none()) return nullptr;
    if (nb::isinstance<nb::bool_>(value)) return nb::cast<bool>(value);
    if (nb::isinstance<nb::int_>(value)) return nb::cast<bool>(value.attr("__lt__")(0)) ? Json(nb::cast<std::int64_t>(value)) : Json(nb::cast<std::uint64_t>(value));
    if (nb::isinstance<nb::float_>(value)) {
        const auto v=nb::cast<double>(value);
        if (!std::isfinite(v)) throw std::runtime_error("Nonfinite analysis output");
        return v;
    }
    if (nb::isinstance<nb::str>(value)) return nb::cast<std::string>(value);
    if (nb::isinstance<nb::ndarray<nb::ro>>(value)) {
        const auto any=nb::cast<nb::ndarray<nb::ro>>(value);std::size_t offset=0;
        if(any.dtype()==nb::dtype<std::uint64_t>())return ArrayValue(nb::cast<nb::ndarray<nb::numpy,const std::uint64_t,nb::c_contig,nb::device::cpu>>(value),0,offset);
        if(any.dtype()==nb::dtype<std::int64_t>())return ArrayValue(nb::cast<nb::ndarray<nb::numpy,const std::int64_t,nb::c_contig,nb::device::cpu>>(value),0,offset);
        return ArrayValue(nb::cast<nb::ndarray<nb::numpy,const double,nb::c_contig,nb::device::cpu>>(value),0,offset);
    }
    if (PyIndex_Check(value.ptr())) {
        auto integer=nb::steal<nb::object>(PyNumber_Index(value.ptr()));
        if(!integer.is_valid())throw nb::python_error();
        return AnalysisValue(integer);
    }
    if (nb::isinstance<nb::dict>(value)) {
        Json result=Json::object();
        for (const auto &[key,v] : nb::borrow<nb::dict>(value)) result[nb::cast<std::string>(key)]=AnalysisValue(v);
        return result;
    }
    if (!nb::isinstance<nb::list>(value) && !nb::isinstance<nb::tuple>(value)) throw std::runtime_error("Unsupported analysis output type");
    Json result=Json::array();
    for (auto v : nb::borrow<nb::iterable>(value)) result.push_back(AnalysisValue(v));
    return result;
}
nanobind::object BufferPythonValue(const SST::Prototypes::CapLab::Json& value) {
    namespace nb=nanobind;using namespace SST::Prototypes::CapLab;
    if(value.is_array()) {
        if(!value.empty() && std::all_of(value.begin(),value.end(),[](const auto& v){return v.is_number() || v.is_null();})) {
            if(std::all_of(value.begin(),value.end(),[](const auto& v){return v.is_number_unsigned();})) {
                return nb::cast(Python::View(std::make_shared<const std::vector<std::uint64_t>>(value.get<std::vector<std::uint64_t>>())));
            }
            std::vector<double> numbers;numbers.reserve(value.size());
            for(const auto& v:value)numbers.push_back(v.is_null()?std::numeric_limits<double>::quiet_NaN():v.template get<double>());
            return nb::cast(Python::View(std::make_shared<const std::vector<double>>(std::move(numbers))));
        }
        nb::list out;for(const auto& v:value)out.append(BufferPythonValue(v));return out;
    }
    if(value.is_object()) {nb::dict out;for(const auto& [key,v]:value.items())out[nb::cast(key)]=BufferPythonValue(v);return out;}
    return PythonValue(value);
}
nanobind::dict MeasurementPython(const SST::Prototypes::CapLab::AnalysisMeasurementData& m) {
    namespace nb=nanobind;using namespace SST::Prototypes::CapLab;
    auto value=nb::cast<nb::dict>(Python::RecordPython(m.metadata));nb::list columns;
    if(m.sampleMetadata)value["sample_metadata"]=Python::RecordPython(*m.sampleMetadata);
    if(m.parserOptions)value["parser_options"]=Python::ImportOptionsPython(*m.parserOptions);
    for(const auto& c:m.columns)columns.append(Python::View(c));
    value["columns"]=columns;if(m.rowIds)value["row_ids"]=Python::View(m.rowIds);
    return value;
}
nanobind::dict RecipePython(const sst::plotlab::ImportRecipe& r) {
    namespace nb=nanobind;using namespace SST::Prototypes::CapLab;
    nb::dict out;out["schema_version"]=r.schemaVersion;out["index_base"]=0;out["encoding"]=r.encoding;
    out["name"]=r.name;out["version"]=r.version;out["reference"]=r.reference;
    out["preamble_lines"]=r.preambleLines;out["timeout_s"]=r.timeoutSeconds;
    out["delimiter"]=r.options.delimiter?std::string(1,r.options.delimiter):"";out["decimal"]=r.options.decimal?std::string(1,r.options.decimal):"";
    out["header"]=static_cast<int>(r.options.header);out["units_row"]=static_cast<int>(r.options.units);out["extra"]=nb::cast(r.options.extra);
    nb::list mapping,variables,resolutions;nb::dict hooks;
    for(const auto& m:r.mapping) {nb::dict v;v["source"]=m.sourceName;v["name"]=m.outputName;v["units"]=m.units;v["role"]=static_cast<int>(m.role);v["required"]=m.required;v["numeric"]=m.numeric;mapping.append(v);}
    for(std::size_t i=0;i<r.hooks.size();++i) {const auto& h=r.hooks[i];nb::dict v;v["source"]=h.source;v["reference"]=h.reference;v["version"]=h.version;v["numbers"]=nb::cast(h.numbers);v["strings"]=nb::cast(h.strings);hooks[sst::plotlab::importStageNames[i]]=v;}
    for(const auto& rule:r.variables) {
        nb::dict v;v["id"]=rule.id;v["field"]=rule.field;v["delimiter"]=rule.delimiter;v["prefix"]=rule.prefix;v["suffix"]=rule.suffix;
        v["key"]=rule.key;v["units"]=rule.units;v["source"]=static_cast<int>(rule.source);v["token"]=rule.token;v["start"]=rule.start;
        v["length"]=rule.length;v["line"]=rule.line;v["numeric"]=rule.numeric;v["required"]=rule.required;v["confirm"]=rule.confirm;variables.append(v);
    }
    for(const auto& resolution:r.resolutions) {nb::dict v;v["path"]=resolution.path;v["field"]=resolution.field;v["rule"]=resolution.rule;v["reason"]=resolution.reason;v["manual"]=Python::RecordPython(resolution.manual);resolutions.append(v);}
    out["mapping"]=mapping;out["hooks"]=hooks;out["variables"]=variables;out["resolutions"]=resolutions;return out;
}
void SourceColumnsPython(nanobind::dict out,const std::shared_ptr<const SST::Prototypes::CapLab::SourceColumnData>& source) {
    namespace nb=nanobind;using namespace SST::Prototypes::CapLab;
    if(!source)return;
    if(source->columns) {nb::list columns;for(const auto& c:*source->columns)columns.append(Python::View(c));out["source_columns"]=columns;}
    if(source->rows)out["source_column_rows"]=Python::Copy<std::size_t>(*source->rows);
}
nanobind::dict SourceExportPython(const SST::Prototypes::CapLab::Project& p,sst::plotlab::Id id) {
    namespace nb=nanobind;using namespace SST::Prototypes::CapLab;
    auto out=nb::cast<nb::dict>(nb::cast(std::get<pl::Worksheet>(p.engine->object(id).data).source));
    const auto found=p.sources.find(id);if(found==p.sources.end())return out;
    const auto& source=found->second;
    if(source.measurementProfile)out["measurement_profile"]=RecipePython(*source.measurementProfile);
    if(source.hasRows)out["source_rows"]=Python::Copy<std::size_t>(source.rows);
    for(const auto& [key,v]:source.temperatures)out[nb::cast(key)]=source.integerTemperatures.contains(key)?nb::cast(source.integerTemperatures.at(key)):Python::RecordPython(v);
    if(source.provenance || source.storeSourceColumnsInProvenance) {
        nb::dict metadata;
        if(source.provenance)metadata=nb::cast<nb::dict>(Python::RecordPython(*source.provenance));
        else {metadata["source"]=out["path"];metadata["sha256"]=out["sha256"];metadata["profile"]=source.profile;metadata["decimal"]=std::string(1,source.decimal);metadata["temperature_K"]=Python::RecordPython(source.temperatures.at("temperature_K"));}
        SourceColumnsPython(metadata,source.sourceColumns);
        if(source.parserOptions)metadata["parser_options"]=Python::ImportOptionsPython(*source.parserOptions);
        if(!source.importColumns.empty()) {nb::list columns;for(const auto& c:source.importColumns)columns.append(Python::View(c));metadata["columns"]=columns;}
        out["provenance"]=metadata;
    }
    // Already encoded file fields are retained verbatim; new values stay typed until export.
    if(source.encoded)for(const auto& [key,value]:*source.encoded)out[nb::cast(key)]=value;
    return out;
}
nanobind::dict MeasurementExportPython(const SST::Prototypes::CapLab::AnalysisMeasurementData& m) {
    auto out=MeasurementPython(m);SourceColumnsPython(out,m.sourceColumns);return out;
}
nanobind::dict AnalysisExportPython(const SST::Prototypes::CapLab::Project& p,const SST::Prototypes::CapLab::AnalysisRecord& a) {
    namespace nb=nanobind;using namespace SST::Prototypes::CapLab;
    auto out=nb::cast<nb::dict>(Python::RecordPython(a));
    if(const auto c=p.analysisCircuits.find(a.id);c!=p.analysisCircuits.end()) {
        if(c->second.circuit)out["circuit"]=Python::RecordPython(*c->second.circuit);
        if(c->second.initial)out["initial_circuit"]=Python::RecordPython(*c->second.initial);
    }
    const auto stored=p.analysisInputs.find(a.id);
    if(stored!=p.analysisInputs.end()) {nb::list inputs;for(const auto& m:stored->second)inputs.append(MeasurementExportPython(m));out["inputs"]=inputs;}
    if(a.contains("settings")) {
        auto settings=nb::borrow<nb::dict>(out["settings"]);
        auto restore=[&](const char* key,const auto& headers) {
            if(stored==p.analysisInputs.end() || !settings.contains(key))return;
            auto list=nb::borrow<nb::list>(settings[key]);
            for(std::size_t i=0;i<headers.size();++i)for(const auto& input:stored->second)if(headers[i]==input.metadata){list[i]=MeasurementExportPython(input);break;}
        };
        restore("measurements",a.settings.measurements);restore("point_inputs",a.settings.point_inputs);
        if(a.settings.contains("source_analyses")){nb::list sources;for(const auto& source:a.settings.source_analyses)sources.append(AnalysisExportPython(p,source));settings["source_analyses"]=sources;}
    }
    if(a.contains("source_analyses")){nb::list sources;for(const auto& source:a.source_analyses)sources.append(AnalysisExportPython(p,source));out["source_analyses"]=sources;}
    return out;
}
template<class T> void CollectExportMarkers(const T& value,const std::string& path,nanobind::dict& out) {
    using namespace SST::Prototypes::CapLab;
    if constexpr(std::is_base_of_v<RecordFields,T>) {
        for(const auto& [key,marker]:value.arrayMarkers)out[nanobind::cast(path+"/"+key)]=Python::ExtensionPython(marker);
        value.fields([&](const char* key,const auto& field){if(value.contains(key))CollectExportMarkers(field,path+"/"+RecordFields::MarkerKey(key),out);});
    } else if constexpr(requires {typename T::element_type;}) {
        if constexpr(std::is_base_of_v<RecordFields,typename T::element_type>)if(value)CollectExportMarkers(*value,path,out);
    } else if constexpr(requires {value.has_value();}) {if(value)CollectExportMarkers(*value,path,out);}
    else if constexpr(requires {std::variant_size<T>::value;})std::visit([&](const auto& item){CollectExportMarkers(item,path,out);},value);
    else if constexpr(requires {typename T::value_type;value.capacity();} && !std::is_same_v<T,std::string>) {
        if constexpr(!std::is_arithmetic_v<typename T::value_type>)for(std::size_t i=0;i<value.size();++i)CollectExportMarkers(value[i],path+"/"+std::to_string(i),out);
    }
}
nanobind::dict ProjectExportPython(const SST::Prototypes::CapLab::Project& p) {
    namespace nb=nanobind;using namespace SST::Prototypes::CapLab;
    Validate(p);auto out=nb::cast<nb::dict>(Python::RecordPython(p.extensions));
    out["schema_version"]=1;out["id"]=p.engine->id();out["name"]=p.engine->name();out["graph"]=p.graph;
    nb::list samples,sweeps,measurements,analyses,comparisons,history;nb::dict profiles;
    for(const auto& s:p.samples) {auto v=nb::cast<nb::dict>(Python::RecordPython(s.extensions));v["id"]=s.id;v["name"]=s.name;v["area_m2"]=Python::RecordPython(s.area_m2);v["metadata"]=Python::RecordPython(s.metadata);samples.append(v);}
    for(const auto& s:p.sweeps) {auto v=nb::cast<nb::dict>(Python::RecordPython(s.extensions));v["id"]=s.id;v["sample_id"]=s.sample_id;v["variant"]="Cp_Rp";v["frequency"]=s.frequency;v["capacitance"]=s.capacitance;v["resistance"]=s.resistance;v["temperature_K"]=Python::RecordPython(s.temperature_K);sweeps.append(v);}
    for(const auto& m:p.measurements) {
        auto v=nb::cast<nb::dict>(Python::RecordPython(m));auto metadata=nb::borrow<nb::dict>(v["metadata"]);
        if(const auto source=p.sources.find(m.id);source!=p.sources.end()){SourceColumnsPython(metadata,source->second.measurementSourceColumns);if(source->second.parserOptions)metadata["parser_options"]=Python::ImportOptionsPython(*source->second.parserOptions);}
        measurements.append(v);
    }
    for(const auto& a:p.analyses)analyses.append(AnalysisExportPython(p,a));
    for(const auto& c:p.comparisons) {
        auto v=nb::cast<nb::dict>(Python::RecordPython(c));
        if(const auto stored=p.analysisInputs.find(c.graph_id);stored!=p.analysisInputs.end()){nb::list inputs;for(const auto& m:stored->second)inputs.append(MeasurementExportPython(m));v["inputs"]=inputs;}
        comparisons.append(v);
    }
    for(const auto& [name,profile]:p.importProfiles) {
        const auto& parser=profile.parser;nb::dict v,extra=nb::cast<nb::dict>(nb::cast(parser.extra));
        extra["options"]=profile.encodedOptions?nb::cast(*profile.encodedOptions):nb::cast(Python::ImportOptionsPython(profile.options));
        if(profile.measurementProfile!=pl::ImportRecipe{})extra["measurement_profile"]=RecipePython(profile.measurementProfile);
        v["delimiter"]=std::string(1,parser.delimiter);v["decimal"]=std::string(1,parser.decimal);v["header"]=static_cast<int>(parser.header);v["units"]=static_cast<int>(parser.units);v["extra"]=extra;profiles[nb::cast(name)]=v;
    }
    for(const auto& r:p.importHistory) {
        nb::dict v;v["operation"]=r.refreshMeasurement?"reimport":"import";v["path"]=r.path;v["decimal"]=std::string(1,r.decimal);
        v["options"]=Python::ImportOptionsPython(r.options);v["measurement_profile"]=RecipePython(r.recipe);v["confirm_metadata_conflicts"]=r.confirmMetadata;
        if(r.temperatureK)v["temperature_override_K"]=*r.temperatureK;if(r.targetSample)v["target_sample_id"]=r.targetSample;
        if(!r.targetSampleName.empty())v["target_sample_name"]=r.targetSampleName;
        if(r.refreshMeasurement){v["measurement_id"]=r.refreshMeasurement;v["replace_local"]=r.replaceLocal;v["accept_grid"]=r.acceptGrid;}history.append(v);
    }
    out["samples"]=samples;out["sweeps"]=sweeps;out["measurements"]=measurements;out["analyses"]=analyses;
    out["historical"]=Python::RecordPython(p.historical);out["imports"]=Python::RecordPython(p.imports);out["defects"]=Python::RecordPython(p.defects);
    out["circuits"]=Python::RecordPython(p.circuits);out["import_profiles"]=profiles;
    if(!p.comparisons.empty())out["comparisons"]=comparisons;if(!p.importHistory.empty())out["import_history"]=history;
    return out;
}

struct PythonCommandResult {
    bool ok=false;
    std::optional<SST::StructuredError> error;
    SST::Prototypes::CapLab::Json details;
};
PythonCommandResult CommandResult(SST::Prototypes::CapLab::Json value) {
    PythonCommandResult result;result.ok=value.at("ok");
    if(value.contains("error") && !value.at("error").is_null()) {
        const auto& e=value.at("error");SST::StructuredError error;
        error.category=SST::ErrorCategory::Validation;
        for(int category=0;category<=static_cast<int>(SST::ErrorCategory::UnsupportedVersion);++category)
            if(e.value("category",std::string{})==SST::ErrorCategoryName(static_cast<SST::ErrorCategory>(category)))error.category=static_cast<SST::ErrorCategory>(category);
        error.code=e.value("canonical_code",e.at("code").get<std::string>());error.userMessage=e.at("message");
        error.technicalDetails=e.value("details",std::string{});error.suggestion=e.value("suggestion",std::string{});
        error.fieldPath=e.value("field_path",std::string{});error.jobId=e.value("job_id",std::uint64_t{});error.runId=e.value("run_id",std::string{});
        error.retryable=e.value("retryable",false);result.error=std::move(error);
    }
    for(const char* key:{"ok","error","project","workspace","draft","source_draft"})value.erase(key);
    result.details=std::move(value);return result;
}
// A caller-supplied operation ID lets another Python thread send the Core cancel command.
std::mutex runningMutex;
std::unordered_map<std::string,std::function<bool()>> runningOperations;
struct RunningOperation {
    std::string id;
    explicit RunningOperation(const std::string &id, std::function<bool()> cancel) : id(id) {
        if (id.empty()) return;
        if (id.size()>128) {cancel(); throw std::runtime_error("operation_id exceeds 128 characters");}
        std::lock_guard lock(runningMutex);
        if (runningOperations.contains(id)) {cancel(); throw std::runtime_error("operation_id already running");}
        runningOperations.emplace(id,std::move(cancel));
    }
    ~RunningOperation() {
        if (!id.empty()) {std::lock_guard lock(runningMutex); runningOperations.erase(id);}
    }
};
SST::Prototypes::CapLab::Json CancelRequest(const SST::Prototypes::CapLab::Json& r) {
    using SST::Prototypes::CapLab::Json;const std::string id=r.at("operation_id");
    std::lock_guard lock(runningMutex);const auto it=runningOperations.find(id);
    if(it==runningOperations.end() || !it->second())
        return Json{{"ok",false},{"error",{{"code","not_running"},{"message","No cancellable operation with this operation_id"}}}};
    return Json{{"ok",true},{"error",nullptr}};
}
SST::Prototypes::CapLab::Json ExecuteRequest(SST::Prototypes::CapLab::PythonSession& session,const SST::Prototypes::CapLab::Json& r,const SST::Prototypes::CapLab::Json* legacyProject=nullptr) {
    using namespace SST::Prototypes::CapLab;
    auto& state=session.state;const auto& jobs=session.jobs;const auto& bus=session.bus;const auto& commands=session.commands;
    const bool legacy=legacyProject!=nullptr;const Json empty;const auto& original=legacy?*legacyProject:empty;
        using namespace SST;
        // Same Core command/job/main-thread acceptance path as the panel.
        Json response;
        try {
            const std::string operation=r.at("operation");
            if (operation=="cancel")return CancelRequest(r);
            if (!SST::Threading::IsMainThread()) throw std::runtime_error("CapLab operations require the Core main thread; cancel may run from another thread");
            const std::string operationId=r.value("operation_id",std::string{});
            if (operationId.size()>128) throw std::runtime_error("operation_id exceeds 128 characters");
            if (legacy && r.contains("workspace")) state.RestoreWorkspace(r.at("workspace"));
            if (operation!="select" && r.contains("selection")) state.Select(r.at("selection"));
            const auto analysisCount=state.Document().project.analyses.size();
            if (operation=="plot_edit") {
                const auto layer=r.at("layer_id").get<pl::Id>();
                const auto edit=SST::PlotEditingPython::Decode(r.at("edit"),*state.Document().project.engine,layer);
                const auto result=ExecuteCapLabPlotEdit(state,layer,edit);
                if (!result) return Json{{"ok",false},{"error",{{"code",result.Error().code},{"message",result.Error().technicalDetails}}}};
            } else if (operation=="tree" || operation=="select") {
                CommandContext context; context.Set("edit",operation=="tree" ? r.at("edit") : r.at("selection"));
                const auto result=commands->Execute(CommandID{operation=="tree" ? "caplab.tree" : "caplab.select"},std::move(context));
                if (!result) return Json{{"ok",false},{"project",(legacy ? ProjectJson(state.Document().project) : Json(nullptr))},
                    {"error",{{"code",result.Error().code},{"message",result.Error().technicalDetails}}}};
            } else if (operation=="new" || operation=="activate" || operation=="close" || operation=="close_decision" || operation=="workspace") {
                CommandContext context; context.Set("request",r);
                const auto result=commands->Execute(CommandID{"caplab.workspace"},std::move(context));
                if (!result) return Json{{"ok",false},{"workspace",(legacy ? state.WorkspaceJson() : Json(nullptr))},{"project",(legacy ? ProjectJson(state.Document().project) : Json(nullptr))},
                    {"error",{{"code",result.Error().code},{"message",result.Error().technicalDetails}}}};
                if (state.activeJob) { session.Wait(); state.OnUpdate(0); }
                if (state.failure) return Json{{"ok",false},{"workspace",(legacy ? state.WorkspaceJson() : Json(nullptr))},{"project",(legacy ? ProjectJson(state.Document().project) : Json(nullptr))},
                    {"error",{{"code",state.failure->code},{"message",state.status}}}};
            } else if (operation=="plot") {
                if (r.contains("view")) state.plotView=pl::decodeView(r.at("view"));
                state.analysisOptions=r;
                if (r.value("cancel",false)) (void)jobs->PauseAllJobs();
                const auto result=commands->Execute(CommandID{"caplab.plot"});
                if (!result) throw std::runtime_error(result.Error().technicalDetails);
                bus->ProcessQueue(); const auto id=state.activeJob;
                if (r.value("cancel",false)) {(void)commands->Execute(CommandID{"caplab.cancel"}); (void)jobs->ResumeAllJobs();}
                {RunningOperation running(operationId,[&] {return bool(commands->Execute(CommandID{"caplab.cancel"}));}); session.Wait();}
                state.OnUpdate(0);
                const auto job=jobs->GetJob(id);
                if (!job || job->status!=JobStatus::Completed || state.failure)
                    return Json{{"ok",false},{"project",original},{"error",SST::PythonBoundary::LegacyJobError(job,"plot_failed",state.status)}};
                response["graph_id"]=state.Document().project.graph;

            } else if (operation=="profile") {
                if (r.contains("options")) state.importOptions=ImportOptionsFromJson(r.at("options"));
                if (r.contains("decimal")) {
                    const auto decimal=r.at("decimal").get<std::string>();
                    if (decimal!="." && decimal!=",") throw std::runtime_error("decimal must be . or ,");
                    state.decimal=decimal[0];
                }
                CommandContext context; context.Set("request",r);
                const auto result=commands->Execute(CommandID{"caplab.profile"},std::move(context));
                if (!result) throw std::runtime_error(result.Error().technicalDetails);
                response["options"]=ImportOptionsJson(state.importOptions);
                response["decimal"]=std::string(1,state.decimal);
            } else if (operation=="reimport" || operation=="relink" || operation=="accept_source") {
                state.sourceMetadataConfirmed=r.value("confirm_metadata_conflicts",false);
                if (operation=="accept_source") {
                    if(legacy) {
                    const auto &draft=r.at("draft");
                    if (ProjectJson(state.Document().project)!=draft.at("base_project")) throw std::runtime_error("Stale source diff");
                    state.sourceDraft=ProjectFromJson(draft.at("project")); state.sourceDiff=SourceDiffFromJson(draft.at("diff"));
                    if(draft.at("diff").contains("import_preview"))state.sourceImported=ImportDataFromJson(draft.at("diff").at("import_preview"));
                    state.sourceReplaceLocal=r.value("replace_local",false);state.sourceAcceptGrid=r.value("accept_grid",false);
                    state.sourceRelink=draft.at("provenance_only"); state.sourceRevision=state.Document().revision;
                    } else if(!state.sourceDraft) throw std::runtime_error("Missing source draft");
                    state.sourceReplaceLocal=r.value("replace_local",false);state.sourceAcceptGrid=r.value("accept_grid",false);
                    if(!state.sourceRelink) {
                        auto checked=state.EditSnapshot();
                        state.sourceDiff=ReplaceMeasurement(checked,state.sourceDiff.measurementId,state.sourceImported.value());
                        state.sourceDraft=std::move(checked);
                    }
                    const auto result=commands->Execute(CommandID{"caplab.accept_source"});
                    if (!result) return Json{{"ok",false},{"project",original},{"error",{{"code",result.Error().code},{"message",result.Error().technicalDetails}}}};
                } else {
                    state.sourceMeasurement=r.at("measurement_id").get<pl::Id>();
                    if (operation=="reimport" && !r.contains("path") && SourceMetadata(state.Document().project,state.sourceMeasurement).source.empty())
                        throw std::runtime_error("Re-import requires a source path.");
                    if (r.value("cancel",false)) (void)jobs->PauseAllJobs();
                    CommandContext context;
                    if (r.contains("path")) {
                        const auto path=r.at("path").get<std::string>();
                        if (path.empty()) throw std::runtime_error("Source path must not be empty");
                        context.Set("path",Path::FromResolved(std::filesystem::u8path(path)));
                    }
                    if (operation=="relink" && !r.contains("path")) throw std::runtime_error("Relink requires path");
                    const auto result=commands->Execute(CommandID{operation=="relink" ? "caplab.relink" : "caplab.reimport"},std::move(context));
                    if (!result) throw std::runtime_error(result.Error().technicalDetails);
                    bus->ProcessQueue();
                    const auto id=state.activeJob;
                    if (!id) throw std::runtime_error(state.status);
                    if (r.value("cancel",false)) {(void)commands->Execute(CommandID{"caplab.cancel"}); (void)jobs->ResumeAllJobs();}
                    {RunningOperation running(operationId,[&] {return bool(commands->Execute(CommandID{"caplab.cancel"}));}); session.Wait();}
                    state.OnUpdate(0);
                    if (!state.sourceDraft) return Json{{"ok",false},{"project",original},
                        {"error",SST::PythonBoundary::LegacyJobError(jobs->GetJob(id),"caplab.source",state.status)}};
                    if(legacy) {
                    response["source_draft"]={{"base_project",(legacy ? ProjectJson(state.Document().project) : Json(nullptr))},{"project",ProjectJson(*state.sourceDraft)},
                        {"diff",SourceDiffJson(state.sourceDiff,state.Document().project,*state.sourceDraft)},{"provenance_only",state.sourceRelink}};
                    if(state.sourceImported)response["source_draft"]["diff"]["import_preview"]=ImportDataJson(*state.sourceImported);
                    }
                }
            } else if (operation=="export" || operation=="save" || operation=="save_as" || operation=="open" || operation=="import" || operation=="preview") {
                const auto path=r.contains("path") ? Path::FromResolved(std::filesystem::u8path(r.at("path").get<std::string>())) : Path{};
                std::vector<Path> sources;
                if (r.contains("paths")) {
                    if (!r.at("paths").is_array()) throw std::runtime_error("paths must be an array of strings");
                    for (const auto &p : r.at("paths")) {
                        const auto value=p.get<std::string>();
                        if (value.empty()) throw std::runtime_error("Source paths must not be empty");
                        sources.push_back(Path::FromResolved(std::filesystem::u8path(value)));
                    }
                }
                if (operation!="import" && operation!="preview" && path.Empty()) throw std::runtime_error("Provide path");
                if (path.Empty() && sources.empty()) throw std::runtime_error("Provide path or paths");
                if(r.contains("measurement_profile"))state.measurementProfile=pl::edges::importRecipeFromJson(r.at("measurement_profile"));
                state.validateImport=operation=="import" || !r.value("sample_only",false) || r.value("validate",false);
                if ((operation=="import" || operation=="preview") && r.contains("options")) state.importOptions=ImportOptionsFromJson(r.at("options"));
                if (r.contains("format_profile")) {
                    const auto &profile=state.Document().project.importProfiles.at(r.at("format_profile").get<std::string>());
                    state.importOptions=profile.options; state.decimal=profile.parser.decimal;
                }
                if (r.contains("graph_id")) state.Document().project.graph=r.at("graph_id").get<pl::Id>();
                Validate(state.Document().project);
                const auto extension=path.Native().extension();
                if (operation=="export" && (extension==".png" || extension==".svg" || extension==".pdf")) {
                    state.exportDpi=r.value("dpi",300.0);
                    auto view = [&](const Json& request, pl::Id graph) {
                        if (!request.contains("ranges") && !request.contains("view")) {
                            auto saved=state.GraphView(graph);
                            if (!saved.viewport) throw std::runtime_error("Provide resolved ranges or render and save this graph before export.");
                            return saved;
                        }
                        const auto b=(request.contains("ranges") ? request.at("ranges") : request.at("view").at("ranges")).get<std::vector<double>>();
                        if (b.size()!=4) throw std::runtime_error("Plot export requires four resolved preview ranges");
                        auto out=request.contains("view") ? pl::decodeView(request.at("view")) : sst::ui::plot::PlotViewState{};
                        out.viewport=sst::ui::plot::Bounds{b[0],b[1],b[2],b[3]};
                        for (const auto& v : request.value("visibility",Json::array())) {
                            const auto id=v.at("plot_id").get<pl::Id>();
                            const auto layer=state.Document().project.engine->object(id).parent;
                            if (state.Document().project.engine->object(layer).parent!=graph) throw std::runtime_error("Visibility plot_id belongs to another graph");
                            out.visibility[state.Document().project.engine->series(id).id]=v.at("visible").get<bool>();
                        }
                        auto ticks=[&](const char* key, auto& values) {
                            for (const auto& t : request.value(key,Json::array())) values.push_back({t.at("value"),t.value("label",""),t.value("major",true)});
                        };
                        ticks("x_ticks",out.xTicks); ticks("y_ticks",out.yTicks);
                        return out;
                    };
                    if (r.contains("graphs")) {
                        if (!r.at("graphs").is_array() || r.at("graphs").empty()) throw std::runtime_error("Select graphs for batch export");
                        for (const auto& graph : r.at("graphs")) {
                            const auto id=graph.at("graph_id").get<pl::Id>();
                            state.exportGraphs.push_back(id); state.graphViews[id]=view(graph,id);
                        }
                    } else state.view=view(r,state.Document().project.graph);
                }
                if (r.contains("decimal")) {
                    const auto decimal=r.at("decimal").get<std::string>();
                    if (decimal!="." && decimal!=",") throw std::runtime_error("decimal must be . or ,");
                    state.decimal=decimal[0];
                }
                if (r.value("cancel",false)) (void)jobs->PauseAllJobs();
                if(operation=="export")PlotRaster::Start();
                const auto result=commands->Execute(CommandID{operation=="export" ? "caplab.export" : operation=="save_as" ? "caplab.save_as" : operation=="save" ? "caplab.save" : operation=="preview" || operation=="import" ? "caplab.preview" : "caplab.open"},[&] {
                    CommandContext c; c.Set("path",path); c.Set("paths",sources); c.Set("recursive",r.value("recursive",false)); return c;
                }());
                if (!result) throw std::runtime_error(result.Error().technicalDetails);
                bus->ProcessQueue(); const auto id=state.activeJob;
                if (r.value("cancel",false)) {
                    (void)commands->Execute(CommandID{"caplab.cancel"}); (void)jobs->ResumeAllJobs();
                }
                {
                    RunningOperation running(operationId,[&] { return bool(commands->Execute(CommandID{"caplab.cancel"})); });
                    if(operation=="export")while(true) {
                        const auto job=jobs->GetJob(id);if(!job || (job->status!=JobStatus::Queued && job->status!=JobStatus::Running))break;
                        PlotRaster::Pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    }
                    session.Wait();
                }
                state.OnUpdate(0);
                const auto job=jobs->GetJob(id);
                if ((!job && state.failure) || (job && job->status!=JobStatus::Completed))
                    return Json{{"ok",false},{"workspace",(legacy ? state.WorkspaceJson() : Json(nullptr))},{"project",original},{"error",SST::PythonBoundary::LegacyJobError(job,operation+"_failed",state.status)}};
                state.importTargetSample=r.value("target_sample_id",pl::Id{0});
                response["target_sample_name"]=r.value("target_sample_name",std::string{});
                response["groups"]=ImportGroupsJson(state.ImportGroups(legacy));
                response["sources"]=Json::array();
                if(legacy) for (const auto &item : state.sourcePreviews) {
                    Json error=nullptr;
                    if (item.error) error={{"code",item.error->code},{"message",item.error->technicalDetails}};
                    response["sources"].push_back({{"source_id",item.source.path.Utf8()},{"path",item.source.path.Utf8()},
                        {"root",item.source.root.Utf8()},{"fully_validated",item.value && item.value->fullyValidated},{"preview",item.value ? ImportDataJson(*item.value) : Json(nullptr)},{"error",error}});
                }
                if (operation=="import" && !state.sourcePreviews.empty()) {
                    state.metadataConfirmed=r.value("confirm_metadata_conflicts",false);
                    state.importTargetSample=r.value("target_sample_id",pl::Id{0});
                    if (r.contains("source_ids")) {
                        if (!r.at("source_ids").is_array()) throw std::runtime_error("source_ids must be an array of strings");
                        state.selectedSources.clear(); std::set<std::string> seen;
                        for (const auto &id : r.at("source_ids")) {
                            const auto key=id.get<std::string>(); bool found=false;
                            if (!seen.insert(key).second) throw std::runtime_error("Duplicate source_id");
                            for (int i=0;i<static_cast<int>(state.sourcePreviews.size());++i)
                                if (state.sourcePreviews[i].source.path.Utf8()==key) { state.selectedSources.push_back(i); found=true; break; }
                            if (!found) throw std::runtime_error("Unknown source_id");
                        }
                    } else for (const auto &item : state.sourcePreviews) if (item.error) {
                        response.update(Json{{"ok",false},{"project",original},
                            {"error",{{"code","import_failed"},{"message",item.error->technicalDetails}}}});
                        return response;
                    }
                    // A filename is a suggestion; headless callers confirm metadata through options.
                    for (int i=0;i<static_cast<int>(state.sourcePreviews.size());++i) {
                        const auto &value=state.sourcePreviews[i].value;
                        if (value && !value->bundle) state.sourceTemperatures[i]=value->measurement.metadata.temperature_K;
                    }
                    if (state.preview && !state.preview->bundle) state.temperature=state.preview->measurement.metadata.temperature_K;
                    if(r.contains("temperature_override_K")) {
                        state.temperature=Optional(r.at("temperature_override_K"));
                        for(auto& temperature:state.sourceTemperatures)temperature=state.temperature;
                    }
                    CommandContext context;
                    if (r.contains("target_sample_name")) context.Set("target_sample_name",r.at("target_sample_name").get<std::string>());
                    const auto imported=commands->Execute(CommandID{"caplab.import"},std::move(context));
                    if (!imported) {
                        response.update(Json{{"ok",false},{"project",original},{"error",{{"code","caplab.import"},{"message",state.status}}}});
                        return response;
                    }
                }
                response["export"]=state.graphExport.graphs.empty() ? RecordFieldJson(state.exportResult) : (legacy ? GraphExportJson(state.graphExport) : Json(nullptr));
            } else if (operation=="edit_defect" || operation=="area" || operation=="delete_measurement") {
                CommandContext context;
                std::string command="caplab.defect";
                if (operation=="area") { command="caplab.area"; context.Set("sample_id",r.at("sample_id").get<pl::Id>()); context.Set("area_m2",r.at("area_m2").get<double>()); }
                else {command=operation=="delete_measurement" ? "caplab.measurement" : "caplab.defect"; context.Set("edit",operation=="delete_measurement" ? Json{{"measurement_id",r.at("measurement_id")}} : r.at("edit"));}
                const auto result=commands->Execute(CommandID{command},std::move(context));
                if (!result) throw std::runtime_error(result.Error().technicalDetails);
            } else if (operation=="edit_circuit") {
                SST::CommandContext context; context.Set("edit",r.at("edit"));
                const auto result=commands->Execute(SST::CommandID{"caplab.circuit"},std::move(context));
                if (!result) throw std::runtime_error(result.Error().technicalDetails);
            } else if (operation=="accept_fit" || operation=="accept_preview") {
                if(legacy) {
                const auto &draft=r.at("draft");
                if (ProjectJson(state.Document().project)!=draft.at("base_project")) throw std::runtime_error("Stale fit draft");
                state.analysisDraft=ProjectFromJson(draft.at("project"));
                state.analysisRevision=state.Document().revision;
                } else if(!state.analysisDraft) throw std::runtime_error("Missing analysis draft");
                const auto result=commands->Execute(SST::CommandID{"caplab.accept_analysis"});
                if (!result) throw std::runtime_error(result.Error().technicalDetails);
            } else if (operation=="simulate" || operation=="fit" || operation=="walter" || operation=="integrate_saved_walter" || operation=="analyze") {
                if (r.value("cancel",false) && !jobs->PauseAllJobs()) throw std::runtime_error("Cannot pause job queue");
                state.analysisOptions=r.at("settings"); state.analysisOptions["type"]=operation=="analyze" ? r.at("settings").at("type").get<std::string>() : operation=="walter" ? "Walter" : operation=="integrate_saved_walter" ? "WalterSaved" : "Circuit";
                state.analysisOptions["fit"]=operation=="fit";
                const auto result=commands->Execute(SST::CommandID{"caplab.analyze"});
                if (!result) throw std::runtime_error(result.Error().technicalDetails);
                bus->ProcessQueue();
                if (r.value("cancel",false)) {
                    (void)commands->Execute(SST::CommandID{"caplab.cancel"});
                    (void)jobs->ResumeAllJobs();
                }
                if (!state.activeJob) throw std::runtime_error(state.status);
                const auto id=state.activeJob;
                {
                    RunningOperation running(operationId,[&] {
                        return bool(commands->Execute(SST::CommandID{"caplab.cancel"}));
                    });
                    session.Wait();
                }
                state.OnUpdate(0);
                const auto job=jobs->GetJob(id);
                if (!job || job->status!=SST::JobStatus::Completed || (!state.analysisDraft && state.Document().project.analyses.size()!=analysisCount+1))
                    return Json{{"ok",false},{"project",original},
                        {"error",SST::PythonBoundary::LegacyJobError(job,operation=="analyze" ? "analysis_failed" : operation=="fit" ? "fit_failed" : (operation=="walter" || operation=="integrate_saved_walter") ? "walter_failed" : "simulation_failed",state.status)}};
            } else throw std::runtime_error("Unknown CapLab operation");
            if(legacy) response["draft"]=state.analysisDraft ? Json{{"base_project",original},
                {"project",ProjectJson(*state.analysisDraft)}} : Json(nullptr);
            if(legacy) response["workspace"]=(legacy ? state.WorkspaceJson() : Json(nullptr));
            response["selection"]=state.SelectionJson();
            response["ok"]=true;response["error"]=nullptr;
            if(legacy)response["project"]=ProjectJson(state.Document().project);
            response["has_analysis_draft"]=state.analysisDraft.has_value();
            response["has_source_draft"]=state.sourceDraft.has_value();
        } catch (const std::exception &e) {
            if(SST::Threading::IsMainThread() && state.activeJob) {(void)jobs->RequestCancel(state.activeJob);(void)jobs->ResumeAllJobs();session.Wait();state.OnUpdate(0);}
            response={{"ok",false},{"error",{{"code","invalid_request"},{"message",e.what()}}}};
        }
        return response;
}
}
NB_MODULE(sst_caplab, module)
{
    SST::PlotEditingPython::Bind<SST::Prototypes::CapLab::CapLabWorkflow>(module);
    using namespace SST::Prototypes::CapLab;
    Python::BindScientific(module);
    namespace nb=nanobind;
    nb::class_<SST::StructuredError>(module,"OperationError")
        .def_ro("code",&SST::StructuredError::code).def_ro("message",&SST::StructuredError::userMessage)
        .def_ro("details",&SST::StructuredError::technicalDetails).def_ro("suggestion",&SST::StructuredError::suggestion)
        .def_ro("field_path",&SST::StructuredError::fieldPath).def_ro("job_id",&SST::StructuredError::jobId)
        .def_prop_ro("category",[](const SST::StructuredError& e){return SST::ErrorCategoryName(e.category);})
        .def_ro("retryable",&SST::StructuredError::retryable);
    nb::class_<PythonCommandResult>(module,"CommandResult")
        .def_ro("ok",&PythonCommandResult::ok).def_ro("error",&PythonCommandResult::error)
        .def_prop_ro("details",[](const PythonCommandResult& r){return BufferPythonValue(r.details);});
    nb::class_<AnalysisMeasurementData>(module,"Measurement")
        .def_prop_ro("id",[](const AnalysisMeasurementData& m){return m.metadata.id;})
        .def_prop_ro("sample_id",[](const AnalysisMeasurementData& m){return m.metadata.sample_id;})
        .def_prop_ro("names",[](const AnalysisMeasurementData& m){return m.metadata.names;})
        .def_prop_ro("units",[](const AnalysisMeasurementData& m){return m.metadata.units;})
        .def_prop_ro("columns",[](const AnalysisMeasurementData& m){nb::list out;for(const auto& c:m.columns)out.append(Python::View(c));return out;})
        .def_prop_ro("row_ids",[](const AnalysisMeasurementData& m){return m.rowIds?nb::cast(Python::View(m.rowIds)):nb::none();})
        .def_prop_ro("metadata",[](const AnalysisMeasurementData& m){return Python::RecordPython(m.metadata);});
    nb::class_<AnalysisResult>(module,"AnalysisResult")
        .def_prop_ro("id",[](const AnalysisResult& r){return r.record.id;})
        .def_prop_ro("type",[](const AnalysisResult& r){return r.record.type;})
        .def_prop_ro("model",[](const AnalysisResult& r){return r.record.model;})
        .def_prop_ro("status",[](const AnalysisResult& r){return r.record.status;})
        .def_prop_ro("cv_settings",[](const AnalysisResult& r){return r.record.settings;})
        .def_prop_ro("cv_quality",[](const AnalysisResult& r){return r.record.cv_quality;})
        .def_prop_ro("N_m3",[](const AnalysisResult& r){return r.record.N_m3;})
        .def_prop_ro("V_b_V",[](const AnalysisResult& r){return r.record.V_b_V;})
        .def_ro("inputs",&AnalysisResult::inputs)
        .def_prop_ro("values",[](const AnalysisResult& r){auto out=nb::cast<nb::dict>(Python::RecordPython(r.record));if(r.circuitData.circuit)out["circuit"]=Python::RecordPython(*r.circuitData.circuit);if(r.circuitData.initial)out["initial_circuit"]=Python::RecordPython(*r.circuitData.initial);return out;})
        .def("as_dict",[](const AnalysisResult& r){return PythonValue(AnalysisRecordJson(r));});
    nb::class_<ImportedMeasurement>(module,"ImportedMeasurement")
        .def_prop_ro("metadata",[](const ImportedMeasurement& m){return Python::RecordPython(m.metadata);})
        .def_prop_ro("columns",[](const ImportedMeasurement& m){nb::list out;for(const auto& c:m.columns)out.append(Python::View(c));return out;});
    nb::class_<ImportedSample>(module,"ImportedSample")
        .def_ro("name",&ImportedSample::name).def_ro("area_m2",&ImportedSample::areaM2).def_ro("measurements",&ImportedSample::measurements);
    nb::class_<ImportData>(module,"ImportPreview")
        .def_ro("bundle",&ImportData::bundle).def_ro("fully_validated",&ImportData::fullyValidated)
        .def_ro("measurement",&ImportData::measurement).def_ro("samples",&ImportData::samples)
        .def_prop_ro("metadata",[](const ImportData& p){return Python::RecordPython(p.metadata);});
    nb::class_<SST::ImportPreviewItem<ImportData>>(module,"ImportSource")
        .def_prop_ro("source_id",[](const SST::ImportPreviewItem<ImportData>& s){return s.source.path.Utf8();})
        .def_prop_ro("root",[](const SST::ImportPreviewItem<ImportData>& s){return s.source.root.Utf8();})
        .def_ro("preview",&SST::ImportPreviewItem<ImportData>::value).def_ro("error",&SST::ImportPreviewItem<ImportData>::error);
    nb::class_<pl::ImportCellDiff>(module,"ImportCellDiff")
        .def_ro("row",&pl::ImportCellDiff::row).def_ro("column",&pl::ImportCellDiff::column)
        .def_ro("before",&pl::ImportCellDiff::before).def_ro("after",&pl::ImportCellDiff::after);
    nb::class_<pl::ImportDiff>(module,"ImportDiff")
        .def_ro("unchanged",&pl::ImportDiff::unchanged).def_ro("schema_changed",&pl::ImportDiff::schemaChanged)
        .def_ro("grid_changed",&pl::ImportDiff::gridChanged).def_ro("local_edits",&pl::ImportDiff::localEdits)
        .def_ro("metadata_changed",&pl::ImportDiff::metadataChanged).def_ro("can_apply",&pl::ImportDiff::canApply)
        .def_ro("changed_cells",&pl::ImportDiff::changedCells).def_ro("cells",&pl::ImportDiff::cells);
    nb::class_<ImportSourceDiff>(module,"SourceDiff")
        .def_ro("measurement_id",&ImportSourceDiff::measurementId).def_ro("old_rows",&ImportSourceDiff::oldRows)
        .def_ro("new_rows",&ImportSourceDiff::newRows).def_ro("source",&ImportSourceDiff::source)
        .def_ro("names",&ImportSourceDiff::names).def_ro("units",&ImportSourceDiff::units)
        .def_ro("old_sha256",&ImportSourceDiff::oldSha256).def_ro("new_sha256",&ImportSourceDiff::newSha256)
        .def_ro("changes",&ImportSourceDiff::changes);
    module.def("analyze_cv_data",[](nb::dict input,nb::dict settings,nb::object width,std::function<bool()> cancel,std::function<void(double)> progress){
        auto measurement=[](nb::dict value) {
            AnalysisMeasurementData m;auto metadata=nb::cast<nb::dict>(value.attr("copy")());
            const auto numpy=nb::module_::import_("numpy");
            for(auto column:nb::borrow<nb::iterable>(value["columns"])) {
                const auto array=nb::cast<Python::Array>(numpy.attr("ascontiguousarray")(column,nb::arg("dtype")="float64"));
                m.columns.push_back(std::make_shared<const std::vector<double>>(array.data(),array.data()+array.size()));
            }
            metadata.attr("pop")("columns");metadata.attr("pop")("row_ids",nb::none());
            metadata.attr("pop")("source_columns",nb::none());metadata.attr("pop")("source_column_rows",nb::none());
            m.metadata=Python::RecordFromPython<MeasurementMetadata>(metadata);
            std::vector<Id> rows;for(auto id:nb::borrow<nb::iterable>(value.contains("row_ids")?value["row_ids"]:value["source_rows"]))rows.push_back(nb::cast<Id>(id));
            m.rowIds=std::make_shared<const std::vector<Id>>(std::move(rows));return m;
        };
        if(!settings.contains("material") || settings["material"].is_none())throw std::invalid_argument("Select a material");
        const auto m=measurement(input);AnalysisMeasurementData xd;if(!width.is_none())xd=measurement(nb::cast<nb::dict>(width));
        if(settings.contains("as_bias_V") && !settings["as_bias_V"].is_none() && !std::isfinite(nb::cast<double>(settings["as_bias_V"])))throw std::invalid_argument("Invalid AS bias");
        const auto options=Python::RecordFromPython<AnalysisSettings>(settings);
        SST::JobContext context({}, {}, {}, {}, cancel);auto result=AnalyzeCV(m,options,xd,context);progress(1.);
        auto out=nb::cast<nb::dict>(Python::RecordPython(result.record));nb::list inputs;inputs.append(input);
        if(!xd.empty() && xd.metadata.id!=m.metadata.id)inputs.append(width);out["inputs"]=inputs;
        nb::list plots;for(auto& plot:result.plots){nb::dict p;p["name"]=plot.name;p["x_label"]=plot.xLabel;p["y_label"]=plot.yLabel;nb::list curves;
            for(auto& curve:plot.curves){nb::dict c;c["name"]=curve.name;c["x"]=Python::View(std::make_shared<const std::vector<double>>(std::move(curve.x)));c["y"]=Python::View(std::make_shared<const std::vector<double>>(std::move(curve.y)));c["fit"]=curve.fit;curves.append(c);}p["curves"]=curves;plots.append(p);}
        out["plots"]=plots;return out;
    },nb::arg("measurement"),nb::arg("settings"),nb::arg("width").none(),nb::arg("cancelled"),nb::arg("progress"));
    auto cvRange=nb::class_<CVRangeSettings>(module,"CVRangeSettings").def(nb::init<>());
#define BIND_CV_RANGE(name) cvRange.def_rw(#name,&CVRangeSettings::name);
    CAPLAB_CVRANGE_FIELDS(BIND_CV_RANGE)
#undef BIND_CV_RANGE
    auto cvQuality=nb::class_<CVRangeQuality>(module,"CVRangeQuality");
#define BIND_CV_QUALITY(name) cvQuality.def_ro(#name,&CVRangeQuality::name);
    CAPLAB_CVQUALITY_FIELDS(BIND_CV_QUALITY)
#undef BIND_CV_QUALITY
    auto cvSettings=nb::class_<AnalysisSettings>(module,"CVSettings").def(nb::init<>());
#define BIND_CV_SETTING(name) cvSettings.def_prop_rw(#name,[](const AnalysisSettings& o){return o.name;},[](AnalysisSettings& o,decltype(AnalysisSettings::name) v){o.name=std::move(v);o.include(#name);});
    BIND_CV_SETTING(measurement_id) BIND_CV_SETTING(range_V)
    BIND_CV_SETTING(material) BIND_CV_SETTING(reference_band) BIND_CV_SETTING(project_material)
    BIND_CV_SETTING(xd_source) BIND_CV_SETTING(xd_policy) BIND_CV_SETTING(xd_description)
    BIND_CV_SETTING(xd_manual_m) BIND_CV_SETTING(as_bias_V) BIND_CV_SETTING(xd_measurement_id) BIND_CV_SETTING(cv_range)
#undef BIND_CV_SETTING
    using CVRowIds=nb::ndarray<nb::numpy,const Id,nb::ndim<1>,nb::c_contig,nb::device::cpu>;
    cvSettings.def_prop_rw("excluded_row_ids",[](const AnalysisSettings& o){return Python::Copy<Id>(o.excluded_row_ids);},
        [](AnalysisSettings& o,CVRowIds ids){o.excluded_row_ids.assign(ids.data(),ids.data()+ids.size());o.include("excluded_row_ids");},nb::rv_policy::reference);
    nb::class_<AnalysisMaterial>(module,"CVMaterial").def(nb::init<>())
        .def_prop_rw("eps_r",[](const AnalysisMaterial& m){return m.eps_r;},[](AnalysisMaterial& m,double v){m.eps_r=v;m.include("eps_r");})
        .def_prop_rw("source",[](const AnalysisMaterial& m){return m.source;},[](AnalysisMaterial& m,std::string v){m.source=std::move(v);m.include("source");})
        .def_prop_rw("N_ref_m3",[](const AnalysisMaterial& m){return m.N_ref_m3;},[](AnalysisMaterial& m,std::optional<double> v){m.N_ref_m3=v;m.include("N_ref_m3");})
        .def_prop_rw("reference_band",[](const AnalysisMaterial& m){return m.reference_band;},[](AnalysisMaterial& m,std::optional<std::string> v){m.reference_band=std::move(v);m.include("reference_band");});
    nb::class_<CVRangeCandidate>(module,"CVRangeCandidate")
        .def_ro("settings",&CVRangeCandidate::settings).def_ro("quality",&CVRangeCandidate::quality)
        .def_ro("N_m3",&CVRangeCandidate::N_m3).def_ro("V_b_V",&CVRangeCandidate::V_b_V)
        .def_ro("slope",&CVRangeCandidate::slope).def_ro("intercept",&CVRangeCandidate::intercept);
    nb::enum_<CVProposalStatus>(module,"CVProposalStatus").value("Ready",CVProposalStatus::Ready).value("NeedsInput",CVProposalStatus::NeedsInput);
    nb::class_<CVRangeProposal>(module,"CVRangeProposal")
        .def_ro("status",&CVRangeProposal::status).def_ro("settings",&CVRangeProposal::settings)
        .def_ro("candidates",&CVRangeProposal::candidates).def_ro("reasons",&CVRangeProposal::reasons)
        .def_ro("scanned_windows",&CVRangeProposal::scanned_windows).def_ro("experimental",&CVRangeProposal::experimental);
    nb::class_<PythonSession>(module,"Session")
        .def(nb::init<>())
        .def_static("from_dict",[](nb::dict project){auto session=std::make_unique<PythonSession>();session->state.Document().project=ProjectFromJson(AnalysisValue(project));return session;})
        .def("to_dict",[](const PythonSession& s){PythonSession::RequireMainThread();return PythonValue(ProjectJson(s.state.Document().project));})
        .def("execute",[](PythonSession& s,nb::dict request){
            const auto r=AnalysisValue(request);Json response;
            {nb::gil_scoped_release release;response=ExecuteRequest(s,r);if(SST::Threading::IsMainThread())s.bus->ProcessQueue();}
            return CommandResult(std::move(response));
        })
        .def("suggest_cv_range",[](PythonSession& s,AnalysisSettings settings){
            {nb::gil_scoped_release release;s.RunCV(std::move(settings),true);}return *s.state.cvProposal;
        })
        .def("preview_cv",[](PythonSession& s,AnalysisSettings settings){nb::gil_scoped_release release;s.RunCV(std::move(settings),false);})
        .def("preview_cv_candidate",[](PythonSession& s,std::size_t index){
            PythonSession::RequireMainThread();
            nb::gil_scoped_release release;
            const auto result=s.state.PreviewCV(index);if(!result)throw std::invalid_argument(result.Error().technicalDetails);
            s.bus->ProcessQueue();s.Wait();s.state.OnUpdate(0);
            if(!s.state.analysisDraft)throw std::runtime_error(s.state.status);
        })
        .def("accept_preview",[](PythonSession& s){PythonSession::RequireMainThread();PythonCommandResult out;
            const auto r=s.commands->Execute(SST::CommandID{"caplab.accept_analysis"});out.ok=bool(r);if(!r)out.error=r.Error();s.bus->ProcessQueue();return out;
        })
        .def("discard_preview",[](PythonSession& s){PythonSession::RequireMainThread();(void)s.commands->Execute(SST::CommandID{"caplab.cancel"});})
        .def_prop_ro("cv_proposal",[](const PythonSession& s){PythonSession::RequireMainThread();return s.state.cvProposal;})
        .def_prop_ro("has_analysis_draft",[](const PythonSession& s){PythonSession::RequireMainThread();return s.state.analysisDraft.has_value();})
        .def("undo",&PythonSession::Undo)
        .def("redo",&PythonSession::Redo)
        .def("measurement",[](const PythonSession& s,pl::Id id){PythonSession::RequireMainThread();return AnalysisMeasurement(s.state.Document().project,id);})
        .def("column",[](const PythonSession& s,pl::Id id){
            PythonSession::RequireMainThread();const auto object=s.state.Document().project.engine->objects().at(id);
            auto values=std::shared_ptr<const std::vector<double>>(object,&std::get<std::vector<double>>(std::get<pl::Column>(object->data).values()));
            return Python::View(std::move(values));
        })
        .def("analysis",[](const PythonSession& s,pl::Id id){
            PythonSession::RequireMainThread();const auto& p=s.state.analysisDraft?*s.state.analysisDraft:s.state.Document().project;
            for(const auto& record:p.analyses)if(record.id==id) {AnalysisResult r;r.record=record;r.inputs=p.analysisInputs.at(id);if(const auto c=p.analysisCircuits.find(id);c!=p.analysisCircuits.end())r.circuitData=c->second;return r;}
            throw std::invalid_argument("Missing analysis result");
        })
        .def_prop_ro("analysis_ids",[](const PythonSession& s){PythonSession::RequireMainThread();const auto& p=s.state.analysisDraft?*s.state.analysisDraft:s.state.Document().project;std::vector<pl::Id> ids;for(const auto& a:p.analyses)ids.push_back(a.id);return ids;})
        .def_prop_ro("sources",[](const PythonSession& s){PythonSession::RequireMainThread();return s.state.sourcePreviews;})
        .def_prop_ro("source_diff",[](const PythonSession& s)->std::optional<ImportSourceDiff>{PythonSession::RequireMainThread();if(!s.state.sourceDraft)return {};return s.state.sourceDiff;})
        .def_prop_ro("project_ids",[](const PythonSession& s){PythonSession::RequireMainThread();std::vector<std::uint64_t> ids;for(const auto& d:s.state.workspace.projects)ids.push_back(d.handle);return ids;})
        .def_prop_ro("project_id",[](const PythonSession& s){PythonSession::RequireMainThread();return s.state.workspace.active;})
        .def_prop_ro("revision",[](const PythonSession& s){PythonSession::RequireMainThread();return s.state.Document().revision;});
    module.def("project_from_preview", [](const std::string &preview, std::optional<double> temperature)
    {
        Project project;
        const auto j = ImportDataFromJson(Json::parse(preview));
        if (j.bundle) { BundleChange change(project,j); }
        else { ImportChange change(project,j.measurement,temperature,CFTemplate{}); }
        return Serialize(project);
    });
    module.def("project_from_preview_dict", [](nb::dict preview,std::optional<double> temperature) {
        Project project;const auto imported=ImportDataFromJson(AnalysisValue(preview));
        if(imported.bundle){BundleChange change(project,imported);}else{ImportChange change(project,imported.measurement,temperature,CFTemplate{});}
        return PythonValue(ProjectJson(project));
    });
    module.def("cv_linear_fit", [](const std::vector<double> &x, const std::vector<double> &y) {
        try {
        const auto f=Python::FitCv(x,y).linear;
        return Json{{"slope",f.slope},{"intercept",f.intercept},{"covariance",f.covariance},
            {"dof",f.degreesOfFreedom},{"sum_squared_residuals",f.chiSquared}}.dump();
        } catch(const std::invalid_argument& e){throw std::runtime_error(e.what());}
    });
    module.def("arrhenius_fit", [](const std::vector<double> &t, const std::vector<double> &rate, bool compat) {
        try {
        const auto fit=Python::FitArrhenius(t,rate,compat);const auto& f=fit.fit;const auto& l=f.linearFit;
        return Json{{"E_a_eV",f.activationEnergyEv},{"prefactor",f.prefactor},{"slope",l.slope},{"intercept",l.intercept},
            {"covariance",l.degreesOfFreedom ? Json(f.covariance) : Json(nullptr)},
            {"linear_covariance",l.degreesOfFreedom ? Json(l.covariance) : Json(nullptr)},
            {"dof",l.degreesOfFreedom},{"sum_squared_residuals",l.chiSquared},{"inverse_temperature_K",*fit.inverseTemperature},{"log_rate",*fit.logRate}}.dump();
        } catch(const std::invalid_argument& e){throw std::runtime_error(e.what());}
    });
    module.def("walter_point", [](double omega, double t, double prefactor, double vb, double ef, double xd, double d, bool compat) {
        try {
            const auto p=sst::physics::walterPoint(omega,t,prefactor,vb,ef,xd,d,compat ? sst::physics::WalterModel::ProPhoCompat : sst::physics::WalterModel::LinearField1996);
            return Json{{"energy_eV",p.energy_eV},{"field_factor_V_m_C",p.factor},{"density_cm3_eV",p.density_cm3_eV},{"quality","valid"}}.dump();
        } catch (const std::domain_error &e) {
            const double energy=sst::physics::k_B_over_q*t*(std::log(prefactor)+(compat ? 0 : 2*std::log(t))-std::log(omega));
            return Json{{"energy_eV",energy},{"field_factor_V_m_C",nullptr},{"density_cm3_eV",nullptr},{"quality",e.what()}}.dump();
        }
    });
    module.def("walter_integral", [](const std::vector<double> &e, const std::vector<std::optional<double>> &n, double lo, double hi, bool compat) {
        std::vector<double> values; for (const auto &v : n) values.push_back(v.value_or(std::numeric_limits<double>::quiet_NaN()));
        const auto r=sst::physics::integrateWalter(e,values,lo,hi,compat);
        return Json{{"density_cm3",Nullable(r.density_cm3)},{"segments",r.segments},{"gaps",r.gaps},
            {"range_eV",{lo,hi}},{"semantics",compat ? "ProPho-minus-trapz" : "ascending-clipped-trapezoids"}}.dump();
    });
    using Array=nanobind::ndarray<nanobind::numpy,const double,nanobind::ndim<1>,nanobind::c_contig,nanobind::device::cpu>;
    module.def("walter_spectrum", [](Array omega, Array derivative, double t, double prefactor, double vb, double ef, double xd, bool compat) {
        auto result=sst::physics::walterSpectrum({omega.data(),omega.size()},{derivative.data(),derivative.size()},
            t,prefactor,vb,ef,xd,compat ? sst::physics::WalterModel::ProPhoCompat : sst::physics::WalterModel::LinearField1996);
        auto out=WalterSpectrumPython(std::move(result));
        for(const char* key:{"energy_eV","field_factor_V_m_C","density_cm3_eV"})out[key]=out[key].attr("copy")();
        return out;
    });
    const auto walterMeasurement=[](Array omega, Array derivative, double t, double prefactor, double vb, double ef, double xd, bool compat,
        std::array<double,2> energyRange, std::optional<std::array<double,2>> integrationRange) {
        auto result=sst::physics::walterMeasurement({omega.data(),omega.size()},{derivative.data(),derivative.size()},
            t,prefactor,vb,ef,xd,compat ? sst::physics::WalterModel::ProPhoCompat : sst::physics::WalterModel::LinearField1996,energyRange,integrationRange);
        auto out=WalterSpectrumPython(std::move(result.spectrum));
        out["selected_indices"]=Python::View(std::make_shared<const std::vector<std::size_t>>(std::move(result.selectedIndices)));
        out["integral"]=WalterIntegralPython(result.integral,result.integrationRange_eV[0],result.integrationRange_eV[1],compat);
        return out;
    };
    module.def("walter_measurement_values",walterMeasurement);
    module.def("walter_measurement",[walterMeasurement](Array omega,Array derivative,double t,double prefactor,double vb,double ef,double xd,bool compat,
        std::array<double,2> range,std::optional<std::array<double,2>> integration) {
        auto out=walterMeasurement(omega,derivative,t,prefactor,vb,ef,xd,compat,range,integration);
        for(const char* key:{"energy_eV","field_factor_V_m_C","density_cm3_eV"})out[key]=out[key].attr("copy")();
        out["selected_indices"]=out["selected_indices"].attr("tolist")();return out;
    });
    module.def("walter_integral_values", [](Array energy, Array density, double lo, double hi, bool compat) {
        const auto r=sst::physics::integrateWalter({energy.data(),energy.size()},{density.data(),density.size()},lo,hi,compat);
        return WalterIntegralPython(r,lo,hi,compat);
    });
    module.def("compat_sigma", &sst::physics::proPhoCaptureCrossSection);
    module.def("area_inverse_square", &sst::physics::areaInverseCapacitanceSquared);
    module.def("capacitance_from_inverse_square", &sst::physics::capacitanceFromAreaInverseSquare);
    const auto constants=[] {nb::dict out;out["q_C"]=sst::physics::q;out["eps0_F_m"]=sst::physics::eps0;
        out["kappa_eV_K"]=sst::physics::k_B_over_q;out["k_B_J_K"]=sst::physics::k_B;out["source"]="CODATA 2022 / SI; SST-Physics constants.hpp";return out;};
    module.def("constants_data",constants);
    module.def("constants",[constants]{return AnalysisValue(constants()).dump();});
    module.def("width", &sst::physics::depletionWidth);
    module.def("cv_density", &sst::physics::cvDensity);
    module.def("dlcp_density", &sst::physics::dlcpDensity);
    module.def("fermi_energy", &sst::physics::bulkFermiEnergy);
    module.def("measurement", [](const std::string &text, pl::Id id) { return MeasurementJson(AnalysisMeasurement(Parse(text),id)).dump(); });
    module.def("edit_defect", [](const std::string &text, const std::string &edit) {
        auto p=Parse(text); EditDefect(p,Json::parse(edit)); RefreshAnalyses(p); return Serialize(p);
    });
    module.def("refresh", [](const std::string &text) { auto p=Parse(text); RefreshAnalyses(p); return Serialize(p); });
    const auto compatMaterial=[] {
        const auto mat=ReadCapLabCompatMaterial();nb::dict out,eps,ref;
        eps["value"]=mat.eps_r;eps["source"]=mat.source;ref["value"]=*mat.N_ref_m3;ref["source"]=*mat.reference_source;
        out["eps_r"]=eps;out["N_ref_m3"]=ref;return out;
    };
    module.def("compat_material_data",compatMaterial);
    module.def("compat_material",[compatMaterial]{return AnalysisValue(compatMaterial()).dump();});
    const auto materials=[](double temperature) {
        nb::list out;
        sst::physics::MaterialLibrary library;
        library.mergeProjectFile(MaterialDataPath());
        for (const auto &m : library.list()) {
            if (!m.eps_r) continue;
            nb::dict value;value["name"]=m.name;value["eps_r"]=m.eps_r->value;value["eps_source"]=m.eps_r->source;
            value["Nc300_cm3"]=m.Nc300?nb::cast(m.Nc300->value):nb::none();value["Nv300_cm3"]=m.Nv300?nb::cast(m.Nv300->value):nb::none();
            value["Nc_m3"]=m.Nc300?nb::cast(m.Nc(temperature)*1e6):nb::none();value["Nv_m3"]=m.Nv300?nb::cast(m.Nv(temperature)*1e6):nb::none();
            value["Nc_source"]=m.Nc300?nb::cast(m.Nc300->source):nb::none();value["Nv_source"]=m.Nv300?nb::cast(m.Nv300->source):nb::none();out.append(value);
        }
        return out;
    };
    module.def("materials_data",materials,nb::arg("temperature_K")=300.);
    module.def("materials",[materials](double t){return AnalysisValue(materials(t)).dump();},nb::arg("temperature_K")=300.);
    module.def("empty_project",[]{return Serialize(Project{});});
    module.def("empty_project_dict",[]{return PythonValue(ProjectJson(Project{}));});
    module.def("import_history",[](const std::string& project){return ImportHistoryAsPython(Parse(project));});
    module.def("import_history_dict",[](nb::dict project){return ImportHistoryAsPython(ProjectFromJson(AnalysisValue(project)));});
    module.def("execute", [](const std::string& project,const std::string& request) {
        nanobind::gil_scoped_release release;
        try {
            const auto r=Json::parse(request);if(r.at("operation")=="cancel")return CancelRequest(r).dump();
            PythonSession session;
            const auto original=Json::parse(project);session.state.Document().project=ProjectFromJson(original);
            return ExecuteRequest(session,r,&original).dump();
        } catch(const std::exception& e) {return Json{{"ok",false},{"error",{{"code","invalid_request"},{"message",e.what()}}}}.dump();}
    });
    module.def("execute_dict", [](nanobind::dict project,nanobind::dict request) {
        Json response;
        try {
            const auto r=AnalysisValue(request),original=AnalysisValue(project);
            if(r.at("operation")=="cancel") {nanobind::gil_scoped_release release;response=CancelRequest(r);}
            else {PythonSession session;session.state.Document().project=ProjectFromJson(original);
                nanobind::gil_scoped_release release;response=ExecuteRequest(session,r,&original);}
        } catch(const std::exception& e){response={{"ok",false},{"error",{{"code","invalid_request"},{"message",e.what()}}}};}
        return PythonValue(response);
    });
    module.def("roundtrip", [](const std::string &text) { return Serialize(Parse(text)); });
}
#endif
namespace SST::Prototypes::CapLab
{
    void ExportGraphs(const GraphExportResult &result, double dpi, JobContext &context)
    {
        std::vector<PlotExportRequest> exports;
        for (const auto &graph:result.graphs) {
            PlotExportRequest request{{},graph.path.Native(),graph.path.extension().Utf8().substr(1),dpi};
            request.snapshot=graph.snapshot;request.options.format=request.format;request.options.dpi=dpi;
            request.options.widthMm=graph.snapshot->widthMm;request.options.heightMm=graph.snapshot->heightMm;
            exports.push_back(std::move(request));
        }
        ExportPlotsJson(context,exports);
    }
    Json GraphExportJson(const GraphExportResult &result)
    {
        if (!result.batch) return Json::parse(pl::SnapshotJson(*result.graphs.at(0).snapshot));
        Json response{{"graphs",Json::array()}};
        for (const auto &graph:result.graphs) response["graphs"].push_back({{"graph_id",graph.snapshot->graph},
            {"path",graph.path.Utf8()},{"snapshot",Json::parse(pl::SnapshotJson(*graph.snapshot))}});
        return response;
    }
    void RegisterPrototypePythonModule()
    {
#if DS_PYTHON_CAPI_AVAILABLE
        static bool registered = false;
        if (registered) return;
        if (Py_IsInitialized() || PyImport_AppendInittab("sst_caplab", PyInit_sst_caplab) != 0)
            throw std::runtime_error("Register sst_caplab before starting Python.");
        registered = true;
#endif
    }
    DataExportResult ExportData(const Project &project, const Path &path, JobContext &context)
    {
#if DS_PYTHON_CAPI_AVAILABLE
        if (!PythonInterpreter::IsRuntimeInitialized()) throw std::runtime_error("Embedded Python unavailable for export.");
        nanobind::gil_scoped_acquire gil;
        namespace nb=nanobind;
        try {
            nb::module_::import_("sst_caplab");
            auto paths=nb::module_::import_("sys").attr("path");
            if(!nb::cast<bool>(paths.attr("__contains__")(SST_IMPORT_PYTHON_ROOT)))paths.attr("append")(SST_IMPORT_PYTHON_ROOT);
            const auto executable=Platform::CurrentExecutablePath();
            if (!executable) throw std::runtime_error("Cannot locate embedded Python package.");
            const auto local=executable.Value().parent_path().Join("python");
            const std::string root=FileSystem::Exists(local.Join("caplab").Native()) ? local.Utf8() : SST_PROTOTYPE_PYTHON_ROOT;
            if (!nb::cast<bool>(paths.attr("__contains__")(root))) paths.attr("insert")(0,root);
            auto data=ProjectExportPython(project);nb::list measurements;nb::dict markers;
            for(const auto& m:project.measurements) {
                const auto input=AnalysisMeasurement(project,m.id);
                CollectExportMarkers(input.metadata,"/measurement_data/"+std::to_string(nb::len(measurements)),markers);
                measurements.append(MeasurementPython(input));
            }
            for (const auto &m : project.sweeps) {
                const auto input=AnalysisMeasurement(project,m.id);
                const auto prefix="/measurement_data/"+std::to_string(nb::len(measurements));
                CollectExportMarkers(input.metadata,prefix,markers);
                if(const auto stored=project.sources.find(m.id);stored!=project.sources.end() && stored->second.provenance)
                    CollectExportMarkers(*stored->second.provenance,prefix+"/provenance/provenance",markers);
                auto measurement=MeasurementPython(input);
                measurement["provenance"]=SourceExportPython(project,m.id);
                for (const auto cid : project.engine->children(m.id)) if (cid!=m.frequency && cid!=m.capacitance && cid!=m.resistance) {
                    const auto &object=project.engine->object(cid);
                    if (const auto *column=std::get_if<pl::Column>(&object.data)) {
                        nb::borrow<nb::list>(measurement["names"]).append(nb::cast(object.name));nb::borrow<nb::list>(measurement["units"]).append(nb::cast(column->units));
                        nb::borrow<nb::list>(measurement["columns"]).append(Python::View(std::shared_ptr<const std::vector<double>>(project.engine->objects().at(cid),&std::get<std::vector<double>>(column->values()))));
                    }
                }
                measurements.append(measurement);
            }
            data["measurement_data"]=measurements;
            std::function<bool()> cancel=[&] {return context.IsCancellationRequested();};
            if (!nb::cast<bool>(paths.attr("__contains__")(SST_PLOT_EXPORT_PYTHON_ROOT))) paths.attr("append")(SST_PLOT_EXPORT_PYTHON_ROOT);
            CollectExportMarkers(project.measurements,"/measurements",markers);CollectExportMarkers(project.comparisons,"/comparisons",markers);
            CollectExportMarkers(project.historical,"/historical",markers);CollectExportMarkers(project.imports,"/imports",markers);
            CollectExportMarkers(project.analyses,"/analyses",markers);CollectExportMarkers(project.defects,"/defects",markers);
            const auto result=nb::module_::import_("caplab.exporter").attr("export_data")(data,path.Utf8(),cancel,markers);
            return Python::RecordFromPython<DataExportResult>(result);
        } catch (const nb::python_error &e) {context.ThrowIfCancellationRequested(); throw std::runtime_error(e.what());}
#else
        (void)project; (void)path; (void)context;
        throw std::runtime_error("Embedded Python unavailable for export.");
#endif
    }
    AnalysisResult ReadAnalysis(const AnalysisMeasurementData &measurement, const AnalysisSettings &options, const AnalysisMeasurementData &xd,
        const std::vector<AnalysisMeasurementData> &measurements, const std::vector<AnalysisMeasurementData> &pointInputs,
        const std::map<pl::Id,std::vector<AnalysisMeasurementData>> &snapshots, JobContext &context)
    {
        if(options.type=="CV")return AnalyzeCV(measurement,options,xd,context);
#if DS_PYTHON_CAPI_AVAILABLE
        if (!PythonInterpreter::IsRuntimeInitialized()) throw std::runtime_error("Embedded Python unavailable.");
        // Headless callers may hold Core's outer scope mutex while releasing the GIL.
        nanobind::gil_scoped_acquire gil;
        namespace nb = nanobind;
        try {
            nb::module_::import_("sst_caplab");
            auto paths = nb::module_::import_("sys").attr("path");
            if(!nb::cast<bool>(paths.attr("__contains__")(SST_IMPORT_PYTHON_ROOT)))paths.attr("append")(SST_IMPORT_PYTHON_ROOT);
            const auto executable = Platform::CurrentExecutablePath();
            if (!executable) throw std::runtime_error("Cannot locate Python runtime.");
            const auto local = executable.Value().parent_path().Join("python");
            const std::string root = FileSystem::Exists(local.Join("caplab").Native()) ? local.Utf8() : SST_PROTOTYPE_PYTHON_ROOT;
            if (!nb::cast<bool>(paths.attr("__contains__")(root))) paths.attr("insert")(0,root);
            std::vector<std::pair<nb::object,AnalysisMeasurementData>> inputs;
            auto pythonMeasurement=[&](const AnalysisMeasurementData &m)->nb::object {
                if(m.empty())return nb::none();
                auto value=MeasurementPython(m);
                inputs.emplace_back(value,m);return value;
            };
            const auto input=pythonMeasurement(measurement),width=pythonMeasurement(xd);
            auto settings=nb::cast<nb::dict>(Python::RecordPython(options));
            if(!measurements.empty()) {nb::list list;for(const auto &m:measurements)list.append(pythonMeasurement(m));settings["measurements"]=list;}
            if(options.type=="Arrhenius") {nb::list list;for(const auto &m:pointInputs)list.append(pythonMeasurement(m));settings["point_inputs"]=list;}
            if(options.contains("source_analyses")) {
                auto sources=nb::borrow<nb::list>(settings["source_analyses"]);
                for(std::size_t i=0;i<options.source_analyses.size();++i) {
                    const auto id=options.source_analyses[i].id;
                    nb::list list;for(const auto &m:snapshots.at(id))list.append(pythonMeasurement(m));
                    nb::borrow<nb::dict>(sources[i])["inputs"]=list;
                }
            }
            const std::function<bool()> cancel = [&] { return context.IsCancellationRequested(); };
            const std::function<void(double)> progress = [&](double v) { context.SetProgress(float(v),1); };
            const auto value=nb::cast<nb::dict>(nb::module_::import_("caplab.analysis").attr("analyze_data")(input,settings,width,cancel,progress));
            AnalysisResult result;
            auto record=nb::cast<nb::dict>(value.attr("copy")());record.attr("pop")("inputs");record.attr("pop")("plots");
            record.attr("pop")("settings");
            if(record.contains("source_analyses"))record.attr("pop")("source_analyses");
            if(record.contains("historical"))record.attr("pop")("historical");
            result.record=Python::RecordFromPython<AnalysisRecord>(record);
            if(options.contains("historical")){result.record.historical=options.historical;result.record.include("historical");}
            result.record.settings=options;result.record.include("settings");
            if(options.contains("source_analyses")){result.record.source_analyses=options.source_analyses;result.record.include("source_analyses");}
            if(!measurements.empty()) {auto& saved=result.record.settings;saved.measurements.clear();for(const auto& m:measurements)saved.measurements.push_back(m.metadata);saved.include("measurements");}
            if(options.type=="Arrhenius") {auto& saved=result.record.settings;saved.point_inputs.clear();for(const auto& m:pointInputs)saved.point_inputs.push_back(m.metadata);saved.include("point_inputs");}
            for(auto item:nb::borrow<nb::iterable>(value["inputs"])) {
                auto found=std::find_if(inputs.begin(),inputs.end(),[&](const auto &known){return known.first.is(item);});
                if(found==inputs.end())throw std::runtime_error("Analysis returned an unknown input snapshot");
                result.inputs.push_back(found->second);
            }
            auto values=[](nb::handle list) {
                if(nb::isinstance<nb::ndarray<nb::ro>>(list)){const auto array=nb::cast<Python::Array>(list);return std::vector<double>(array.data(),array.data()+array.size());}
                std::vector<double> out;for(auto v:nb::borrow<nb::iterable>(list))out.push_back(v.is_none()?std::numeric_limits<double>::quiet_NaN():nb::cast<double>(v));return out;
            };
            for(auto item:nb::borrow<nb::iterable>(value["plots"])) {
                const auto plot=nb::borrow<nb::dict>(item);AnalysisPlotData p;
                p.name=nb::cast<std::string>(plot["name"]);p.xLabel=nb::cast<std::string>(plot["x_label"]);p.yLabel=nb::cast<std::string>(plot["y_label"]);
                if(plot.contains("log_x"))p.logX=nb::cast<bool>(plot["log_x"]);if(plot.contains("log_y"))p.logY=nb::cast<bool>(plot["log_y"]);
                if(plot.contains("equal_aspect"))p.equalAspect=nb::cast<bool>(plot["equal_aspect"]);
                for(auto item:nb::borrow<nb::iterable>(plot["curves"])) {
                    const auto curve=nb::borrow<nb::dict>(item);AnalysisCurveData c;
                    c.name=nb::cast<std::string>(curve["name"]);c.x=values(curve["x"]);c.y=values(curve["y"]);
                    if(curve.contains("fit"))c.fit=nb::cast<bool>(curve["fit"]);if(curve.contains("candidates"))c.candidates=nb::cast<bool>(curve["candidates"]);
                    if(curve.contains("temperature_K") && !curve["temperature_K"].is_none()) {
                        c.temperature_K=nb::cast<double>(curve["temperature_K"]);
                        if(nb::isinstance<nb::int_>(curve["temperature_K"]))c.integerTemperature=nb::cast<std::uint64_t>(curve["temperature_K"]);
                    }
                    p.curves.push_back(std::move(c));
                }
                result.plots.push_back(std::move(p));
            }
            return result;
        } catch (const nb::python_error &e) { context.ThrowIfCancellationRequested(); throw std::runtime_error(e.what()); }
#else
        (void)measurement; (void)options; (void)xd; (void)measurements; (void)pointInputs; (void)snapshots; (void)context;
        throw std::runtime_error("Embedded Python unavailable.");
#endif
    }
    ImportData ReadLabAS(const std::string &text, const Path &source, char decimal, JobContext &context, const MeasurementImportOptions &options, bool provenanceOnly)
    {
#if DS_PYTHON_CAPI_AVAILABLE
        if (!PythonInterpreter::IsRuntimeInitialized()) throw std::runtime_error("Embedded Python is unavailable; rebuild with embedding.");
        nanobind::gil_scoped_acquire gil;
        namespace nb = nanobind;
        try
        {
            nb::module_::import_("sst_caplab");
            auto paths = nb::module_::import_("sys").attr("path");
            if(!nb::cast<bool>(paths.attr("__contains__")(SST_IMPORT_PYTHON_ROOT)))paths.attr("append")(SST_IMPORT_PYTHON_ROOT);
            const auto executable = Platform::CurrentExecutablePath();
            if (!executable) throw std::runtime_error(executable.Error().technicalDetails);
            const auto root = executable.Value().parent_path().Join("python");
            const std::string pythonRoot = FileSystem::Exists(root.Join("caplab").Native()) ? root.Utf8() : SST_PROTOTYPE_PYTHON_ROOT;
            if (!nb::cast<bool>(paths.attr("__contains__")(pythonRoot))) paths.attr("insert")(0,pythonRoot);
            if (!nb::cast<bool>(paths.attr("__contains__")(SST_PLOT_EXPORT_PYTHON_ROOT))) paths.attr("append")(SST_PLOT_EXPORT_PYTHON_ROOT);
            const std::function<bool()> cancel = [&] { return context.IsCancellationRequested(); };
            const std::function<void(double)> progress = [&](double v) { context.SetProgress(float(v),1); };
            // nanobind must be initialized before converting std::function callbacks.
            const auto parser=nb::module_::import_("caplab");
            std::vector<pl::ImportFileFingerprint> files;
            const std::function<void(const std::string&,const std::string&)> observe=[&](const std::string& path,const std::string& bytes){
                context.ThrowIfCancellationRequested();files.push_back({path,pl::importFingerprint(bytes)});
            };
            auto parsed=parser.attr("preview_data")(text,source.Utf8(),std::string(1,decimal),cancel,progress,Python::ImportOptionsPython(options),provenanceOnly,observe);
            nb::dict result=nb::cast<nb::dict>(parsed.attr("copy")());
            auto measurement=[](nb::handle value) {
                auto dict=nb::cast<nb::dict>(value.attr("copy")()); ImportedMeasurement m;
                auto columns=[](nb::handle input) {
                    if(!nb::isinstance<nb::list>(input) && !nb::isinstance<nb::tuple>(input))throw std::invalid_argument("Source columns must be an array.");
                    std::vector<std::shared_ptr<const std::vector<double>>> result;
                    for(auto column:nb::borrow<nb::iterable>(input)) {
                        if(!nb::isinstance<nb::list>(column) && !nb::isinstance<nb::tuple>(column))throw std::invalid_argument("Source column must be an array.");
                        std::vector<double> numbers;
                        for(auto value:nb::borrow<nb::iterable>(column)) {
                            if(value.is_none()){numbers.push_back(std::numeric_limits<double>::quiet_NaN());continue;}
                            if(nb::isinstance<nb::bool_>(value) || (!nb::isinstance<nb::int_>(value) && !nb::isinstance<nb::float_>(value)))throw std::invalid_argument("Source column must be numeric.");
                            const auto number=nb::cast<double>(value);
                            if(!std::isfinite(number))throw std::invalid_argument("Nonfinite import output.");
                            numbers.push_back(number);
                        }
                        result.push_back(std::make_shared<const std::vector<double>>(std::move(numbers)));
                    }
                    return result;
                };
                m.columns=columns(dict["columns"]);
                dict.attr("pop")("columns");
                if(dict.contains("source_columns") || dict.contains("source_column_rows")) {
                    SourceColumnData data;
                    if(dict.contains("source_columns")){data.columns=columns(dict["source_columns"]);dict.attr("pop")("source_columns");}
                    if(dict.contains("source_column_rows")) {
                        const auto rows=nb::borrow<nb::object>(dict["source_column_rows"]);
                        if(!nb::isinstance<nb::list>(rows) && !nb::isinstance<nb::tuple>(rows))throw std::invalid_argument("Source row indices must be an array.");
                        data.rows.emplace();
                        for(auto row:nb::borrow<nb::iterable>(rows)) {
                            if(!nb::isinstance<nb::int_>(row) || nb::isinstance<nb::bool_>(row) || nb::cast<bool>(row.attr("__lt__")(0)))throw std::invalid_argument("Invalid source row index.");
                            data.rows->push_back(nb::cast<std::size_t>(row));
                        }
                        dict.attr("pop")("source_column_rows");
                    }
                    m.sourceColumns=std::make_shared<const SourceColumnData>(std::move(data));
                }
            if(dict.contains("parser_options")){m.parserOptions=Python::ImportOptionsFromPython(dict["parser_options"]);dict.attr("pop")("parser_options");}
            m.metadata=Python::RecordFromPython<MeasurementMetadata>(dict);return m;
            };
            ImportData imported;imported.bundle=result.contains("samples");
            if(imported.bundle) {
                for(auto value:nb::borrow<nb::iterable>(result["samples"])) {
                    auto sample=nb::cast<nb::dict>(value.attr("copy")());std::vector<ImportedMeasurement> measurements;
                    for(auto m:nb::borrow<nb::iterable>(sample["measurements"]))measurements.push_back(measurement(m));
                    sample.attr("pop")("measurements");ImportedSample item;
                    Python::ReadPythonField(sample["name"],item.name);Python::ReadPythonField(sample["area_m2"],item.areaM2);
                    item.metadata=Python::RecordFromPython<SampleMetadata>(sample["metadata"]);
                    sample.attr("pop")("name");sample.attr("pop")("area_m2");sample.attr("pop")("metadata");
                    item.extensions=Python::RecordFromPython<SampleMetadata>(sample);
                    item.measurements=std::move(measurements);imported.samples.push_back(std::move(item));
                }
                result.attr("pop")("samples");imported.metadata=Python::RecordFromPython<ImportProvenance>(result);
            } else if(provenanceOnly) imported.metadata=Python::RecordFromPython<ImportProvenance>(result);
            else imported.measurement=measurement(result);
            imported.constituentFiles=std::move(files);
            return imported;
        }
        catch (const nb::python_error &e)
        {
            context.ThrowIfCancellationRequested();
            throw std::runtime_error(e.what());
        }
#else
        (void)text; (void)source; (void)decimal; (void)context; (void)options; (void)provenanceOnly;
        throw std::runtime_error("Embedded Python is unavailable; rebuild with embedding.");
#endif
    }
}
