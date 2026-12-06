#ifdef SST_JSONMEAS_BENCH
#include "Core/Testing/jsonmeas/PythonBench.hpp"
#include "PlotLabDocument.hpp"
#include "Core/IO/Hdf5/Hdf5Session.hpp"
#include <nanobind/nanobind.h>
#include <nanobind/stl/string.h>
#include <nanobind/ndarray.h>
#include <sst/plotlab/Engine.hpp>
#include <nlohmann/json.hpp>
void RegisterSharedJsonmeas();
void BindSharedJsonmeas(nanobind::module_&);
std::unique_ptr<sst::plotlab::Project> MakeJsonmeasProject(std::size_t);
namespace nb=nanobind;
NB_MODULE(jsonmeas_native,m) {
    using SST::Prototypes::PlotLab::Document;
    BindSharedJsonmeas(m);
    m.def("fill",[](Document& doc,std::size_t n) {
        doc.project=SST::Ref<sst::plotlab::Project>(MakeJsonmeasProject(n));
        for(const auto& [id,o]:doc.project->objects()) if(std::holds_alternative<sst::plotlab::Column>(o->data))return id;
        throw std::runtime_error("Missing benchmark column");
    });
    m.def("project_json",[](Document& d){return d.project->toJson();});
    m.def("project_parse",[](const std::string& text){auto p=sst::plotlab::Project::fromJson(text);return p.objects().size();});
    m.def("json_redump",[](const std::string& text){return nlohmann::json::parse(text).dump();});
    m.def("save",[](Document& d,const std::string& path){d.project->save(path);});
    m.def("load",[](const std::string& path){auto p=sst::plotlab::Project::load(path);
        for(const auto& [id,o]:p.objects())if(const auto* c=std::get_if<sst::plotlab::Column>(&o->data)) {
            const auto& values=std::get<std::vector<double>>(c->values());
            auto owner=nb::capsule(new std::shared_ptr<const sst::plotlab::Object>(o),[](void* v) noexcept {delete static_cast<std::shared_ptr<const sst::plotlab::Object>*>(v);});
            return nb::cast(nb::ndarray<nb::numpy,const double>(values.data(),{values.size()},owner));
        }throw std::runtime_error("Missing loaded column");});
}
TEST(JsonBoundaryBench, DISABLED_PlotLab) {
    RegisterSharedJsonmeas();
    ASSERT_EQ(PyImport_AppendInittab("jsonmeas_native",PyInit_jsonmeas_native),0);
    SST::RegisterHdf5PythonModule();
    SST::PythonInterpreter python; ASSERT_TRUE(python.Start());
    SST::Prototypes::PlotLab::InstallWorksheetPython();
    RunJsonmeasPython();
}
#endif
