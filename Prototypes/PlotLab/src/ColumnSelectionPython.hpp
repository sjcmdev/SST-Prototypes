#pragma once
#include "PlotLabDocument.hpp"
#include "Core/ScientificRuntime/Python/PythonBridgeBuildConfig.hpp"
#if DS_PYTHON_CAPI_AVAILABLE
#include <nanobind/nanobind.h>
#include <nanobind/stl/vector.h>
#include <nanobind/stl/shared_ptr.h>
namespace SST::Prototypes::PlotLab::PythonBinding {
inline void BindColumnSelectionPython(nanobind::module_& module,nanobind::class_<Document>& cls) {
    namespace nb=nanobind;
    nb::enum_<pl::Role>(module,"ColumnRole")
        .value("None_",pl::Role::None).value("X",pl::Role::X).value("Y",pl::Role::Y).value("Z",pl::Role::Z)
        .value("XError",pl::Role::XError).value("YError",pl::Role::YError).value("Label",pl::Role::Label).value("Disregard",pl::Role::Disregard);
    nb::class_<pl::ColumnClipboard>(module,"ColumnClipboard").def_prop_ro("size",&pl::ColumnClipboard::size);
    nb::class_<pl::ColumnPasteFields>(module,"ColumnPasteFields")
        .def(nb::init<>()).def_rw("formula",&pl::ColumnPasteFields::formula).def_rw("comments",&pl::ColumnPasteFields::comments)
        .def_rw("units",&pl::ColumnPasteFields::units).def_rw("long_name",&pl::ColumnPasteFields::longName)
        .def_rw("set_as",&pl::ColumnPasteFields::role).def_rw("display_format",&pl::ColumnPasteFields::display)
        .def_rw("values",&pl::ColumnPasteFields::values);
    cls.def("copy_columns",[](Document& d,const std::vector<pl::Id>& ids){d.columnClipboard=d.project->copyColumns(ids);return d.columnClipboard;})
        .def("paste_special",[](Document& d,std::shared_ptr<const pl::ColumnClipboard> clipboard,const std::vector<pl::Id>& ids,pl::ColumnPasteFields fields,bool keep){
            d.WorksheetCommand(pl::PasteSpecial{std::move(clipboard),ids,fields,keep});
        },nb::arg("clipboard"),nb::arg("columns"),nb::arg("fields"),nb::arg("keep_source_links")=false);
    cls.def_prop_ro("selected_columns",[](Document& d){return d.project->selectedColumns();})
        .def("select_columns",[](Document& d,const std::vector<pl::Id>& ids,bool add){d.project->selectColumns(ids,add);},nb::arg("columns"),nb::arg("add")=false)
        .def("set_column_roles",[](Document& d,const std::vector<pl::Id>& ids,pl::Role role){d.WorksheetCommand(pl::SetColumnRoles{ids,role});})
        .def("fit_column_widths",[](Document& d,const std::vector<pl::Id>& ids){
            // Headless: no font here, so text is estimated at 7 px per character; the GUI measures with the real font.
            const auto estimate=[](const std::string& text){return 7.0*static_cast<double>(text.size());};
            pl::ColumnWidths edit;
            for(auto id:ids){edit.columns.push_back(id);edit.widthsPx.push_back(pl::fitColumnWidth(*d.project,id,estimate,16.0));}
            if(!edit.columns.empty())d.WorksheetCommand(edit);
        })
;

}
}
#endif
