#pragma once
#include <sst/math/model_runtime.hpp>
#include <sst/math/fit_acceptance.hpp>
#include <memory>
#include <string>

namespace SST::Prototypes::JFM {
struct JFMMonteCarloResult;
struct JFMRuntimeData;
struct JFMRuntimeModel {
    std::string id;
    std::uint64_t revision = 1;
    sst::math::model::ModelDefinition definition;
    sst::math::model::ErrorCode loadStatus = sst::math::model::ErrorCode::Ok;
    std::string diagnostic;
};
struct JFMRuntimeRun {
    std::string id, modelId;
    std::uint64_t revision = 0, generation = 0, seed = 42;
    sst::math::model::ObjectiveMode objective = sst::math::model::ObjectiveMode::SignedSigmaV1;
    sst::math::model::NoiseAssumption noise = sst::math::model::NoiseAssumption::KnownIndependentGaussian;
    sst::math::model::Acceptance acceptance;
    std::vector<double> parameters;
    double chiSquared = std::numeric_limits<double>::quiet_NaN();
    int iterations = 0;
    std::uint64_t inputFingerprint = 0;
    std::vector<std::uint64_t> rowIds;
    std::vector<double> starts;
    double projectedGradient = std::numeric_limits<double>::quiet_NaN();
    std::string buildHash, toolchain;
    std::string backend = "cpu-vm", fallbackReason;
    double gpuCompileMs = 0, gpuRunMs = 0;
    int iterationLimit = 0, samples = 0;
    std::shared_ptr<const JFMMonteCarloResult> population;
    std::string populationFile;
    std::shared_ptr<const JFMRuntimeData> input;
    std::string inputFile;
    std::uint64_t characteristicId = 0;
};
struct JFMRuntimeRevision {
    JFMRuntimeModel model;
    std::shared_ptr<const sst::math::model::CompiledModel> compiled;
};
struct JFMModelNodeLayout {
    sst::math::model::NodeId node{};
    float x = 0, y = 0;
    bool collapsed = false;
};
// Text may be invalid. IR and its revision identify the last valid author model.
struct JFMModelDraft {
    std::string id = "runtime-model", text;
    std::uint64_t revision = 1, validRevision = 0;
    std::vector<sst::math::model::Parameter> parameters;
    sst::math::model::ModelDefinition ir;
    std::optional<sst::math::model::ModelDefinition> authoredIR; // Node edits compile directly; text is then a view.
    std::vector<JFMModelNodeLayout> layout;
    double sigmaA = 0;
    int samples = 1000;
    sst::math::model::ErrorCode loadStatus = sst::math::model::ErrorCode::Ok;
    std::string diagnostic;
};
struct JFMModelDiagnostic {
    sst::math::model::ErrorCode code = sst::math::model::ErrorCode::Ok;
    sst::math::model::NodeId node{};
    sst::math::model::SourceSpan source;
    std::string message;
    std::optional<std::uint32_t> pin;
};
std::shared_ptr<const JFMRuntimeRevision> CompileJFMRuntime(JFMRuntimeModel);
}
