#pragma once
#include "Domain/JFMRuntimeTypes.hpp"
#include "Domain/JFMTypes.hpp"
#include <stop_token>

namespace SST { class JobContext; }
namespace SST::Prototypes::JFM {
struct JFMRuntimeData {
    std::vector<double> inputs, measured, sigma;
    std::vector<std::uint64_t> rowIds; // Empty means all rows in their original order.
};
std::uint64_t JFMRuntimeInputFingerprint(const JFMRuntimeData&);
struct JFMRuntimeFitRequest {
    std::shared_ptr<const JFMRuntimeRevision> revision;
    std::shared_ptr<const JFMRuntimeData> data;
    std::vector<double> starts; // All parameters, stable compiled ParameterId order, SI.
    sst::math::model::ObjectiveMode objective = sst::math::model::ObjectiveMode::SignedSigmaV1;
    sst::math::model::NoiseAssumption noise = sst::math::model::NoiseAssumption::KnownIndependentGaussian;
    std::string runId;
    std::uint64_t generation = 0, seed = 42;
    int iterations = 300, samples = 0;
    bool preferGpu = false;
    bool forceGpu = false; // Explicit profiling override; safety limits and availability still apply.
    std::uint64_t characteristicId = 0;
};
struct JFMRuntimeResult {
    JFMRuntimeRun fit;
    JFMMonteCarloResult monteCarlo; // Reuse fitfix2 uncertainty population and summaries.
    std::vector<sst::math::model::Acceptance> sampleAcceptance;
};
std::shared_ptr<const JFMRuntimeResult> RunJFMRuntime(const JFMRuntimeFitRequest&, JobContext* = nullptr, std::stop_token = {});
}
