#ifdef SST_JSONMEAS_BENCH
#include "Core/Testing/jsonmeas/PythonBench.hpp"
#ifndef SST_JSONMEAS_CAP_LEAF
#include "IO/PrototypePythonBindings.hpp"
#include "TestProject.hpp"
#endif
#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/vector.h>
#include <nanobind/stl/string.h>
#include <sst/math/linear_fit.hpp>
#include <nlohmann/json.hpp>
namespace nb=nanobind;
using Array=nb::ndarray<nb::numpy,const double,nb::ndim<1>,nb::c_contig>;
#ifdef SST_JSONMEAS_CAP_LEAF
#include "CapLabCvBinding.generated.hpp"
#endif
NB_MODULE(jsonmeas_native, m) {
#ifndef SST_JSONMEAS_CAP_LEAF
    using namespace SST::Prototypes::CapLab;
    m.def("project_fixture",[](std::size_t n) {
        auto preview=FixturePreview();std::vector<double> f(n),c(n),r(n);std::vector<std::size_t> rows(n);
        for(std::size_t i=0;i<n;++i){f[i]=100+double(i);c[i]=1e-9+1e-12*std::sin(i*.001);r[i]=1e5+double(i);rows[i]=i+1;}
        preview["columns"]={f,c,r};preview["source_rows"]=rows;
        Project p;ImportChange change(p,preview,100,CFTemplate{});return Serialize(p);
    });
    m.def("project_roundtrip",[](const std::string& s){return Serialize(Parse(s));});
#endif
    m.def("cv_array", [](Array x, Array y) {
        auto f=sst::math::weightedLinearFit({x.data(),x.size()},{y.data(),y.size()},{},false);
        if(f.status==sst::math::LinearFitStatus::InvalidInput || f.status==sst::math::LinearFitStatus::RankDeficient)throw std::runtime_error("Invalid/rank deficient CV fit (constant V).");
        return nb::make_tuple(f.slope,f.intercept,nb::make_tuple(f.covariance[0],f.covariance[1],f.covariance[2],f.covariance[3]),f.degreesOfFreedom,f.chiSquared);
    });
    m.def("cv_vector", [](const std::vector<double>& x,const std::vector<double>& y) {
        auto f=sst::math::weightedLinearFit(x,y,{},false);
        if(f.status==sst::math::LinearFitStatus::InvalidInput || f.status==sst::math::LinearFitStatus::RankDeficient)throw std::runtime_error("Invalid/rank deficient CV fit (constant V).");
        return nb::make_tuple(f.slope,f.intercept,nb::make_tuple(f.covariance[0],f.covariance[1],f.covariance[2],f.covariance[3]),f.degreesOfFreedom,f.chiSquared);
    });
}
TEST(JsonBoundaryBench, DISABLED_CapLab) {
#ifdef SST_JSONMEAS_CAP_LEAF
    ASSERT_EQ(PyImport_AppendInittab("sst_caplab",PyInit_sst_caplab),0);
#else
    SST::Prototypes::CapLab::RegisterPrototypePythonModule();
#endif
    ASSERT_EQ(PyImport_AppendInittab("jsonmeas_native",PyInit_jsonmeas_native),0);
    SST::PythonInterpreter python; ASSERT_TRUE(python.Start());
    RunJsonmeasPython();
}
#endif
