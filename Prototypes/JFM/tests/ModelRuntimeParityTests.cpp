#include <gtest/gtest.h>
#include "sst/math/model_runtime.hpp"
#include "sst/physics/jfm_model.hpp"
#include "solver/lm_core.hpp"
#include "fixtures/model_runtime_benchmark.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <iostream>
#include <numeric>
#include <random>

namespace {
using namespace sst::math::model;
using sst::physics::JfmBuiltin;
std::vector<double> parameters(const CompiledModel& model,const double* full) {
    std::vector<double> result;for(const auto& p:model.parameters())result.push_back(full[static_cast<unsigned>(p.id)]);
    return result;
}
std::vector<ParameterId> columns(const CompiledModel& model) {
    std::vector<ParameterId> result;for(const auto& p:model.parameters())result.push_back(p.id);return result;
}
}
TEST(ModelRuntimeParity, AllBuiltinValuesAndFreeJacobians) {
    const std::array<double,23> voltages={-.8,-.1,-0.,0.,2e-10,std::nextafter(2e-10,1.),
        std::nextafter(2e-10,0.),.001,.02,.2,.5,.72,.8,.9,1.,1.2,20.,30.,50.,-30.,-50.,1000.,-1000.};
    std::size_t checked=0;double maxRelative=0;
    for(int model=0;model<10;++model) {
        const auto m=compile(sst::physics::jfmModelDefinition(JfmBuiltin(model)),sst::physics::jfmPrimitiveCatalog());
        auto cols=columns(m);Workspace ws;ws.prepare(m,cols.size());
        for(int variant=0;variant<9;++variant)for(double temperature:{180.,247.,300.,400.}) {
            double full[]={1e-10,1.5,2,1e6,2,2e5,.03};
            if(variant==1)full[2]=0;
            if(variant==2)full[2]=1e-16;
            if(variant==3)full[4]=1.5;
            if(variant==4)full[4]=.5;
            if(variant==5)full[0]=1e-250;
            if(variant==6)full[4]=3;
            if(variant==7)full[6]=0;
            if(variant==8)full[6]=-.03;
            auto p=parameters(m,full);
            for(double v:voltages) {
                SCOPED_TRACE(::testing::Message()<<model<<","<<variant<<","<<temperature<<","<<v);
                double expectedJac[7],actual[1],jac[7];const double input[]={v,temperature};
                const double expected=lm::current(GpuModelType(model),v,full,temperature,expectedJac,true);
                auto requested=cols;
                if(model>=8 && v<full[2]*full[0])std::erase(requested,ParameterId(4));
                auto result=evaluate_batch(m,{input,1},p,{true,true,requested},{actual,{jac,requested.size()}},ws);
                if(!std::isfinite(expected)) {EXPECT_FALSE(result);continue;}
                bool singular=false;
                for(auto id:requested)singular|=!std::isfinite(expectedJac[static_cast<unsigned>(id)]);
                if(singular) {EXPECT_EQ(result.code,ErrorCode::Singular);continue;}
                ASSERT_TRUE(result)<<static_cast<int>(result.code);
                EXPECT_EQ(std::bit_cast<std::uint64_t>(expected),std::bit_cast<std::uint64_t>(actual[0]));
                if(expected!=0)maxRelative=std::max(maxRelative,std::abs((expected-actual[0])/expected));
                for(std::size_t k=0;k<requested.size();++k) {
                    // Forward chain accumulation may normalize signed zero.
                    EXPECT_EQ(jac[k],expectedJac[static_cast<unsigned>(requested[k])]);
                }
                ++checked;
            }
        }
    }
    std::cout<<"MODELRT_BUILTIN checked="<<checked<<" max_value_relative="<<maxRelative<<'\n';
}
TEST(ModelRuntimeParity, ValueJacobianNanosecondsPerPoint) {
    // Warm resident kernels, one thread, randomized interleaving, 11 repetitions.
    // This is a microbenchmark, not a fit-throughput or cross-machine claim.
    std::mt19937 order(20261206);double checksum=0;
#ifdef _MSC_FULL_VER
    std::cout<<"MODELRT_ENV msvc="<<_MSC_FULL_VER<<" threads=1 order_seed=20261206\n";
#endif
    for(const auto& test:model_runtime_benchmark::cases) {
        const int code=test.model;
        const auto m=compile(sst::physics::jfmModelDefinition(JfmBuiltin(code)),sst::physics::jfmPrimitiveCatalog());
        auto p=parameters(m,test.p);auto cols=columns(m);
        const int count=test.count;constexpr int repeats=1000;
        std::vector<double> input,values(count),jac(count*cols.size());
        for(int k=0;k<count;++k){input.push_back(test.v[k]);input.push_back(test.t);}
        Workspace ws;ws.prepare(m,cols.size());
        auto run=[&](bool vm) {
            const auto begin=std::chrono::steady_clock::now();
            for(int repeat=0;repeat<repeats;++repeat) {
                if(vm) {
                    const auto status=evaluate_batch(m,{input,static_cast<std::size_t>(count)},p,{true,true,cols},{values,jac},ws);
                    if(!status)throw std::runtime_error("benchmark domain");
                } else for(int i=0;i<count;++i) {
                    double j[7];values[i]=lm::current(GpuModelType(code),input[i*2],test.p,test.t,j,true);
                    for(std::size_t k=0;k<cols.size();++k)jac[i*cols.size()+k]=j[static_cast<unsigned>(cols[k])];
                }
                // Consume each batch, including the Jacobian; no IO in timing.
                checksum+=values[repeat%count]+jac[(repeat%count)*cols.size()];
                std::atomic_signal_fence(std::memory_order_seq_cst);
            }
            return std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-begin).count()/(count*repeats);
        };
        run(false);run(true);std::vector<double> samples[2];
        for(int repetition=0;repetition<11;++repetition) {
            std::array<int,2> sequence={0,1};std::shuffle(sequence.begin(),sequence.end(),order);
            for(int path:sequence)samples[path].push_back(run(path!=0));
        }
        for(int path=0;path<2;++path) {
            auto& s=samples[path];
            for(std::size_t k=0;k<s.size();++k)std::cout<<"MODELRT_SAMPLE model="<<code<<" path="<<(path?"vm":"builtin")
                <<" repetition="<<k<<" ns="<<s[k]<<'\n';
            std::sort(s.begin(),s.end());
            std::cout<<"MODELRT_BENCH model="<<code<<" path="<<(path?"vm":"builtin")
                <<" points="<<count<<" repetitions=11 median_ns="<<s[5]<<" iqr_ns="<<s[8]-s[2]<<" p95_ns="<<s[10]<<'\n';
            if(path)std::cout<<"MODELRT_M2 model="<<code<<" historical_vm_ns="<<test.m2_ns<<" ratio="<<s[5]/test.m2_ns<<'\n';
        }
    }
    EXPECT_TRUE(std::isfinite(checksum));std::cout<<"MODELRT_BENCH checksum="<<checksum<<'\n';
}
