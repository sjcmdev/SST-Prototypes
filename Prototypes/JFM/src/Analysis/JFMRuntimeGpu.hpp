#pragma once
#include "Analysis/JFMRuntimeFit.hpp"
#include "Analysis/Solver/solver/lm_core.hpp"
#include <functional>

namespace SST::Prototypes::JFM {
struct JFMRuntimeGpu;
struct JFMRuntimeGpuCompilation {
    std::shared_ptr<const JFMRuntimeGpu> kernel;
    std::string reason;
    double milliseconds = 0;
    bool cacheHit = false;
    int registers = -1, localBytes = -1;
};
// Core workers call this; neither the renderer nor project loading compiles CUDA.
JFMRuntimeGpuCompilation PrepareJFMRuntimeGpu(const JFMRuntimeRevision&, std::stop_token = {});
std::string JFMRuntimeGpuSource(const sst::math::model::CompiledModel&);
std::string JFMRuntimeGpuLimit(const JFMRuntimeFitRequest&);
std::string JFMRuntimeGpuPreferenceReason(const JFMRuntimeFitRequest&, std::size_t workers);
struct JFMRuntimeGpuBatch {
    lm::Result baseline;
    std::vector<lm::Result> draws;
    double milliseconds = 0;
};
JFMRuntimeGpuBatch FitJFMRuntimeGpu(const JFMRuntimeGpu&,const JFMRuntimeFitRequest&,const GpuParamLayout&,
    const std::function<bool()>& cancelled);
sst::math::model::EvalStatus EvaluateJFMRuntimeGpu(const JFMRuntimeGpu&,const sst::math::model::CompiledModel&,
    sst::math::model::InputView,std::span<const double>,std::span<double> values,std::span<double> jacobian);
}
