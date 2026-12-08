#include "Analysis/JFMRuntimeFit.hpp"
#include "Analysis/JFMRuntimeGpu.hpp"
#include "Analysis/JFMMonteCarloStatistics.hpp"
#include "Analysis/Solver/solver/lm_policy425.hpp"
#include "Core/JobSystem/JobContext.hpp"
#include "Core/JobSystem/ParallelFor.hpp"
#include "Core/BuildInfo.hpp"
#include "Core/Logging/Logger.hpp"
#include <sst/physics/jfm_model.hpp>
#include <sst/physics/coupled_diode.hpp>
#include <algorithm>
#include <numeric>
#include <bit>

namespace SST::Prototypes::JFM {
using namespace sst::math::model;
std::shared_ptr<const JFMRuntimeRevision> CompileJFMRuntime(JFMRuntimeModel model) {
    if(model.loadStatus!=ErrorCode::Ok)throw ModelError(model.loadStatus,{},"runtime revision is read-only");
    if(model.id.empty()||!model.revision)throw ModelError(ErrorCode::InvalidModel,{},"runtime model requires ID and revision");
    std::vector<Primitive> catalog;
    for(const auto& p:sst::physics::jfmPrimitiveCatalog())catalog.push_back(p);
    for(const auto& p:sst::physics::coupledDiodeCatalog())catalog.push_back(p);
    auto compiled=std::make_shared<const CompiledModel>(compile(model.definition,catalog));
    return std::make_shared<const JFMRuntimeRevision>(JFMRuntimeRevision{std::move(model),std::move(compiled)});
}
namespace {
struct Objective425 {
    const JFMRuntimeFitRequest& request;
    const CompiledModel& model;
    JobContext* context;
    std::stop_token stop;
    Workspace workspace;
    std::vector<ParameterId> free;
    std::vector<std::size_t> indices;
    std::vector<double> parameters,values,jacobian,residualJacobian,measured;
    ErrorCode status = ErrorCode::Ok;
    double shift = 0;
    Objective425(const JFMRuntimeFitRequest& r,JobContext* c,std::stop_token s)
        :request(r),model(*r.revision->compiled),context(c),stop(s),parameters(r.starts),measured(r.data->measured) {
        for(std::size_t j=0;j<model.parameters().size();++j)if(model.parameters()[j].free) {free.push_back(model.parameters()[j].id);indices.push_back(j);}
        workspace.prepare(model,free.size());values.resize(measured.size());
        jacobian.resize(measured.size()*free.size());residualJacobian.resize(jacobian.size());
        if(r.objective==ObjectiveMode::IscShiftV1) {
            if(model.inputs().empty()||model.inputs()[0].unit!=volt)throw ModelError(ErrorCode::Dimension,{},"isc_shift requires voltage input 0");
            std::vector<double> v;for(std::size_t i=0;i<measured.size();++i)v.push_back(r.data->inputs[i*model.inputs().size()]);
            shift=lm::iscShift(v.data(),measured.data(),static_cast<int>(measured.size()));
            if(!std::isfinite(shift))throw ModelError(ErrorCode::Domain,{},"isc_shift requires measured V=0 bracket");
        }
    }
    bool cancelled() const {return stop.stop_requested()||(context&&context->IsCancellationRequested());}
    double operator()(GpuModelType,const GpuParamLayout&,const double* p,const double*,const double*,int,double* h,double* g,bool,bool) {
        if(cancelled()){status=ErrorCode::Cancelled;return lm::inf;}
        for(std::size_t c=0;c<free.size();++c)parameters[indices[c]]=p[c];
        auto evaluated=evaluate_batch(model,{request.data->inputs,measured.size()},parameters,
            {true,g!=nullptr,free},{values,g?std::span<double>{jacobian}:std::span<double>{}},workspace,stop);
        status=evaluated.code;if(!evaluated)return lm::inf;
        if(g){std::fill_n(h,64,0);std::fill_n(g,8,0);}
        double chi=0;
        for(std::size_t i=0;i<measured.size();++i) {
            const double sigma=request.data->sigma.empty()?1:request.data->sigma[i];
            double residual,derivative;
            if(request.objective==ObjectiveMode::LogLegacyV1) {
                residual=lm::relativeLogResidual(values[i],measured[i]);derivative=-1/values[i]/std::log(measured[i]);
            } else {
                GpuParamLayout l;l.objective=request.objective==ObjectiveMode::SignedSigmaV1?JfmObjective::SignedSigma:JfmObjective::IscShift;l.shift=shift;
                residual=lm::statisticalResidual(values[i],measured[i],sigma,l,&derivative);
            }
            if(!std::isfinite(residual)||!std::isfinite(derivative)){status=ErrorCode::Domain;return lm::inf;}
            chi+=residual*residual;
            if(g)for(std::size_t c=0;c<free.size();++c) {
                const double jc=jacobian[i*free.size()+c]*derivative;residualJacobian[i*free.size()+c]=jc;
                g[c]+=jc*residual;
                for(std::size_t k=0;k<=c;++k)h[c*8+k]+=jc*jacobian[i*free.size()+k]*derivative;
            }
        }
        if(g)for(std::size_t c=0;c<free.size();++c)for(std::size_t k=0;k<c;++k)h[k*8+c]=h[c*8+k];
        if(!std::isfinite(chi))status=ErrorCode::Domain;
        return chi;
    }
};
// LM425 owns its numerical policy; this view keeps one reusable VM workspace per worker.
struct ObjectiveRef {
    Objective425* value;
    bool cancelled() const{return value->cancelled();}
    double projectedGradient(const GpuParamLayout& l,const double* p,double chi,const double* h,const double* g) const {
        // Known-sigma residuals have unit noise: do not amplify solver roundoff
        // into a false nonstationarity when deterministic recovery reaches chi~0.
        return lm::gradient(l,p,l.objective==JfmObjective::LogLegacy?chi:std::max(chi,double(std::max(1,l.dof))),h,g);
    }
    template<class... T> double operator()(T&&... args){return (*value)(std::forward<T>(args)...);}
};
void validate(const JFMRuntimeFitRequest& r) {
    if(!r.revision||!r.revision->compiled||!r.data||r.runId.empty())throw ModelError(ErrorCode::InvalidModel,{},"missing runtime request owners/ID");
    const auto& m=*r.revision->compiled;const auto n=r.data->measured.size();
    if(m.outputSignature()!=Signature{amp})throw ModelError(ErrorCode::Dimension,{},"JFM runtime output must be current in SI amperes");
    if(!n||n>Limits::points||r.data->inputs.size()!=n*m.inputs().size()||r.starts.size()!=m.parameters().size()||
        (!r.data->sigma.empty()&&r.data->sigma.size()!=n))throw ModelError(ErrorCode::BufferSize,{},"runtime data shape");
    if(r.samples<0||r.samples>30000||r.iterations<1||r.iterations>10000)throw ModelError(ErrorCode::Limit,{},"runtime iteration/sample budget");
    if(!r.data->rowIds.empty()&&r.data->rowIds.size()!=n)throw ModelError(ErrorCode::BufferSize,{},"runtime selected row IDs");
    if(static_cast<unsigned>(r.objective)>2||static_cast<unsigned>(r.noise)>3)throw ModelError(ErrorCode::InvalidModel,{},"unknown runtime policy version");
    int free=0;for(std::size_t j=0;j<m.parameters().size();++j) {
        const auto& p=m.parameters()[j];free+=p.free;
        if(!std::isfinite(r.starts[j])||r.starts[j]<p.lower||r.starts[j]>p.upper)throw ModelError(ErrorCode::Domain,{},"runtime starts outside bounds");
    }
    // shortcut: the existing LM425 has eight free columns; widen its whole kernel before accepting larger fits.
    if(free>8)throw ModelError(ErrorCode::Limit,{},"LM425 supports eight free parameters");
    for(double x:r.data->measured)if(!std::isfinite(x))throw ModelError(ErrorCode::Domain,{},"nonfinite measured current");
    for(double x:r.data->sigma)if(!(x>0)||!std::isfinite(x))throw ModelError(ErrorCode::Domain,{},"sigma must be finite and positive");
    if(r.samples && r.data->sigma.empty()&&r.noise!=NoiseAssumption::Deterministic)throw ModelError(ErrorCode::Domain,{},"MC requires explicit fixed sigma");
}
JFMRuntimeRun fit(Objective425& o,const GpuParamLayout& l,const lm::Result* gpu=nullptr) {
    double start[8]{};for(std::size_t c=0;c<o.free.size();++c)start[c]=o.request.starts[o.indices[c]];
    const auto solved=gpu?*gpu:lm::fit_variant<ObjectiveRef,false>(GpuModelType::SD0,l,start,nullptr,nullptr,static_cast<int>(o.measured.size()),o.request.iterations,{&o});
    if(o.cancelled())throw ModelError(ErrorCode::Cancelled,{},"runtime fit cancelled");
    double h[64],g[8];const double chi=o(GpuModelType::SD0,l,solved.p,nullptr,nullptr,0,h,g,true,true);
    if(o.cancelled())throw ModelError(ErrorCode::Cancelled,{},"runtime fit cancelled before assessment");
    JFMRuntimeRun out;out.id=o.request.runId;out.modelId=o.request.revision->model.id;out.revision=o.request.revision->model.revision;
    out.generation=o.request.generation;out.seed=o.request.seed;out.objective=o.request.objective;out.noise=o.request.noise;
    if(o.request.data->sigma.empty()&&out.noise!=NoiseAssumption::Deterministic)out.noise=NoiseAssumption::Estimated;
    out.parameters=o.parameters;out.chiSquared=chi;out.iterations=solved.iterations;
    out.projectedGradient=solved.gradient;
    bool bound=false;for(std::size_t c=0;c<o.free.size();++c)bound|=solved.p[c]<=l.min_bounds[c]||solved.p[c]>=l.max_bounds[c];
    auto solver=solved.status==1?SolverStatus::Stationary:solved.status==0?SolverStatus::MaxIterations:solved.status==2?SolverStatus::Invalid:solved.status==5?SolverStatus::Cancelled:SolverStatus::DampingExhausted;
    if(o.free.empty()&&o.status==ErrorCode::Ok)solver=SolverStatus::Stationary;
    auto id=o.status==ErrorCode::Ok?identify(o.residualJacobian,o.measured.size(),o.free.size(),bound):Identifiability::Unknown;
    out.acceptance=assess(o.status,solver,id,o.request.objective,out.noise,chi,o.measured.size(),o.free.size());
    return out;
}
}
std::uint64_t JFMRuntimeInputFingerprint(const JFMRuntimeData& data) {
    std::uint64_t fingerprint=14695981039346656037ull;
    auto word=[&](std::uint64_t value){for(int b=0;b<8;++b){fingerprint^=(value>>(b*8))&255;fingerprint*=1099511628211ull;}};
    for(const auto* values:{&data.inputs,&data.measured,&data.sigma}){word(values->size());for(double v:*values)word(std::bit_cast<std::uint64_t>(v));}
    for(auto id:data.rowIds)word(id);return fingerprint;
}
std::shared_ptr<const JFMRuntimeResult> RunJFMRuntime(const JFMRuntimeFitRequest& r,JobContext* context,std::stop_token stop) {
    validate(r);Objective425 o(r,context,stop);
    GpuParamLayout l;l.n_free=static_cast<int>(o.free.size());l.n_total=l.n_free;l.dof=static_cast<int>(o.measured.size())-l.n_free;
    l.objective=r.objective==ObjectiveMode::LogLegacyV1?JfmObjective::LogLegacy:r.objective==ObjectiveMode::IscShiftV1?JfmObjective::IscShift:JfmObjective::SignedSigma;
    for(int c=0;c<l.n_free;++c) {
        const auto& p=o.model.parameters()[o.indices[c]];l.free_to_total[c]=c;
        l.fixed_values[c]=r.starts[o.indices[c]];l.min_bounds[c]=p.lower;l.max_bounds[c]=p.upper;
    }
    l.shift=o.shift;
    JFMRuntimeGpuCompilation compilation;std::optional<JFMRuntimeGpuBatch> gpu;
    if(r.preferGpu) {
        auto workers=context?context->GetWorkerCount():1;
        if(ParallelWorkerBudget)workers=std::min(workers,ParallelWorkerBudget);
        compilation.reason=JFMRuntimeGpuLimit(r);
        if(compilation.reason.empty())compilation.reason=JFMRuntimeGpuPreferenceReason(r,workers);
        if(compilation.reason.empty())compilation=PrepareJFMRuntimeGpu(*r.revision,stop);
        if(compilation.kernel)try {gpu=FitJFMRuntimeGpu(*compilation.kernel,r,l,[&]{return o.cancelled();});}
        catch(const ModelError& e){if(e.code==ErrorCode::Cancelled)throw;compilation.reason=e.what();}
        catch(const std::exception& e){compilation.reason=e.what();}
    } else compilation.reason="CPU selected: GPU preference is disabled";
    DS_LOG_INFO("JFM runtime backend={} reason={}",gpu?"nvrtc-fp64-v1":"cpu-vm",compilation.reason);
    auto out=std::make_shared<JFMRuntimeResult>();out->fit=fit(o,l,gpu?&gpu->baseline:nullptr);
    out->fit.backend=gpu?"nvrtc-fp64-v1":"cpu-vm";out->fit.fallbackReason=compilation.reason;
    out->fit.gpuCompileMs=compilation.milliseconds;out->fit.gpuRunMs=gpu?gpu->milliseconds:0;
    out->fit.input=r.data;out->fit.characteristicId=r.characteristicId;
    // Typed byte fingerprint is provenance only, never a transport or a security digest.
    out->fit.inputFingerprint=JFMRuntimeInputFingerprint(*r.data);out->fit.rowIds=r.data->rowIds;out->fit.starts=r.starts;
    const auto& build=GetBuildInfo();out->fit.buildHash=build.sourceSha256;out->fit.toolchain=build.toolchain;
    out->fit.iterationLimit=r.iterations;out->fit.samples=r.samples;
    if(!r.samples)return out;
    if(out->fit.acceptance.validity!=ErrorCode::Ok)throw ModelError(out->fit.acceptance.validity,{},"invalid fitted MC baseline");
    auto& mc=out->monteCarlo;mc.freeParameterCount=l.n_free;mc.confidenceAvailable=r.noise!=NoiseAssumption::Deterministic;
    mc.noiseSeed=r.seed;mc.noiseRecipeVersion=2;mc.currentSigma=r.data->sigma;mc.currentUnit="A";
    mc.noiseAmplitude=r.noise==NoiseAssumption::Deterministic?std::vector<double>(o.measured.size(),0):r.data->sigma;
    if(!o.model.inputs().empty()&&o.model.inputs()[0].unit==volt)
        for(std::size_t i=0;i<o.measured.size();++i)mc.voltage.push_back(r.data->inputs[i*o.model.inputs().size()]);
    for(const auto& p:o.model.parameters()) {mc.parameterNames.push_back(p.name);mc.parameterLowerBounds.push_back(p.lower);mc.parameterUpperBounds.push_back(p.upper);mc.parameterFree.push_back(p.free);}
    // Baseline is the fitted model, fixed once; measured sigma is never rescaled by a noisy draw.
    mc.idealCurrent=o.values;mc.samples.resize(r.samples);out->sampleAcceptance.resize(r.samples);
    auto chunk=[&](Objective425& worker,std::size_t c) {
      for(int s=int(c*32);s<std::min(r.samples,int((c+1)*32));++s) {
        if(worker.cancelled())throw ModelError(ErrorCode::Cancelled,{},"runtime MC cancelled");
        for(std::size_t i=0;i<worker.measured.size();++i)worker.measured[i]=mc.idealCurrent[i]+(r.noise==NoiseAssumption::Deterministic?0:r.data->sigma[i]*lm::normal(r.seed,s,static_cast<int>(i)));
        auto draw=fit(worker,l,gpu?&gpu->draws[s]:nullptr);JFMMonteCarloSample sample;sample.parameters=std::move(draw.parameters);sample.usedGpu=gpu.has_value();
        sample.converged=draw.acceptance.validity==ErrorCode::Ok;sample.accepted=draw.acceptance.quality==Quality::Accepted;
        sample.solverConverged=draw.acceptance.solverStatus==SolverStatus::Stationary;sample.flatDirections=draw.acceptance.identifiability==Identifiability::Flat;
        sample.lmStatus=draw.acceptance.solverStatus==SolverStatus::Stationary?1:draw.acceptance.solverStatus==SolverStatus::MaxIterations?0:draw.acceptance.solverStatus==SolverStatus::Invalid?2:3;
        sample.stopReason=sample.solverConverged?"stationary":sample.lmStatus==0?"max_iterations":sample.lmStatus==2?"invalid":"damping_exhausted";
        sample.chiSquared=sample.objectiveChiSquared=draw.chiSquared;sample.iterations=draw.iterations;sample.fitMethod="LM425/runtime-v1";
        sample.reducedChiSquared=draw.acceptance.reducedChiSquared.value_or(std::numeric_limits<double>::quiet_NaN());
        mc.samples[s]=std::move(sample);out->sampleAcceptance[s]=draw.acceptance;
      }
    };
    const auto chunks=(std::size_t(r.samples)+31)/32;
    if(context) {
        if(!ParallelFor(*context,chunks,[&](std::size_t c){Objective425 worker(r,context,stop);chunk(worker,c);},0,1,stop))
            throw ModelError(ErrorCode::Cancelled,{},"runtime MC cancelled between chunks");
    } else for(std::size_t c=0;c<chunks;++c)chunk(o,c);
    if(o.cancelled())throw ModelError(ErrorCode::Cancelled,{},"runtime MC cancelled before publication");
    mc.uncertainty=CalculateJFMUncertainty(mc);
    return out;
}
}
