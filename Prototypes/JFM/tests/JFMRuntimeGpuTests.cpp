#include <gtest/gtest.h>
#include "Analysis/JFMRuntimeGpu.hpp"
#include "Analysis/JFMModelFormula.hpp"
#include "IO/JFMRuntimeJobs.hpp"
#include "Analysis/Solver/gpu/gpu_backend.hpp"
#include <sst/physics/jfm_model.hpp>
#include <sst/physics/coupled_diode.hpp>
#include <filesystem>
#include <fstream>
#include <thread>
#include <iostream>
#include <numeric>

using namespace SST::Prototypes::JFM;
using namespace sst::math::model;
namespace {
class JFMRuntimeGpuTest:public testing::Test {
    void SetUp() override {if(!gpuQueryDevice().available)GTEST_SKIP()<<"CUDA device unavailable";}
};
double ks(std::vector<double> a,std::vector<double> b) {
    std::sort(a.begin(),a.end());std::sort(b.begin(),b.end());size_t i=0,j=0;double distance=0;
    while(i<a.size()||j<b.size()){double v=j==b.size()||(i<a.size()&&a[i]<b[j])?a[i]:b[j];
        while(i<a.size()&&a[i]<=v)++i;while(j<b.size()&&b[j]<=v)++j;distance=std::max(distance,std::abs(double(i)/a.size()-double(j)/b.size()));}return distance;
}
JFMRuntimeFitRequest request(int type,double percent) {
    auto d=sst::physics::jfmModelDefinition(sst::physics::JfmBuiltin(type));
    for(auto& p:d.parameters){p.free=p.name=="I0"||p.name=="A";if(p.name=="I0"){p.lower=1e-12;p.upper=1e-8;}if(p.name=="A"){p.lower=.5;p.upper=3;}}
    JFMRuntimeFitRequest r;r.revision=CompileJFMRuntime({"gpu-parity",1,d});r.runId="gpu-parity";
    std::vector<double> truth;for(const auto& p:r.revision->compiled->parameters())truth.push_back(p.value);r.starts=truth;r.starts[0]*=1.1;r.starts[1]*=.98;
    auto data=std::make_shared<JFMRuntimeData>();
    for(int i=0;i<41;++i){data->inputs.push_back(.02+i*.02);data->inputs.push_back(300);}
    data->measured.resize(41);Workspace w;w.prepare(*r.revision->compiled,0);
    auto status=evaluate_batch(*r.revision->compiled,{data->inputs,41},truth,{}, {data->measured,{}},w);if(!status)throw std::runtime_error("invalid GPU fixture");
    for(auto v:data->measured)data->sigma.push_back(percent*.01*std::max(std::abs(v),1e-5));r.data=data;return r;
}
std::shared_ptr<const JFMRuntimeResult> pooled(const JFMRuntimeFitRequest& r,SST::JobSystem& jobs,SST::CommandRegistry& commands) {
    auto submission=std::make_shared<JFMRuntimeSubmission>();submission->request=r;submission->slot=std::make_shared<JFMRuntimeSlot>();submission->request.generation=submission->slot->Invalidate();
    SST::CommandContext c;c.Set("jfm.runtime.submission",submission);auto executed=commands.Execute(SST::CommandID("jfm.runtime.fit"),c);
    if(!executed)throw std::runtime_error("runtime command failed");const auto deadline=std::chrono::steady_clock::now()+std::chrono::minutes(5);
    while(std::chrono::steady_clock::now()<deadline){auto status=jobs.TryGetStatus(submission->job);if(status==SST::JobStatus::Completed||status==SST::JobStatus::Failed||status==SST::JobStatus::Cancelled)break;std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    auto out=submission->slot->Snapshot();if(!out){auto failure=submission->slot->Failure();throw std::runtime_error(failure?failure->message:"runtime pool timeout");}return out;
}
}
TEST_F(JFMRuntimeGpuTest, ValueJacobianAllBlocksAndCoupled) {
    double maxValue=0,maxJacobian=0;
    for(int block=0;block<11;++block) {
        auto d=block==10?sst::physics::coupledDiodeDefinition():sst::physics::jfmModelDefinition(sst::physics::JfmBuiltin(block));
        auto revision=CompileJFMRuntime({"parity",1,d});auto compiled=PrepareJFMRuntimeGpu(*revision);
        ASSERT_TRUE(compiled.kernel)<<compiled.reason;
        std::vector<double> p;std::vector<ParameterId> free;for(const auto& q:revision->compiled->parameters()){p.push_back(q.value);free.push_back(q.id);}
        Workspace w;w.prepare(*revision->compiled,free.size());
        for(double temperature:{180.,300.,400.})for(double voltage:{-.8,-.1,-0.,0.,2e-10,std::nextafter(2e-10,0.),std::nextafter(2e-10,1.),.001,.02,.2,.5,.8,1.}) {
            const double x[]={voltage,temperature};double a,b;std::vector<double> aj(free.size()),bj(free.size());
            auto cpu=evaluate_batch(*revision->compiled,{x,1},p,{true,true,free},{{&a,1},aj},w);
            auto gpu=EvaluateJFMRuntimeGpu(*compiled.kernel,*revision->compiled,{x,1},p,{&b,1},bj);
            ASSERT_EQ(cpu.code,gpu.code)<<block<<" "<<voltage;if(!cpu)continue;
            const double valueScale=std::abs(a)<1e-4*.03?.03:std::abs(a);
            const double dv=std::abs(a-b)/valueScale;maxValue=std::max(maxValue,dv);EXPECT_LE(dv,1e-12);
            for(size_t j=0;j<aj.size();++j){const double zeroScale=.03/std::max(std::abs(p[j]),1e-30);
                const double scale=std::abs(aj[j])<1e-8*zeroScale?zeroScale:std::abs(aj[j]);
                const double dj=std::abs(aj[j]-bj[j])/scale;maxJacobian=std::max(maxJacobian,dj);EXPECT_LE(dj,1e-11);}
        }
    }
    std::cout<<"GPU_PARITY value_scaled="<<maxValue<<" jacobian_scaled="<<maxJacobian<<'\n';
}
TEST_F(JFMRuntimeGpuTest, CacheIdentityPinningCancellationAndFallback) {
    auto r=request(7,1);auto a=PrepareJFMRuntimeGpu(*r.revision);ASSERT_TRUE(a.kernel)<<a.reason;
    auto model=r.revision->model;model.revision=2;for(auto& n:model.definition.nodes)n.id=NodeId(unsigned(n.id)+1000);
    for(auto& n:model.definition.nodes)for(auto& op:n.operands)op=NodeId(unsigned(op)+1000);model.definition.output=NodeId(unsigned(model.definition.output)+1000);
    auto revision=CompileJFMRuntime(model);auto b=PrepareJFMRuntimeGpu(*revision);ASSERT_TRUE(b.kernel)<<b.reason;EXPECT_TRUE(b.cacheHit);EXPECT_EQ(a.kernel,b.kernel);
    std::stop_source stop;stop.request_stop();EXPECT_THROW(PrepareJFMRuntimeGpu(*revision,stop.get_token()),ModelError);
    auto original=RunJFMRuntime(r);r.preferGpu=true;auto gpu=RunJFMRuntime(r);ASSERT_EQ(gpu->fit.backend,"nvrtc-fp64-v1")<<gpu->fit.fallbackReason;
    EXPECT_EQ(gpu->fit.revision,1);EXPECT_EQ(gpu->fit.acceptance.solverStatus,original->fit.acceptance.solverStatus);
    for(int i=1;i<=9;++i){auto changed=r.revision->model;changed.definition.parameters.back().value+=i*1e-4;
        auto version=CompileJFMRuntime(changed);auto entry=PrepareJFMRuntimeGpu(*version);ASSERT_TRUE(entry.kernel)<<entry.reason;}
    double pinnedValue=0,pinnedJacobian[2];
    EXPECT_TRUE(EvaluateJFMRuntimeGpu(*a.kernel,*r.revision->compiled,{{r.data->inputs.data(),2},1},r.starts,{&pinnedValue,1},pinnedJacobian));
    auto evicted=PrepareJFMRuntimeGpu(*r.revision);ASSERT_TRUE(evicted.kernel)<<evicted.reason;EXPECT_FALSE(evicted.cacheHit);EXPECT_NE(evicted.kernel,a.kernel);
    JFMRuntimeSlot slot;auto generation=slot.Invalidate();ASSERT_TRUE(slot.Publish(generation,gpu));slot.Invalidate();EXPECT_FALSE(slot.Publish(generation,original));EXPECT_EQ(slot.Snapshot(),gpu);
    GpuParamLayout l;l.n_free=2;EXPECT_THROW(FitJFMRuntimeGpu(*a.kernel,r,l,[]{return true;}),ModelError);
    l.n_total=2;l.dof=int(r.data->measured.size())-2;l.objective=JfmObjective::SignedSigma;
    for(int j=0;j<2;++j){const auto& p=r.revision->compiled->parameters()[j];l.free_to_total[j]=j;l.fixed_values[j]=r.starts[j];l.min_bounds[j]=p.lower;l.max_bounds[j]=p.upper;}
    r.samples=8225;int probes=0;const auto started=std::chrono::steady_clock::now();
    try {FitJFMRuntimeGpu(*a.kernel,r,l,[&]{return ++probes>4;});FAIL();}catch(const ModelError& e){EXPECT_EQ(e.code,ErrorCode::Cancelled);}
    std::cout<<"GPU_CANCEL chunks_completed=1 ms="<<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count()<<std::endl;
    auto jobs=SST::CreateRef<SST::JobSystem>(SST::Ref<SST::EventBus>{},1);SST::CommandRegistry commands;ASSERT_TRUE(RegisterJFMRuntimeCommand(commands,jobs));ASSERT_TRUE(jobs->PauseAllJobs());
    auto submission=std::make_shared<JFMRuntimeSubmission>();submission->request=r;submission->request.samples=0;submission->slot=std::make_shared<JFMRuntimeSlot>();submission->request.generation=submission->slot->Invalidate();
    ASSERT_TRUE(submission->slot->Publish(submission->request.generation,gpu));SST::CommandContext c;c.Set("jfm.runtime.submission",submission);ASSERT_TRUE(commands.Execute(SST::CommandID("jfm.runtime.fit"),c));
    submission->slot->Invalidate();ASSERT_TRUE(jobs->ResumeAllJobs());
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);
    while(jobs->TryGetStatus(submission->job)!=SST::JobStatus::Completed&&std::chrono::steady_clock::now()<deadline)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    EXPECT_EQ(jobs->TryGetStatus(submission->job),SST::JobStatus::Completed);EXPECT_EQ(submission->slot->Snapshot(),gpu);jobs->Shutdown();
    r.samples=0;
    r.iterations=1001;auto fallback=RunJFMRuntime(r);EXPECT_EQ(fallback->fit.backend,"cpu-vm");EXPECT_FALSE(fallback->fit.fallbackReason.empty());
}
TEST(JFMRuntimeBackend, AvailabilityIsReportedWithoutSkipping) {
    auto r=request(7,1);r.preferGpu=true;
    const auto compilation=PrepareJFMRuntimeGpu(*r.revision);
    const auto result=RunJFMRuntime(r);
    if(compilation.kernel) {
        EXPECT_EQ(result->fit.backend,"nvrtc-fp64-v1")<<result->fit.fallbackReason;
        EXPECT_TRUE(result->fit.fallbackReason.empty());
    } else {
        EXPECT_TRUE(!gpuQueryDevice().available||compilation.reason.starts_with("NVRTC unavailable")||compilation.reason=="CUDA/NVRTC is not built")<<compilation.reason;
        EXPECT_EQ(result->fit.backend,"cpu-vm");
        EXPECT_FALSE(result->fit.fallbackReason.empty());
        EXPECT_EQ(result->fit.fallbackReason,compilation.reason);
    }
}
TEST_F(JFMRuntimeGpuTest, IndependentTwentyThousandMcPerNoiseDarkLightNonlinear) {
    constexpr int n=20000;
    auto jobs=SST::CreateRef<SST::JobSystem>(SST::Ref<SST::EventBus>{},23);SST::CommandRegistry commands;ASSERT_TRUE(RegisterJFMRuntimeCommand(commands,jobs));
    for(int block:{3,7,9})for(double percent:{.5,1.,3.,5.}) {
        auto r=request(block,percent);r.samples=n;r.seed=202612061;
        auto start=std::chrono::steady_clock::now();auto cpu=pooled(r,*jobs,commands);const auto cpuMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        r.preferGpu=true;r.forceGpu=true;r.seed=202612062;start=std::chrono::steady_clock::now();auto gpu=pooled(r,*jobs,commands);const auto gpuMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        ASSERT_EQ(gpu->fit.backend,"nvrtc-fp64-v1")<<gpu->fit.fallbackReason;
        int stationary=0,reference=0;for(int s=0;s<n;++s){stationary+=gpu->monteCarlo.samples[s].solverConverged;reference+=cpu->monteCarlo.samples[s].solverConverged;}
        EXPECT_GE(stationary,int(.99*n));EXPECT_GE(reference,int(.99*n));
        for(int j:{0,1}) {
            std::vector<double>a,b;for(int s=0;s<n;++s){a.push_back(cpu->monteCarlo.samples[s].parameters[j]);b.push_back(gpu->monteCarlo.samples[s].parameters[j]);}
            const double distance=ks(a,b);std::sort(a.begin(),a.end());std::sort(b.begin(),b.end());
            const double sigma=cpu->monteCarlo.uncertainty[j].standardDeviation,delta=std::abs(a[n/2]-b[n/2]);
            EXPECT_LE(delta,.1*sigma);EXPECT_LE(distance,1.628*std::sqrt(2./n));
            std::cout<<"GPU_MC block="<<block<<" noise="<<percent<<" column="<<j<<" delta_over_sigma="<<delta/sigma<<" KS="<<distance<<" stationary="<<stationary<<" cpu_stationary="<<reference<<" cpu_ms="<<cpuMs<<" gpu_ms="<<gpuMs<<" compile_ms="<<gpu->fit.gpuCompileMs<<" device_ms="<<gpu->fit.gpuRunMs<<std::endl;
        }
    }
}
TEST_F(JFMRuntimeGpuTest, ScalarOpsStructuralSingularitiesAndImplicitEdges) {
    std::vector<Parameter> table={{ParameterId(0),"a",{},1,-10,10,true},{ParameterId(1),"b",{},2,-10,10,true},
        {ParameterId(2),"scale",{amp},.03,.03,.03,false}};
    for(const char* expression:{"scale * (-a + exp(a) + expm1(a) - a / b)","scale * log(a)","scale * log1p(a)","scale * sqrt(a*a)","scale * pow(a,b)"}) {
        auto revision=CompileJFMRuntime({"scalar",1,ParseJFMFormula(expression,table)});auto compiled=PrepareJFMRuntimeGpu(*revision);ASSERT_TRUE(compiled.kernel)<<compiled.reason;
        Workspace w;w.prepare(*revision->compiled,2);const ParameterId free[]={ParameterId(0),ParameterId(1)};
        for(double x:{-1.,0.,1e-300,.2,1.,3.}) {
            double p[]={x,2,.03},input[]={0,300},a,b,aj[2],bj[2];
            const auto cpu=evaluate_batch(*revision->compiled,{input,1},p,{true,true,free},{{&a,1},aj},w);
            const auto gpu=EvaluateJFMRuntimeGpu(*compiled.kernel,*revision->compiled,{input,1},p,{&b,1},bj);
            ASSERT_EQ(cpu.code,gpu.code)<<expression<<" a="<<x;if(!cpu)continue;
            EXPECT_NEAR(a,b,1e-12*std::max(.03,std::abs(a)));for(int j=0;j<2;++j)EXPECT_NEAR(aj[j],bj[j],1e-11*std::max(.03,std::abs(aj[j])));
        }
    }
    auto definition=sst::physics::coupledDiodeDefinition();auto revision=CompileJFMRuntime({"implicit-edges",1,definition});auto compiled=PrepareJFMRuntimeGpu(*revision);ASSERT_TRUE(compiled.kernel)<<compiled.reason;
    std::vector<double> p;std::vector<ParameterId> free;for(const auto& q:revision->compiled->parameters()){p.push_back(q.value);free.push_back(q.id);}
    Workspace w;w.prepare(*revision->compiled,free.size());
    for(double rs:{0.,1e-16,1.})for(double v:{-.8,0.,.2,.8}) {
        p[4]=rs;double x[]={v,300},a,b;std::vector<double> aj(free.size()),bj(free.size());
        auto cpu=evaluate_batch(*revision->compiled,{x,1},p,{true,true,free},{{&a,1},aj},w);
        auto gpu=EvaluateJFMRuntimeGpu(*compiled.kernel,*revision->compiled,{x,1},p,{&b,1},bj);ASSERT_EQ(cpu.code,gpu.code);if(!cpu)continue;
        EXPECT_NEAR(a,b,1e-12*std::max(.03,std::abs(a)));for(size_t j=0;j<aj.size();++j)EXPECT_NEAR(aj[j],bj[j],1e-11*std::max(.03/std::max(std::abs(p[j]),1e-30),std::abs(aj[j])));
    }
}
TEST_F(JFMRuntimeGpuTest, CoupledFitAndMonteCarloUseTheSameTypedPath) {
    auto definition=sst::physics::coupledDiodeDefinition();
    for(auto& p:definition.parameters){p.free=p.name=="I01"||p.name=="Iph";if(p.name=="I01"){p.lower=1e-12;p.upper=1e-8;}if(p.name=="Iph"){p.lower=0;p.upper=.1;}}
    JFMRuntimeFitRequest r;r.revision=CompileJFMRuntime({"coupled-gpu",1,definition});r.runId="coupled-gpu";r.samples=96;
    for(const auto& p:r.revision->compiled->parameters())r.starts.push_back(p.value);
    auto data=std::make_shared<JFMRuntimeData>();for(int i=0;i<41;++i){data->inputs.push_back(-.2+i*.025);data->inputs.push_back(300);}
    data->measured.resize(41);data->sigma.assign(41,1e-4);Workspace w;w.prepare(*r.revision->compiled,0);
    ASSERT_TRUE(evaluate_batch(*r.revision->compiled,{data->inputs,41},r.starts,{}, {data->measured,{}},w));r.data=data;r.starts[0]*=1.1;r.starts[6]*=.95;
    auto jobs=SST::CreateRef<SST::JobSystem>(SST::Ref<SST::EventBus>{},23);SST::CommandRegistry commands;ASSERT_TRUE(RegisterJFMRuntimeCommand(commands,jobs));
    auto cpu=pooled(r,*jobs,commands);r.preferGpu=true;auto gpu=pooled(r,*jobs,commands);
    ASSERT_EQ(gpu->fit.backend,"nvrtc-fp64-v1")<<gpu->fit.fallbackReason;ASSERT_EQ(gpu->fit.acceptance.validity,ErrorCode::Ok);
    EXPECT_EQ(gpu->fit.acceptance.solverStatus,SolverStatus::Stationary);ASSERT_EQ(gpu->monteCarlo.samples.size(),96);
    for(size_t j=0;j<r.starts.size();++j){EXPECT_NEAR(cpu->fit.parameters[j],gpu->fit.parameters[j],1e-6*std::max(std::abs(cpu->fit.parameters[j]),1e-20));
        for(size_t s=0;s<96;++s)EXPECT_NEAR(cpu->monteCarlo.samples[s].parameters[j],gpu->monteCarlo.samples[s].parameters[j],1e-6*std::max(std::abs(cpu->monteCarlo.samples[s].parameters[j]),1e-20));}
    ModelDefinition parameterless;parameterless.outputSignature={amp};Node constant;
    constant.id=NodeId(1);constant.signature={amp};constant.constant=.03;parameterless.nodes.push_back(constant);parameterless.output=constant.id;
    r.revision=CompileJFMRuntime({"parameterless",1,parameterless});r.starts.clear();r.samples=3;
    auto fixedData=std::make_shared<JFMRuntimeData>();fixedData->measured.assign(3,.03);fixedData->sigma.assign(3,1e-4);r.data=fixedData;
    auto fixed=pooled(r,*jobs,commands);ASSERT_EQ(fixed->fit.backend,"nvrtc-fp64-v1")<<fixed->fit.fallbackReason;
    EXPECT_EQ(fixed->fit.acceptance.validity,ErrorCode::Ok);EXPECT_TRUE(fixed->fit.parameters.empty());EXPECT_EQ(fixed->monteCarlo.samples.size(),3);
    jobs->Shutdown();
}
TEST_F(JFMRuntimeGpuTest, EndToEndTimingsAgainstBuiltinAndCorePool) {
    auto jobs=SST::CreateRef<SST::JobSystem>(SST::Ref<SST::EventBus>{},23);SST::CommandRegistry commands;
    ASSERT_TRUE(RegisterJFMRuntimeCommand(commands,jobs));
    for(int block:{3,7,9}) {
        auto r=request(block,1);auto compilation=PrepareJFMRuntimeGpu(*r.revision);ASSERT_TRUE(compilation.kernel)<<compilation.reason;
        std::cout<<"GPU_COMPILE block="<<block<<" ms="<<compilation.milliseconds<<" cache_hit="<<compilation.cacheHit<<" registers="<<compilation.registers<<" local_bytes="<<compilation.localBytes<<std::endl;
        GpuMonteCarloRequest builtin;builtin.model_type=GpuModelType(block);builtin.layout.n_total=7;builtin.layout.n_free=2;
        builtin.layout.dof=int(r.data->measured.size())-2;builtin.layout.objective=JfmObjective::SignedSigma;builtin.nm_config.max_iter=r.iterations;builtin.nm_config.recovery=JfmRecovery::SingleStart;
        builtin.layout.free_to_total[0]=0;builtin.layout.free_to_total[1]=1;builtin.sigma=r.data->sigma;builtin.true_current=r.data->measured;builtin.noise_seed=r.seed;
        for(size_t j=0;j<r.revision->compiled->parameters().size();++j){const auto& p=r.revision->compiled->parameters()[j];builtin.layout.fixed_values[unsigned(p.id)]=r.starts[j];if(j<2){builtin.layout.min_bounds[j]=p.lower;builtin.layout.max_bounds[j]=p.upper;}}
        for(size_t i=0;i<r.data->measured.size();++i)builtin.voltages.push_back(r.data->inputs[i*2]);
        for(int rep=0;rep<5;++rep)for(int mode=0;mode<2;++mode) {
            r.samples=mode?20000:0;r.preferGpu=true;r.forceGpu=true;builtin.n_samples=mode?20000:1;builtin.generate_noise=mode!=0;
            auto runtime=[&]{r.preferGpu=true;r.forceGpu=true;const auto start=std::chrono::steady_clock::now();auto result=pooled(r,*jobs,commands);ASSERT_EQ(result->fit.backend,"nvrtc-fp64-v1")<<result->fit.fallbackReason;
                const int stationary=mode?int(std::count_if(result->monteCarlo.samples.begin(),result->monteCarlo.samples.end(),[](const auto& s){return s.solverConverged;})):int(result->fit.acceptance.solverStatus==SolverStatus::Stationary);
                std::cout<<"GPU_TIMING block="<<block<<" rep="<<rep<<" samples="<<r.samples<<" backend=runtime_gpu ms="<<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()<<" stationary="<<stationary<<std::endl;};
            auto reference=[&]{const auto start=std::chrono::steady_clock::now();auto result=gpuRunMonteCarlo(builtin);ASSERT_TRUE(result.success)<<result.message;
                const int stationary=int(std::count_if(result.results.begin(),result.results.end(),[](const auto& s){return s.solver_converged!=0;}));
                std::cout<<"GPU_TIMING block="<<block<<" rep="<<rep<<" samples="<<r.samples<<" backend=builtin_gpu ms="<<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()<<" stationary="<<stationary<<std::endl;};
            auto cpu=[&]{r.preferGpu=mode!=0;r.forceGpu=false;const auto start=std::chrono::steady_clock::now();auto result=pooled(r,*jobs,commands);ASSERT_TRUE(result);
                if(mode&&gpuQueryDevice().name=="NVIDIA GeForce RTX 4060"){EXPECT_EQ(result->fit.backend,"cpu-vm");EXPECT_FALSE(result->fit.fallbackReason.empty());}
                std::cout<<"GPU_TIMING block="<<block<<" rep="<<rep<<" samples="<<r.samples<<" backend="<<(mode?"selected_cpu":"cpu_pool23")<<" ms="<<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()<<std::endl;};
            if(rep%2){cpu();reference();runtime();}else{runtime();reference();cpu();}
        }
    }
    jobs->Shutdown();
}
TEST_F(JFMRuntimeGpuTest, CpuThresholdPreservesDrawsAndThirtyThousandCrossover) {
    auto jobs=SST::CreateRef<SST::JobSystem>(SST::Ref<SST::EventBus>{},23);SST::CommandRegistry commands;
    ASSERT_TRUE(RegisterJFMRuntimeCommand(commands,jobs));
    for(int block:{3,7,9}) {
        auto r=request(block,1);r.samples=64;r.seed=202612063;r.preferGpu=true;
        const auto reason=JFMRuntimeGpuPreferenceReason(r,23);
        if(gpuQueryDevice().name=="NVIDIA GeForce RTX 4060")EXPECT_FALSE(reason.empty());
        EXPECT_TRUE(JFMRuntimeGpuPreferenceReason(r,22).empty());
        r.forceGpu=true;EXPECT_TRUE(JFMRuntimeGpuPreferenceReason(r,23).empty());r.forceGpu=false;
        auto selected=pooled(r,*jobs,commands);r.preferGpu=false;auto cpu=pooled(r,*jobs,commands);
        if(!reason.empty()) {
            EXPECT_EQ(selected->fit.backend,"cpu-vm");EXPECT_EQ(selected->fit.fallbackReason,reason);
            EXPECT_EQ(selected->fit.parameters,cpu->fit.parameters);
            for(int s=0;s<r.samples;++s){EXPECT_EQ(selected->monteCarlo.samples[s].parameters,cpu->monteCarlo.samples[s].parameters);EXPECT_EQ(selected->monteCarlo.samples[s].solverConverged,cpu->monteCarlo.samples[s].solverConverged);}
        }
        r.samples=30000;r.forceGpu=true;
        auto start=std::chrono::steady_clock::now();cpu=pooled(r,*jobs,commands);
        const auto cpuMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        r.preferGpu=true;start=std::chrono::steady_clock::now();auto gpu=pooled(r,*jobs,commands);
        const auto gpuMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        EXPECT_EQ(gpu->fit.backend,"nvrtc-fp64-v1")<<gpu->fit.fallbackReason;
        std::cout<<"GPU_CROSSOVER block="<<block<<" samples=30000 cpu_ms="<<cpuMs<<" gpu_ms="<<gpuMs<<std::endl;
    }
    jobs->Shutdown();
}
