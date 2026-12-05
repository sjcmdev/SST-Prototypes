#ifdef SST_JSONMEAS_BENCH
#include "Core/Testing/jsonmeas/PythonBench.hpp"
#include "Workflow.hpp"
// Same translation unit exposes the existing private bridge helpers to this opt-in benchmark.
#include "../src/Workflow.cpp"
#include <nanobind/nanobind.h>
#include <nanobind/stl/string.h>
#include <scaps_core/device_project_yaml.hpp>
#include <thread>
namespace nb=nanobind;
namespace { SST::ScapsLab::Json benchDocument; std::unique_ptr<SST::ScapsLab::Workflow> benchWorkflow; }
NB_MODULE(jsonmeas_native,m) {
    using namespace SST;
    using namespace SST::ScapsLab;
    m.def("fixture",[]{return ReadProject(SCAPSLAB_PROJECT).dump();});
    m.def("setup",[](const std::string& s){benchDocument=Json::parse(s);benchWorkflow=std::make_unique<Workflow>(CreateRef<JobSystem>(nullptr,1));});
    m.def("model",[]{auto p=Model(benchDocument);return nb::make_tuple(p.layers.size(),p.temperature_K);});
    m.def("bridge_stages",[] {
        using Clock=std::chrono::steady_clock;
        auto a=Clock::now();auto text=Text(benchDocument);auto b=Clock::now();
        Temporary t;SaveText(t.path,text);auto c=Clock::now();
        auto p=scaps_core::load_device_project_yaml(t.path);auto d=Clock::now();
        auto ms=[](auto x,auto y){return std::chrono::duration<double,std::milli>(y-x).count();};
        return nb::make_tuple(p.layers.size(),p.temperature_K,text.size(),ms(a,b),ms(b,c),ms(c,d));
    });
    m.def("operation",[](const std::string& op) {
        auto& w=*benchWorkflow;w.Current().document=benchDocument;
        Json r={{"operation",op}};if(op=="edit")r["patch"]={{"temperature_K",301.0}};
        auto started=w.Dispatch(r);if(!started.at("ok").get<bool>())return started.dump();
        while(w.Busy()){w.OnUpdate(0);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        return w.response.dump();
    });
}
TEST(JsonBoundaryBench, DISABLED_ScapsLab) {
    ASSERT_EQ(PyImport_AppendInittab("jsonmeas_native",PyInit_jsonmeas_native),0);
    SST::PythonInterpreter python;ASSERT_TRUE(python.Start());RunJsonmeasPython();
}
#endif
