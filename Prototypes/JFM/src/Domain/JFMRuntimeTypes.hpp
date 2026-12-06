#pragma once
#include <sst/math/model_runtime.hpp>
#include <sst/math/fit_acceptance.hpp>
#include <memory>
#include <string>

namespace SST::Prototypes::JFM {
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
    int iterationLimit = 0, samples = 0;
};
struct JFMRuntimeRevision {
    JFMRuntimeModel model;
    std::shared_ptr<const sst::math::model::CompiledModel> compiled;
};
std::shared_ptr<const JFMRuntimeRevision> CompileJFMRuntime(JFMRuntimeModel);
}
