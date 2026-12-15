#ifdef SST_JSONMEAS_BENCH
#include "Core/Testing/jsonmeas/PythonBench.hpp"
#include "IO/JFMPythonBindings.hpp"
#include "IO/JFMFitJobs.hpp"
#include "Analysis/JFMFitEngine.hpp"
#include "IO/JFMProjectBundleSerializer.hpp"
#include "Core/Commands/CommandRegistry.hpp"
#include "Core/JobSystem/JobSystem.hpp"
#include <nanobind/nanobind.h>
#include <nanobind/stl/string.h>
#include <nanobind/ndarray.h>
#include <chrono>
namespace nb=nanobind;
namespace { SST::Prototypes::JFM::JFMMonteCarloResult replay; nlohmann::json lastResult; }
NB_MODULE(jsonmeas_native,m) {
    m.def("project_stages",[](const std::string& directory) {
        using namespace SST::Prototypes::JFM;
        using Clock=std::chrono::steady_clock;
        JFMCharacteristicRecord record; record.info.id=1; record.info.name="jsonfit1";record.info.temperatureK=300;
        auto data=SST::CreateRef<JFMCharacteristicData>();
        for(int i=0;i<256;++i){double v=.05+.55*i/255;data->voltage.push_back(v);data->current.push_back(EvaluateJFMCurrent("SD-0",v,300,{{"I0",1e-10},{"A",1.3}}));}
        record.data=data;record.info.prefit=JFMPrefitState{};auto& pre=*record.info.prefit;
        pre.modelId="SD-0";pre.status="completed";pre.fitRange={0,256,.05,.6,"manual"};pre.parameters={{"I0",{1.1e-10}},{"A",{1.35}}};
        JFMFitMonteCarloSettings settings;settings.preferGpu=false;settings.saveSamples=false;
        auto fit=RunJFMSimplexFit(record,settings);if(!fit)throw std::runtime_error(fit.Error().technicalDetails);
        record.info.fit=fit->state;JFMProjectBundleSnapshot snapshot;snapshot.project.id="jsonfit1-fixed";snapshot.project.name="fit results";
        snapshot.project.characteristics={record.info};snapshot.characteristics={record};
        const auto root=SST::Path::FromResolved(std::filesystem::u8path(directory));
        auto a=Clock::now();auto saved=JFMProjectBundleSerializer::Save(root,snapshot);auto b=Clock::now();
        if(!saved)throw std::runtime_error(saved.Error().technicalDetails);
        auto loaded=JFMProjectBundleSerializer::Load(root);auto c=Clock::now();
        if(!loaded)throw std::runtime_error(loaded.Error().technicalDetails);
        if(loaded->snapshot.characteristics.at(0).info.fit->chiSquared!=fit->state.chiSquared)throw std::runtime_error("Fit persistence differs");
        auto ms=[](auto x,auto y){return std::chrono::duration<double,std::milli>(y-x).count();};
        return nb::make_tuple(ms(a,b),ms(b,c));
    });
    m.def("reencode",[]{return lastResult.dump();});
    m.def("parse",[](const std::string& s){return nlohmann::json::parse(s).size();});
    m.def("noisy_setup",[](const std::string& text) {
        auto j=nlohmann::json::parse(text);replay={};
        replay.voltage=j.at("voltage_V").get<std::vector<double>>();
        replay.idealCurrent=j.at("ideal_current_A").get<std::vector<double>>();
        replay.noiseAmplitude=j.at("sigma_current_A").get<std::vector<double>>();
        replay.noiseSeed=42;replay.samples.resize(j.at("samples").size());
    });
    m.def("noisy_stages",[] {
        using Clock=std::chrono::steady_clock;
        auto a=Clock::now();nlohmann::json j=nlohmann::json::array();
        for(std::size_t sample=0;sample<replay.samples.size();++sample)
            for(double value:SST::Prototypes::JFM::JFMMonteCarloNoisyCurve(replay,sample))j.push_back(value);
        auto b=Clock::now();auto output=j.dump();auto c=Clock::now();
        auto ms=[](auto x,auto y){return std::chrono::duration<double,std::milli>(y-x).count();};
        return nb::make_tuple(output,ms(a,b),ms(b,c));
    });
    m.def("noisy_array",[] {
        auto values=std::make_unique<std::vector<double>>();values->reserve(replay.samples.size()*replay.voltage.size());
        for(std::size_t sample=0;sample<replay.samples.size();++sample) {
            auto curve=SST::Prototypes::JFM::JFMMonteCarloNoisyCurve(replay,sample);
            values->insert(values->end(),curve.begin(),curve.end());
        }
        auto* data=values.release();auto owner=nb::capsule(data,[](void* p) noexcept {delete static_cast<std::vector<double>*>(p);});
        return nb::cast(nb::ndarray<nb::numpy,const double>(data->data(),{data->size()},owner));
    });
    m.def("fit_stages",[](const std::string& text) {
        using Clock=std::chrono::steady_clock;
        auto a=Clock::now();auto input=nlohmann::json::parse(text);auto b=Clock::now();
        auto result=SST::Prototypes::JFM::RunJFMFitRequest(input);auto c=Clock::now();
        auto output=result.dump();auto d=Clock::now();lastResult=std::move(result);
        auto ms=[](auto x,auto y){return std::chrono::duration<double,std::milli>(y-x).count();};
        return nb::make_tuple(output,ms(a,b),ms(b,c),ms(c,d));
    });
}
TEST(JsonBoundaryBench, DISABLED_JFM) {
    ASSERT_TRUE(SST::Prototypes::JFM::RegisterJFMPythonBindings());
    ASSERT_EQ(PyImport_AppendInittab("jsonmeas_native",PyInit_jsonmeas_native),0);
    SST::PythonInterpreter python; ASSERT_TRUE(python.Start());
    auto commands=SST::CreateRef<SST::CommandRegistry>();
    auto jobs=SST::CreateRef<SST::JobSystem>(SST::Ref<SST::EventBus>{},6);
    SST::Prototypes::JFM::ConfigureJFMFitServices(commands,jobs);
    RunJsonmeasPython();
}
#endif
