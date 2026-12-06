#pragma once
#include "PlotLabDocument.hpp"
#include "Core/ScientificRuntime/Python/PythonBridgeBuildConfig.hpp"
#if DS_PYTHON_CAPI_AVAILABLE
#include <nanobind/nanobind.h>
#include <nanobind/stl/vector.h>
namespace SST::Prototypes::PlotLab::PythonBinding {
inline void BindColumnSelectionPython(nanobind::module_& module,nanobind::class_<Document>& cls) {
    namespace nb=nanobind;
    nb::enum_<pl::Role>(module,"ColumnRole")
        .value("None_",pl::Role::None).value("X",pl::Role::X).value("Y",pl::Role::Y).value("Z",pl::Role::Z)
        .value("XError",pl::Role::XError).value("YError",pl::Role::YError).value("Label",pl::Role::Label).value("Disregard",pl::Role::Disregard);
    cls.def_prop_ro("selected_columns",[](Document& d){return d.project->selectedColumns();})
        .def("select_columns",[](Document& d,const std::vector<pl::Id>& ids,bool add){d.project->selectColumns(ids,add);},nb::arg("columns"),nb::arg("add")=false)
        .def("set_column_roles",[](Document& d,const std::vector<pl::Id>& ids,pl::Role role){d.WorksheetCommand(pl::SetColumnRoles{ids,role});})
;

}
}
#endif
