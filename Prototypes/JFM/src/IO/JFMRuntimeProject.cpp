#include "IO/JFMRuntimeProject.hpp"
#include <set>
#include <algorithm>
#include <cmath>
#include "Analysis/JFMModelFormula.hpp"
#include "IO/JFMMonteCarloStorage.hpp"
#include "Analysis/JFMRuntimeFit.hpp"
#include <sst/hdf5/Storage.hpp>

namespace SST::Prototypes::JFM {
using namespace sst::math::model;
namespace {
YAML::Node signature(Signature s) {
    YAML::Node n;for(int e:s.unit.powers)n["si"].push_back(e);
    n["jfm_scale"]=s.unit.jfmNonlinearScale;n["type"]=int(s.type);return n;
}
Signature signature(const YAML::Node& n) {
    if(n["si"].size()!=7)throw std::runtime_error("invalid runtime unit");
    Signature s;for(int i=0;i<7;++i)s.unit.powers[i]=n["si"][i].as<int>();
    s.unit.jfmNonlinearScale=n["jfm_scale"].as<bool>();s.type=ValueType(n["type"].as<int>());return s;
}
template<class T> void bounded(const YAML::Node& n,T max) {if(!n.IsSequence()||n.size()>std::size_t(max))throw std::runtime_error("runtime project sequence limit");}
template<class E> E enumeration(const YAML::Node& n,int last) {
    const int value=n.as<int>();if(value<0||value>last)throw std::runtime_error("unknown runtime enum version");return E(value);
}
YAML::Node definition(const ModelDefinition& d) {
    YAML::Node n;n["schema"]=d.schemaVersion;n["math"]=d.mathVersion;
    n["inputs"]=YAML::Node(YAML::NodeType::Sequence);n["parameters"]=YAML::Node(YAML::NodeType::Sequence);n["nodes"]=YAML::Node(YAML::NodeType::Sequence);
    for(auto s:d.inputs)n["inputs"].push_back(signature(s));
    for(const auto& p:d.parameters) {
        YAML::Node q;q["id"]=std::uint32_t(p.id);q["name"]=p.name;q["signature"]=signature(p.signature);
        q["value"]=p.value;q["lower"]=p.lower;q["upper"]=p.upper;q["free"]=p.free;n["parameters"].push_back(q);
    }
    for(const auto& node:d.nodes) {
        YAML::Node q;q["id"]=std::uint32_t(node.id);q["op"]=int(node.op);q["signature"]=signature(node.signature);
        q["operands"]=YAML::Node(YAML::NodeType::Sequence);for(auto id:node.operands)q["operands"].push_back(std::uint32_t(id));
        q["constant"]=node.constant;q["input"]=node.input;q["parameter"]=std::uint32_t(node.parameter);
        q["primitive"]=std::uint32_t(node.primitive);q["primitive_version"]=node.primitiveVersion;
        q["begin"]=node.source.begin;q["end"]=node.source.end;n["nodes"].push_back(q);
    }
    n["output"]=std::uint32_t(d.output);n["output_signature"]=signature(d.outputSignature);return n;
}
ModelDefinition definition(const YAML::Node& n) {
    ModelDefinition d;d.schemaVersion=n["schema"].as<unsigned>();d.mathVersion=n["math"].as<unsigned>();
    bounded(n["inputs"],Limits::inputs);bounded(n["parameters"],Limits::parameters);bounded(n["nodes"],Limits::nodes);
    for(const auto& q:n["inputs"])d.inputs.push_back(signature(q));
    for(const auto& q:n["parameters"]) {
        Parameter p;p.id=ParameterId(q["id"].as<unsigned>());p.name=q["name"].as<std::string>();p.signature=signature(q["signature"]);
        p.value=q["value"].as<double>();p.lower=q["lower"].as<double>();p.upper=q["upper"].as<double>();p.free=q["free"].as<bool>();d.parameters.push_back(p);
    }
    for(const auto& q:n["nodes"]) {
        Node v;v.id=NodeId(q["id"].as<unsigned>());v.op=enumeration<Op>(q["op"],int(Op::Primitive));v.signature=signature(q["signature"]);
        bounded(q["operands"],Limits::arity);for(const auto& id:q["operands"])v.operands.push_back(NodeId(id.as<unsigned>()));
        v.constant=q["constant"].as<double>();v.input=q["input"].as<unsigned>();v.parameter=ParameterId(q["parameter"].as<unsigned>());
        v.primitive=PrimitiveId(q["primitive"].as<unsigned>());v.primitiveVersion=q["primitive_version"].as<unsigned>();
        v.source={q["begin"].as<unsigned>(),q["end"].as<unsigned>()};d.nodes.push_back(v);
    }
    d.output=NodeId(n["output"].as<unsigned>());d.outputSignature=signature(n["output_signature"]);return d;
}
}
void WriteJFMRuntimeProject(YAML::Node& root,const JFMProject& project) {
    if(project.runtimeDraft) {
        if(project.runtimeDraft->loadStatus!=ErrorCode::Ok)throw std::runtime_error("Unsupported runtime draft is read-only");
        const auto& d=*project.runtimeDraft;auto n=root["runtime_draft"];n["version"]=1;
        n["id"]=d.id;n["revision"]=d.revision;n["valid_revision"]=d.validRevision;n["text"]=d.text;
        ModelDefinition table;table.parameters=d.parameters;
        n["parameters"]=definition(table)["parameters"];
        if(d.validRevision)n["ir"]=definition(d.ir);
        if(d.authoredIR)n["author_ir"]=definition(*d.authoredIR);
        n["sigma_A"]=d.sigmaA;n["samples"]=d.samples;
        n["layout"]=YAML::Node(YAML::NodeType::Sequence);
        for(const auto& item:d.layout){YAML::Node q;q["node"]=std::uint32_t(item.node);q["x"]=item.x;q["y"]=item.y;q["collapsed"]=item.collapsed;n["layout"].push_back(q);}
    }
    for(const auto& model:project.runtimeModels) {
        if(model.loadStatus!=ErrorCode::Ok)throw std::runtime_error("read-only runtime revision cannot be saved with unsupported semantics");
        YAML::Node n;n["id"]=model.id;n["revision"]=model.revision;n["definition"]=definition(model.definition);root["runtime_models"].push_back(n);
    }
    for(const auto& run:project.runtimeRuns) {
        if(run.population&&!run.population->samples.empty()&&run.populationFile.empty())throw std::runtime_error("Save runtime HDF5 before publishing the project manifest");
        YAML::Node n;n["id"]=run.id;n["model_id"]=run.modelId;n["revision"]=run.revision;n["generation"]=run.generation;n["seed"]=run.seed;
        if(!run.populationFile.empty()){n["population_hdf5"]=run.populationFile;n["population_unit"]="A";}
        if(!run.inputFile.empty())n["input_hdf5"]=run.inputFile;
        n["characteristic_id"]=run.characteristicId;
        n["objective"]=int(run.objective);n["noise"]=int(run.noise);n["acceptance_version"]=1;n["solver_version"]="policy425/runtime-v1";
        n["input_fingerprint"]=run.inputFingerprint;n["row_ids"]=run.rowIds;n["starts"]=run.starts;
        n["build_sha256"]=run.buildHash;n["toolchain"]=run.toolchain;n["backend"]=run.backend;n["fp"]="fp64/strict";n["rng_version"]=2;n["ad_version"]=1;
        n["fallback_reason"]=run.fallbackReason;n["gpu_compile_ms"]=run.gpuCompileMs;n["gpu_run_ms"]=run.gpuRunMs;
        n["projected_gradient"]=run.projectedGradient;n["iteration_limit"]=run.iterationLimit;n["samples"]=run.samples;
        n["parameters"]=YAML::Node(YAML::NodeType::Sequence);for(double p:run.parameters)n["parameters"].push_back(p);
        n["chi_squared"]=run.chiSquared;n["iterations"]=run.iterations;
        const auto& a=run.acceptance;n["validity"]=int(a.validity);n["solver_status"]=int(a.solverStatus);n["identifiability"]=int(a.identifiability);n["quality"]=int(a.quality);
        n["reasons"]=YAML::Node(YAML::NodeType::Sequence);for(auto r:a.reasons)n["reasons"].push_back(int(r));
        if(a.pValue)n["p_value"]=*a.pValue;if(a.reducedChiSquared)n["reduced_chi_squared"]=*a.reducedChiSquared;
        root["runtime_runs"].push_back(n);
    }
}
void ReadJFMRuntimeProject(const YAML::Node& root,JFMProject& project) {
    if(const auto n=root["runtime_draft"]) {
        if(n["version"].as<int>()!=1)throw std::runtime_error("unknown runtime draft version");
        JFMModelDraft d;d.id=n["id"].as<std::string>();d.revision=n["revision"].as<std::uint64_t>();
        d.validRevision=n["valid_revision"].as<std::uint64_t>();d.text=n["text"].as<std::string>();
        if(d.id.empty()||d.id.size()>1024||!d.revision||d.validRevision>d.revision||d.text.size()>JFMFormulaLimit)
            throw std::runtime_error("invalid runtime draft identity/text");
        ModelDefinition empty;auto table=definition(empty);table["parameters"]=n["parameters"];
        d.parameters=definition(table).parameters;
        d.sigmaA=n["sigma_A"].as<double>();d.samples=n["samples"].as<int>();
        if(!std::isfinite(d.sigmaA)||d.sigmaA<0||d.samples<1||d.samples>30000)throw std::runtime_error("invalid runtime draft noise settings");
        bounded(n["layout"],Limits::nodes);
        for(const auto& q:n["layout"]) {
            JFMModelNodeLayout item{NodeId(q["node"].as<unsigned>()),q["x"].as<float>(),q["y"].as<float>()};
            item.collapsed=q["collapsed"].as<bool>(false);
            if(!std::isfinite(item.x)||!std::isfinite(item.y))throw std::runtime_error("nonfinite model layout");d.layout.push_back(item);
        }
        if(d.validRevision) {
            d.ir=definition(n["ir"]);
            try {(void)CompileJFMRuntime({d.id,d.validRevision,d.ir});}
            catch(const ModelError& error) {
                if(error.code!=ErrorCode::UnsupportedSchema&&error.code!=ErrorCode::UnknownPrimitive)throw;
                d.loadStatus=error.code;d.diagnostic=error.what();
            }
        }
        if(n["author_ir"]) {
            d.authoredIR=definition(n["author_ir"]);
            try {auto author=*d.authoredIR;author.parameters=d.parameters;(void)CompileJFMRuntime({d.id,d.revision,std::move(author)});}
            catch(const ModelError& error) {
                if(error.code==ErrorCode::UnsupportedSchema||error.code==ErrorCode::UnknownPrimitive){d.loadStatus=error.code;d.diagnostic=error.what();}
            }
        }
        project.runtimeDraft=std::move(d);
    }
    if(root["runtime_models"])bounded(root["runtime_models"],1024);
    if(root["runtime_runs"])bounded(root["runtime_runs"],100000);
    std::set<std::pair<std::string,std::uint64_t>> models;
    for(const auto& n:root["runtime_models"]) {
        JFMRuntimeModel m{n["id"].as<std::string>(),n["revision"].as<std::uint64_t>(),definition(n["definition"])};
        if(!models.emplace(m.id,m.revision).second)throw std::runtime_error("duplicate runtime revision");
        try {(void)CompileJFMRuntime(m);}catch(const ModelError& error) {
            if(error.code!=ErrorCode::UnsupportedSchema&&error.code!=ErrorCode::UnknownPrimitive)throw;
            m.loadStatus=error.code;m.diagnostic=error.what();
        }
        project.runtimeModels.push_back(std::move(m));
    }
    std::set<std::string> runs;
    for(const auto& n:root["runtime_runs"]) {
        JFMRuntimeRun r;r.id=n["id"].as<std::string>();r.modelId=n["model_id"].as<std::string>();r.revision=n["revision"].as<std::uint64_t>();
        if(n["population_hdf5"]){r.populationFile=n["population_hdf5"].as<std::string>();if(n["population_unit"].as<std::string>()!="A")throw std::runtime_error("invalid runtime population unit");}
        if(n["input_hdf5"])r.inputFile=n["input_hdf5"].as<std::string>();
        if(n["characteristic_id"])r.characteristicId=n["characteristic_id"].as<std::uint64_t>();
        if(r.id.empty()||!runs.insert(r.id).second||!models.contains({r.modelId,r.revision}))throw std::runtime_error("orphan/duplicate runtime run");
        if(n["acceptance_version"].as<int>()!=1||n["solver_version"].as<std::string>()!="policy425/runtime-v1")throw std::runtime_error("unknown runtime run policy");
        r.generation=n["generation"].as<std::uint64_t>();r.seed=n["seed"].as<std::uint64_t>();
        r.objective=enumeration<ObjectiveMode>(n["objective"],2);r.noise=enumeration<NoiseAssumption>(n["noise"],3);
        r.inputFingerprint=n["input_fingerprint"].as<std::uint64_t>();bounded(n["row_ids"],Limits::points);bounded(n["starts"],Limits::parameters);
        r.rowIds=n["row_ids"].as<std::vector<std::uint64_t>>();r.starts=n["starts"].as<std::vector<double>>();
        r.backend=n["backend"].as<std::string>();r.fallbackReason=n["fallback_reason"].as<std::string>("");
        r.gpuCompileMs=n["gpu_compile_ms"].as<double>(0);r.gpuRunMs=n["gpu_run_ms"].as<double>(0);
        if(r.fallbackReason.size()>16384||!std::isfinite(r.gpuCompileMs)||r.gpuCompileMs<0||!std::isfinite(r.gpuRunMs)||r.gpuRunMs<0)throw std::runtime_error("invalid runtime backend diagnostics");
        if((r.backend!="cpu-vm"&&r.backend!="nvrtc-fp64-v1")||n["fp"].as<std::string>()!="fp64/strict"||n["rng_version"].as<int>()!=2||n["ad_version"].as<int>()!=1)throw std::runtime_error("unknown runtime execution version");
        r.buildHash=n["build_sha256"].as<std::string>();r.toolchain=n["toolchain"].as<std::string>();r.projectedGradient=n["projected_gradient"].as<double>();
        r.iterationLimit=n["iteration_limit"].as<int>();r.samples=n["samples"].as<int>();
        bounded(n["parameters"],Limits::parameters);for(const auto& p:n["parameters"])r.parameters.push_back(p.as<double>());
        r.chiSquared=n["chi_squared"].as<double>();r.iterations=n["iterations"].as<int>();
        auto& a=r.acceptance;a.validity=enumeration<ErrorCode>(n["validity"],int(ErrorCode::Cancelled));a.solverStatus=enumeration<SolverStatus>(n["solver_status"],4);
        a.identifiability=enumeration<Identifiability>(n["identifiability"],3);a.quality=enumeration<Quality>(n["quality"],2);
        bounded(n["reasons"],7);for(const auto& q:n["reasons"])a.reasons.push_back(enumeration<AcceptanceReason>(q,6));
        if(n["p_value"])a.pValue=n["p_value"].as<double>();if(n["reduced_chi_squared"])a.reducedChiSquared=n["reduced_chi_squared"].as<double>();
        const auto model=std::find_if(project.runtimeModels.begin(),project.runtimeModels.end(),[&](const auto& m){return m.id==r.modelId&&m.revision==r.revision;});
        if(r.parameters.size()!=model->definition.parameters.size()||r.starts.size()!=r.parameters.size()||r.iterations<0)
            throw std::runtime_error("invalid runtime run parameter shape");
        for(double start:r.starts)if(!std::isfinite(start))throw std::runtime_error("nonfinite runtime start");
        if(a.pValue&&(!std::isfinite(*a.pValue)||*a.pValue<0||*a.pValue>1))throw std::runtime_error("invalid runtime p-value");
        if(a.reducedChiSquared&&(!std::isfinite(*a.reducedChiSquared)||*a.reducedChiSquared<0))throw std::runtime_error("invalid runtime reduced chi squared");
        if(a.validity==ErrorCode::Ok) {
            if(!std::isfinite(r.chiSquared)||r.chiSquared<0)throw std::runtime_error("invalid runtime chi squared");
            for(double value:r.parameters)if(!std::isfinite(value))throw std::runtime_error("nonfinite runtime parameter");
        }
        project.runtimeRuns.push_back(std::move(r));
    }
}
namespace {
Path relativeFile(const Path& root,const std::string& value) {
    auto file=Path::FromResolved(std::filesystem::u8path(value));
    if(file.Empty()||file.Native().has_root_name()||file.Native().has_root_directory())throw std::runtime_error("Runtime artifact must be relative to the project");
    for(const auto& part:file.Native())if(part=="..")throw std::runtime_error("Runtime artifact escapes project root");
    return root/file;
}
StructuredError storageError(const std::exception& e) {
    return {ErrorCategory::IO,Severity::Error,"Runtime population storage failed.",e.what(),
        "Restore the HDF5 sidecar and retry; the project manifest was not published.","JFM runtime","jfm.runtime.storage"};
}
}
Result<void> SaveJFMRuntimeFiles(JFMProject& project,const Path& root,const Path& relativeDirectory) {
    try {
        for(auto& run:project.runtimeRuns) {
            if(!run.input&&!run.population&&run.inputFile.empty()&&run.populationFile.empty())continue;
            if(run.id.empty()||run.id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_")!=std::string::npos)
                throw std::runtime_error("Invalid runtime run artifact ID");
            const auto directory=relativeDirectory/Path("runtime")/Path(run.id);
            if(run.input) {
                const auto relative=directory/Path("input.h5"),target=relativeFile(root,relative.Utf8());
                if(!std::filesystem::is_regular_file(target.Native())) {
                    const auto& d=*run.input;
                    if(d.measured.empty()||d.measured.size()>Limits::points||d.inputs.size()%d.measured.size()!=0||
                        (!d.sigma.empty()&&d.sigma.size()!=d.measured.size()))throw std::runtime_error("Invalid frozen runtime input shape");
                    std::vector<sst::hdf5::Dataset> datasets={{"/inputs",{d.measured.size(),d.inputs.size()/d.measured.size()},d.inputs,"SI per model input"},
                        {"/measured",{d.measured.size()},d.measured,"A"}};
                    if(!d.sigma.empty())datasets.push_back({"/sigma",{d.sigma.size()},d.sigma,"A"});
                    std::filesystem::create_directories(target.parent_path().Native());
                    sst::hdf5::save(target.Native(),datasets,{{"schema","jfm.runtime.input.1"},{"has_sigma",d.sigma.empty()?"0":"1"}});
                }
                run.inputFile=relative.Utf8();
            }else if(!run.inputFile.empty())throw std::runtime_error("Frozen runtime input is not materialized");
            if(!run.population) {
                if(!run.populationFile.empty())throw std::runtime_error("Runtime population is not materialized");
                continue;
            }
            if(run.population->samples.empty())continue;
            const auto relative=directory/Path("samples.h5");
            const auto target=relativeFile(root,relative.Utf8());
            if(!std::filesystem::is_regular_file(target.Native())) {
                std::filesystem::create_directories(target.parent_path().Native());
                auto result=SaveJFMMonteCarloHdf5(target,*run.population);if(!result)return result.Error();
            }
            run.populationFile=relative.Utf8();
        }
        return {};
    }catch(const std::exception& e){return storageError(e);}
}
Result<void> LoadJFMRuntimeFiles(JFMProject& project,const Path& root) {
    try {
        for(auto& run:project.runtimeRuns) {
          if(!run.inputFile.empty()) {
            const auto file=relativeFile(root,run.inputFile).Native();auto inputs=sst::hdf5::read(file,"/inputs");
            const auto& attrs=inputs.fileAttributes;
            if(attrs.at("schema")!="jfm.runtime.input.1"||inputs.shape.size()!=2||!inputs.shape[0]||inputs.shape[0]>Limits::points||inputs.shape[1]>Limits::inputs)
                throw std::runtime_error("Invalid frozen runtime input schema/shape");
            auto measured=sst::hdf5::read(file,"/measured");
            if(measured.values.size()!=inputs.shape[0]||measured.units!="A")throw std::runtime_error("Invalid frozen runtime current");
            auto data=std::make_shared<JFMRuntimeData>();data->inputs=std::move(inputs.values);data->measured=std::move(measured.values);data->rowIds=run.rowIds;
            if(attrs.at("has_sigma")=="1") {
                auto sigma=sst::hdf5::read(file,"/sigma");
                if(sigma.values.size()!=data->measured.size()||sigma.units!="A")throw std::runtime_error("Invalid frozen runtime sigma");
                data->sigma=std::move(sigma.values);
            }
            for(double value:data->inputs)if(!std::isfinite(value))throw std::runtime_error("Nonfinite frozen input");
            for(double value:data->measured)if(!std::isfinite(value))throw std::runtime_error("Nonfinite frozen current");
            for(double value:data->sigma)if(!std::isfinite(value)||value<=0)throw std::runtime_error("Invalid frozen sigma");
            if(JFMRuntimeInputFingerprint(*data)!=run.inputFingerprint)throw std::runtime_error("Frozen runtime input fingerprint mismatch");
            run.input=std::move(data);
          }
          if(!run.populationFile.empty()) {
            auto result=ReadJFMMonteCarloHdf5(relativeFile(root,run.populationFile));if(!result)return result.Error();
            if(result->samples.size()!=std::size_t(run.samples)||result->parameterNames.size()!=run.parameters.size())
                throw std::runtime_error("Runtime population shape does not match the manifest");
            result->currentUnit="A";run.population=std::make_shared<const JFMMonteCarloResult>(std::move(result).Value());
          }
        }
        return {};
    }catch(const std::exception& e){return storageError(e);}
}
}
