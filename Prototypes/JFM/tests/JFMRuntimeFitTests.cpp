#include <gtest/gtest.h>
#include "Analysis/JFMRuntimeFit.hpp"
#include "IO/JFMRuntimeJobs.hpp"
#include "IO/JFMProjectYamlSerializer.hpp"
#include "Analysis/Solver/solver/lm_core.hpp"
#include "Analysis/Solver/solver/lm_policy425.hpp"
#include "Core/JobSystem/JobContext.hpp"
#include <sst/physics/coupled_diode.hpp>
#include <sst/physics/jfm_model.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <thread>

using namespace SST;
using namespace SST::Prototypes::JFM;
using namespace sst::math::model;
namespace {
JFMRuntimeFitRequest linearRequest(bool flat=false) {
    ModelDefinition d;d.inputs={{dimensionless}};d.outputSignature={amp};
    d.parameters={{ParameterId(10),"slope",{amp},1.8,-10,10,true},{ParameterId(20),"Iph",{amp},.4,-10,10,true}};
    Node x;x.id=NodeId(1);x.op=Op::Input;
    Node p;p.id=NodeId(2);p.op=Op::Parameter;p.parameter=ParameterId(10);p.signature={amp};
    Node b=p;b.id=NodeId(3);b.parameter=ParameterId(20);
    Node mul;mul.id=NodeId(4);mul.op=Op::Multiply;mul.operands={p.id,x.id};mul.signature={amp};
    Node sub;sub.id=NodeId(5);sub.op=Op::Subtract;sub.operands={mul.id,b.id};sub.signature={amp};
    d.nodes={x,p,b,mul,sub};d.output=sub.id;
    JFMRuntimeFitRequest r;r.revision=CompileJFMRuntime({"signed-linear",7,d});r.starts={1.8,.4};r.runId="run-1";r.generation=3;
    auto data=std::make_shared<JFMRuntimeData>();
    for(int i=0;i<25;++i) {
        const double v=flat?1:(i-12)/12.;data->inputs.push_back(v);data->measured.push_back(2*v-.3);data->sigma.push_back(.02);
    }
    r.data=data;return r;
}
void waitJob(JobSystem& jobs,JobId id) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);
    while(std::chrono::steady_clock::now()<deadline) {
        auto s=jobs.TryGetStatus(id);
        if(s && (*s==JobStatus::Completed||*s==JobStatus::Failed||*s==JobStatus::Cancelled))return;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    FAIL()<<"runtime job did not finish";
}
double ks(std::vector<double> a,std::vector<double>b) {
    std::sort(a.begin(),a.end());std::sort(b.begin(),b.end());std::size_t i=0,j=0;double distance=0;
    while(i<a.size()||j<b.size()) {
        const double v=j==b.size()||(i<a.size()&&a[i]<b[j])?a[i]:b[j];
        while(i<a.size()&&a[i]<=v)++i;while(j<b.size()&&b[j]<=v)++j;
        distance=std::max(distance,std::abs(double(i)/a.size()-double(j)/b.size()));
    }
    return distance;
}
}
TEST(JFMRuntimeFit, SignedRecoverySigmaAndFourAxes) {
    auto r=linearRequest();auto out=RunJFMRuntime(r);
    ASSERT_EQ(out->fit.acceptance.validity,ErrorCode::Ok);
    EXPECT_NEAR(out->fit.parameters[0],2,1e-10);EXPECT_NEAR(out->fit.parameters[1],.3,1e-10);
    EXPECT_EQ(out->fit.acceptance.solverStatus,SolverStatus::Stationary);EXPECT_EQ(out->fit.acceptance.identifiability,Identifiability::FullRank);
    EXPECT_LE(out->fit.projectedGradient,lm::gtol);
    EXPECT_EQ(out->fit.acceptance.quality,Quality::Accepted);
    auto data=std::make_shared<JFMRuntimeData>(*r.data);data->measured[7]+=.2;r.data=data;
    auto a=RunJFMRuntime(r);for(auto& s:data->sigma)s*=10;auto b=RunJFMRuntime(r);
    EXPECT_NEAR(a->fit.chiSquared/b->fit.chiSquared,100,1e-7); // Failure injection: dropping sigma must fail.
    EXPECT_EQ(a->fit.acceptance.quality,Quality::Rejected);EXPECT_EQ(b->fit.acceptance.quality,Quality::Accepted);
    data->sigma.clear();out=RunJFMRuntime(r);EXPECT_EQ(out->fit.acceptance.quality,Quality::Undetermined);EXPECT_FALSE(out->fit.acceptance.pValue);
    data->sigma.assign(25,0);EXPECT_THROW(RunJFMRuntime(r),ModelError);
    auto wrong=linearRequest();auto model=wrong.revision->model;
    for(auto& p:model.definition.parameters)p.signature={volt};
    for(auto& n:model.definition.nodes)if(n.signature==Signature{amp})n.signature={volt};
    model.definition.outputSignature={volt};wrong.revision=CompileJFMRuntime(model);
    try {RunJFMRuntime(wrong);FAIL();}catch(const ModelError& e){EXPECT_EQ(e.code,ErrorCode::Dimension);}
}
TEST(JFMRuntimeFit, ExplicitCpuSelectionHasVisibleProvenance) {
    auto r=linearRequest();r.preferGpu=false;
    const auto out=RunJFMRuntime(r);
    EXPECT_EQ(out->fit.backend,"cpu-vm");
    EXPECT_EQ(out->fit.fallbackReason,"CPU selected: GPU preference is disabled");
}
TEST(JFMRuntimeFit, RankBoundsLegacyNoiseAndIterationBudget) {
    auto r=linearRequest(true);auto out=RunJFMRuntime(r);EXPECT_EQ(out->fit.acceptance.identifiability,Identifiability::Flat);EXPECT_EQ(out->fit.acceptance.quality,Quality::Undetermined);
    r=linearRequest();auto model=r.revision->model;model.definition.parameters[0].upper=1.9;r.revision=CompileJFMRuntime(model);
    out=RunJFMRuntime(r);EXPECT_EQ(out->fit.acceptance.identifiability,Identifiability::BoundLimited);EXPECT_EQ(out->fit.acceptance.quality,Quality::Undetermined);
    r=linearRequest();r.noise=NoiseAssumption::Correlated;out=RunJFMRuntime(r);EXPECT_EQ(out->fit.acceptance.quality,Quality::Undetermined);
    r.noise=NoiseAssumption::Deterministic;out=RunJFMRuntime(r);EXPECT_FALSE(out->fit.acceptance.pValue);
    r.samples=3;auto zero=std::make_shared<JFMRuntimeData>(*r.data);zero->sigma.clear();r.data=zero;out=RunJFMRuntime(r);
    ASSERT_EQ(out->monteCarlo.samples.size(),3);EXPECT_FALSE(out->monteCarlo.confidenceAvailable);
    EXPECT_EQ(out->monteCarlo.samples[0].parameters,out->monteCarlo.samples[2].parameters);
    EXPECT_EQ(out->sampleAcceptance[0].quality,Quality::Undetermined);EXPECT_FALSE(out->sampleAcceptance[0].pValue);
    r=linearRequest();r.iterations=1;out=RunJFMRuntime(r);EXPECT_EQ(out->fit.acceptance.quality,Quality::Undetermined);
    r=linearRequest();r.objective=ObjectiveMode::LogLegacyV1;out=RunJFMRuntime(r);EXPECT_EQ(out->fit.acceptance.validity,ErrorCode::Domain);EXPECT_EQ(out->fit.acceptance.quality,Quality::Undetermined);
}
TEST(JFMRuntimeFit, CoupledLightRecoveryAndPinnedRevision) {
    auto d=sst::physics::coupledDiodeDefinition();
    for(auto& p:d.parameters)p.free=p.name=="Iph"||p.name=="I01";
    auto revision=CompileJFMRuntime({"two-diode",1,d});
    auto data=std::make_shared<JFMRuntimeData>();Workspace w;w.prepare(*revision->compiled,0);
    std::vector<double> p;for(const auto& x:revision->compiled->parameters())p.push_back(x.value);
    for(int i=0;i<40;++i){data->inputs.push_back(-.2+i*.025);data->inputs.push_back(300);}
    data->measured.resize(40);data->sigma.assign(40,1e-4);
    ASSERT_TRUE(evaluate_batch(*revision->compiled,{data->inputs,40},p,{}, {data->measured,{}},w));
    JFMRuntimeFitRequest r;r.revision=revision;r.data=data;r.starts=p;r.starts[0]*=1.1;r.starts[6]*=.95;r.runId="coupled-run";
    const auto out=RunJFMRuntime(r);ASSERT_EQ(out->fit.acceptance.validity,ErrorCode::Ok);
    EXPECT_NEAR(out->fit.parameters[0],p[0],p[0]*1e-6);EXPECT_NEAR(out->fit.parameters[6],p[6],1e-9);
    EXPECT_EQ(out->fit.acceptance.solverStatus,SolverStatus::Stationary);
}
TEST(JFMRuntimeFit, CancelBetweenIterationsAndChunks) {
    auto r=linearRequest();std::stop_source stop;stop.request_stop();
    try {RunJFMRuntime(r,nullptr,stop.get_token());FAIL();}catch(const ModelError& e){EXPECT_EQ(e.code,ErrorCode::Cancelled);}
    int probes=0;JobContext context({},{},{},{},[&]{return ++probes>15;});r.samples=2000;
    try {RunJFMRuntime(r,&context);FAIL();}catch(const ModelError& e){EXPECT_EQ(e.code,ErrorCode::Cancelled);}EXPECT_GT(probes,15);
}
TEST(JFMRuntimeFit, CommandJobPinningStalePublicationAndCancellation) {
    auto jobs=CreateRef<JobSystem>(Ref<EventBus>{},1);CommandRegistry commands;
    ASSERT_TRUE(RegisterJFMRuntimeCommand(commands,jobs));ASSERT_TRUE(jobs->PauseAllJobs());
    auto s=std::make_shared<JFMRuntimeSubmission>();s->request=linearRequest();s->slot=std::make_shared<JFMRuntimeSlot>();s->request.generation=s->slot->Invalidate();
    std::weak_ptr<const CompiledModel> pinned=s->request.revision->compiled;
    CommandContext c;c.Set("jfm.runtime.submission",s);ASSERT_TRUE(commands.Execute(CommandID("jfm.runtime.fit"),c));
    s->request.revision.reset();EXPECT_FALSE(pinned.expired());s->slot->Invalidate();
    ASSERT_TRUE(jobs->ResumeAllJobs());waitJob(*jobs,s->job);EXPECT_FALSE(s->slot->Snapshot()); // Removing generation guard must fail.
    EXPECT_EQ(jobs->TryGetStatus(s->job),JobStatus::Completed);
    s->request=linearRequest();s->request.generation=s->slot->Invalidate();ASSERT_TRUE(commands.Execute(CommandID("jfm.runtime.fit"),c));waitJob(*jobs,s->job);
    ASSERT_TRUE(s->slot->Snapshot());EXPECT_EQ(s->slot->Snapshot()->fit.revision,7);
    const auto previous=s->slot->Snapshot();s->request.samples=30000;s->request.generation=s->slot->Invalidate();
    ASSERT_TRUE(commands.Execute(CommandID("jfm.runtime.fit"),c));ASSERT_TRUE(jobs->RequestCancel(s->job));waitJob(*jobs,s->job);
    EXPECT_EQ(jobs->TryGetStatus(s->job),JobStatus::Cancelled);EXPECT_EQ(s->slot->Snapshot(),previous);jobs->Shutdown();
}
TEST(JFMRuntimeFit, ProjectModelAndRunRoundtripAndOldSchema) {
    auto request=linearRequest();const auto fit=RunJFMRuntime(request)->fit;
    JFMProject p;p.id="runtime-project";p.runtimeModels.push_back(request.revision->model);p.runtimeRuns.push_back(fit);
    auto text=JFMProjectYamlSerializer::Serialize(p);ASSERT_TRUE(text);
    auto loaded=JFMProjectYamlSerializer::Deserialize(*text);ASSERT_TRUE(loaded)<<loaded.Error().technicalDetails;
    ASSERT_EQ(loaded->runtimeModels.size(),1);ASSERT_EQ(loaded->runtimeRuns.size(),1);
    EXPECT_EQ(loaded->runtimeRuns[0].revision,7);EXPECT_EQ(loaded->runtimeRuns[0].parameters,fit.parameters);
    EXPECT_EQ(loaded->runtimeRuns[0].objective,ObjectiveMode::SignedSigmaV1);EXPECT_EQ(loaded->runtimeRuns[0].acceptance.pValue,fit.acceptance.pValue);
    auto n=JFMProjectYamlSerializer::ToNode(p);n["runtime_runs"][0]["revision"]=8;EXPECT_FALSE(JFMProjectYamlSerializer::FromNode(n));
    n=JFMProjectYamlSerializer::ToNode(p);n["runtime_models"][0]["definition"]["math"]=999;
    auto unknown=JFMProjectYamlSerializer::FromNode(n);ASSERT_TRUE(unknown);EXPECT_EQ(unknown->runtimeModels[0].loadStatus,ErrorCode::UnsupportedSchema);
    EXPECT_FALSE(JFMProjectYamlSerializer::Serialize(*unknown));
    EXPECT_TRUE(JFMProjectYamlSerializer::Deserialize("schema_version: 6\nproject: {id: old}\n"));
}
TEST(JFMRuntimeFit, CorePoolMatchesSerialPopulationBitwise) {
    auto request=linearRequest();request.samples=96;
    const auto serial=RunJFMRuntime(request);
    auto jobs=CreateRef<JobSystem>(Ref<EventBus>{},4);CommandRegistry commands;ASSERT_TRUE(RegisterJFMRuntimeCommand(commands,jobs));
    auto s=std::make_shared<JFMRuntimeSubmission>();s->request=request;s->slot=std::make_shared<JFMRuntimeSlot>();s->request.generation=s->slot->Invalidate();
    CommandContext c;c.Set("jfm.runtime.submission",s);ASSERT_TRUE(commands.Execute(CommandID("jfm.runtime.fit"),c));waitJob(*jobs,s->job);
    auto parallel=s->slot->Snapshot();ASSERT_TRUE(parallel);ASSERT_EQ(parallel->monteCarlo.samples.size(),serial->monteCarlo.samples.size());
    for(std::size_t i=0;i<serial->monteCarlo.samples.size();++i) {
        EXPECT_EQ(parallel->monteCarlo.samples[i].parameters,serial->monteCarlo.samples[i].parameters);
        EXPECT_EQ(parallel->monteCarlo.samples[i].chiSquared,serial->monteCarlo.samples[i].chiSquared);
        EXPECT_EQ(parallel->sampleAcceptance[i].quality,serial->sampleAcceptance[i].quality);
    }
    jobs->Shutdown();
}
TEST(JFMRuntimeMC, R2TwentyThousandPerNoiseLevelIndependentOLSAndCalibratedAcceptance) {
    constexpr int n=20000;const auto started=std::chrono::steady_clock::now();
    for(double percent:{.5,1.,3.,5.}) {
        auto r=linearRequest();auto data=std::make_shared<JFMRuntimeData>(*r.data);const double sigma=2*percent*.01;
        data->sigma.assign(data->measured.size(),sigma);r.data=data;r.samples=n;r.seed=425;
        const auto out=RunJFMRuntime(r);ASSERT_EQ(out->monteCarlo.samples.size(),n);ASSERT_EQ(out->monteCarlo.uncertainty.size(),2);
        double xx=0;for(double x:data->inputs)xx+=x*x;
        int rejected=0,stationary=0,covered=0;std::vector<double>a[2],b[2];
        for(int s=0;s<n;++s) {
            double sy=0,sxy=0;for(std::size_t i=0;i<data->measured.size();++i) {
                const double x=data->inputs[i],y=out->fit.parameters[0]*x-out->fit.parameters[1]+sigma*lm::normal(r.seed,s,static_cast<int>(i));sy+=y;sxy+=x*y;
            }
            const double expected[]={sxy/xx,-sy/data->measured.size()};
            const auto& draw=out->monteCarlo.samples[s];
            for(int j=0;j<2;++j){a[j].push_back(draw.parameters[j]);b[j].push_back(expected[j]);}
            rejected+=out->sampleAcceptance[s].quality==Quality::Rejected;stationary+=draw.solverConverged;
            covered+=std::abs(draw.parameters[0]-2)<=1.959963984540054*sigma/std::sqrt(xx);
        }
        EXPECT_EQ(stationary,n);EXPECT_NEAR(double(rejected)/n,.01,5*std::sqrt(.01*.99/n));
        EXPECT_NEAR(double(covered)/n,.95,5*std::sqrt(.95*.05/n));
        for(int j=0;j<2;++j) {
            EXPECT_LT(ks(a[j],b[j]),1.63*std::sqrt(2./n));
            std::sort(a[j].begin(),a[j].end());std::sort(b[j].begin(),b[j].end());
            EXPECT_LE(std::abs(a[j][n/2]-b[j][n/2]),.1*out->monteCarlo.uncertainty[j].standardDeviation);
            EXPECT_EQ(out->monteCarlo.uncertainty[j].quality,JFMUncertaintyQuality::Ok);
        }
        std::cout<<"R2 N="<<n<<" noise_percent="<<percent<<" stationary="<<stationary<<" rejected="<<rejected<<" covered="<<covered<<'\n';
    }
    std::cout<<"R2 total_seconds="<<std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count()<<'\n';
}
TEST(JFMRuntimeMC, R2JfmBuiltinTwentyThousandPerNoiseLevel) {
    constexpr int n=20000;
    const auto started=std::chrono::steady_clock::now();
    auto d=sst::physics::jfmModelDefinition(sst::physics::JfmBuiltin::SDRsRshIph);
    for(auto& p:d.parameters) {
        p.free=p.name=="I0"||p.name=="Iph";
        if(p.name=="I0"){p.lower=1e-12;p.upper=1e-8;}
        if(p.name=="Iph"){p.lower=0;p.upper=.1;}
    }
    auto revision=CompileJFMRuntime({"jfm-r2",1,d});
    std::vector<double> truth;for(const auto& p:revision->compiled->parameters())truth.push_back(p.value);
    auto data=std::make_shared<JFMRuntimeData>();
    for(int i=0;i<25;++i){data->inputs.push_back(-.2+i*.04);data->inputs.push_back(300);}
    data->measured.resize(25);data->sigma.resize(25);Workspace w;w.prepare(*revision->compiled,0);
    ASSERT_TRUE(evaluate_batch(*revision->compiled,{data->inputs,25},truth,{}, {data->measured,{}},w));
    for(double percent:{.5,1.,3.,5.}) {
        for(std::size_t i=0;i<25;++i)data->sigma[i]=percent*.01*(.03+std::abs(data->measured[i]));
        JFMRuntimeFitRequest r;r.revision=revision;r.data=data;r.runId="r2-builtin";r.starts=truth;r.starts[0]*=1.1;r.starts.back()*=.95;r.samples=n;r.seed=425;
        auto out=RunJFMRuntime(r);ASSERT_EQ(out->monteCarlo.samples.size(),n);
        GpuParamLayout l;l.n_total=7;l.n_free=2;l.free_to_total[0]=0;l.free_to_total[1]=6;l.T=300;l.dof=23;l.objective=JfmObjective::SignedSigma;l.point_sigma=data->sigma.data();
        for(std::size_t j=0;j<revision->compiled->parameters().size();++j)l.fixed_values[std::uint32_t(revision->compiled->parameters()[j].id)]=truth[j];
        l.min_bounds[0]=1e-12;l.max_bounds[0]=1e-8;l.min_bounds[1]=0;l.max_bounds[1]=.1;
        double initial[]={r.starts[0],r.starts.back()},v[25],y[25];for(int i=0;i<25;++i)v[i]=data->inputs[i*2];
        std::vector<double>a[2],b[2];int stationary=0,referenceStationary=0;
        for(int s=0;s<n;++s) {
            for(int i=0;i<25;++i)y[i]=out->monteCarlo.idealCurrent[i]+data->sigma[i]*lm::normal(r.seed,s,i);
            const auto reference=lm::fit_variant(GpuModelType::SDRsRshIph,l,initial,v,y,25);
            ASSERT_TRUE(std::isfinite(reference.chi));
            const auto& draw=out->monteCarlo.samples[s];ASSERT_TRUE(draw.converged);
            stationary+=draw.solverConverged;referenceStationary+=reference.status==1;
            a[0].push_back(draw.parameters[0]);a[1].push_back(draw.parameters.back());b[0].push_back(reference.p[0]);b[1].push_back(reference.p[1]);
        }
        EXPECT_GE(stationary,int(.99*n));EXPECT_GE(referenceStationary,int(.99*n));
        for(int j=0;j<2;++j) {
            const double distance=ks(a[j],b[j]);EXPECT_LT(distance,1.63*std::sqrt(2./n));
            std::sort(a[j].begin(),a[j].end());std::sort(b[j].begin(),b[j].end());
            const auto& uncertainty=out->monteCarlo.uncertainty[j?truth.size()-1:0];
            EXPECT_LE(std::abs(a[j][n/2]-b[j][n/2]),.1*uncertainty.standardDeviation);
            std::cout<<"R2 JFM noise_percent="<<percent<<" column="<<j<<" KS="<<distance<<" delta_median="<<a[j][n/2]-b[j][n/2]<<" sd="<<uncertainty.standardDeviation<<'\n';
        }
        std::cout<<"R2 JFM N="<<n<<" stationary="<<stationary<<" reference_stationary="<<referenceStationary<<'\n';
    }
    std::cout<<"R2 JFM total_seconds="<<std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count()<<'\n';
}
