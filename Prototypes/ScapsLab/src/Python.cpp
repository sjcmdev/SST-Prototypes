#include "Workflow.hpp"
#include "Core/ScientificRuntime/Python/PythonApi.hpp"
#include "Core/PlotExport/PlotEditingPython.hpp"
#if DS_PYTHON_CAPI_AVAILABLE
#include <nanobind/nanobind.h>
#include <nanobind/stl/string.h>
namespace nb=nanobind;
NB_MODULE(sst_scapslab, m) {
    using namespace SST; using namespace SST::ScapsLab;
    SST::PlotEditingPython::Bind<Workflow>(m);
    nb::class_<Workflow>(m,"Session")
        .def("__init__",[](Workflow *self,const std::string &document) {
            auto parsed=Json::parse(document);if(parsed.is_null()) parsed=ReadProject(SCAPSLAB_PROJECT);
            new(self) Workflow(CreateRef<JobSystem>(nullptr,1)); if(parsed.is_object() && parsed.contains("devices")) self->SetWorkspace(UnpackResults(parsed));else self->Current().document=std::move(parsed);
        })
        .def("start",[](Workflow &s,const std::string &request) {
            try {return s.Dispatch(Json::parse(request)).dump();}
            catch(const std::exception &e) {return Json{{"ok",false},{"error",{{"code","invalid_request"},{"message",e.what()}}}}.dump();}
        })
        .def("axis_layer",[](Workflow& s,const std::string& key) {return s.PlotLayer(s.project.active_device+"/"+key);})
        .def("edit_axes",[](Workflow& s,sst::plotlab::Id layer,nb::dict request) {
            try {
                const auto edit=SST::PlotEditingPython::Decode(SST::PlotEditingPython::Request(request),*s.plotSettings,layer);
                const auto result=ExecutePlotEdit(*s.plotCommands,s.plotSettings,layer,edit,[&s] {s.projectDirty=true;s.RefreshDirty();});
                s.preferPlotUndo=true;
                return SST::PlotEditingPython::Response(result?Json{{"ok",true},{"error",nullptr}}:Json{{"ok",false},{"error",{{"code",result.Error().code},{"message",result.Error().technicalDetails}}}});
            } catch(const std::exception& e) {return SST::PlotEditingPython::Response(Json{{"ok",false},{"error",{{"code","plot.edit.invalid"},{"message",e.what()}}}});}
        })
        .def("poll",[](Workflow &s) {
            s.OnUpdate(0); Json j={{"running",s.Busy()},{"auto_recalculate_pending",(s.autoRecalculate && s.Current().needsRecalculate) || (s.autoRecalculateBand && s.Current().needsBand)},{"status",s.status},{"response",s.response}};
            j["batch_progress"]={{"completed",s.batchCompleted},{"total",s.batchTotal}};
            if(s.active) { const auto p=s.jobs->GetJob(s.active); if(p) j["progress"]={{"completed",p->completedWork},{"total",p->totalWork},{"stage",p->currentStage}}; }
            return j.dump();
        });
}
#endif
namespace SST::ScapsLab {
void RegisterPython() {
#if DS_PYTHON_CAPI_AVAILABLE
    static bool registered=false;
    if(registered) return;
    if(Py_IsInitialized() || PyImport_AppendInittab("sst_scapslab",PyInit_sst_scapslab)!=0) throw std::runtime_error("Register ScapsLab before Python startup");
    registered=true;
#endif
}
}

