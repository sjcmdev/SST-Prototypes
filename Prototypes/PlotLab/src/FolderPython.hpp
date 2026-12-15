#pragma once
#include "PlotLabDocument.hpp"
#if DS_PYTHON_CAPI_AVAILABLE
#include <nanobind/nanobind.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/variant.h>
#include <nanobind/stl/vector.h>
namespace SST::Prototypes::PlotLab::PythonBinding {
inline void BindFolders(nanobind::module_& module,nanobind::class_<Document>& session) {
    namespace nb=nanobind;using namespace nb::literals;
    nb::enum_<pl::TagComparison>(module,"TagComparison")
        .value("Equal",pl::TagComparison::Equal).value("Greater",pl::TagComparison::Greater).value("Less",pl::TagComparison::Less)
        .value("Missing",pl::TagComparison::Missing).value("Conflict",pl::TagComparison::Conflict);
    nb::class_<pl::TagFilter>(module,"TagFilter").def(nb::init<>())
        .def_rw("key",&pl::TagFilter::key).def_rw("unit",&pl::TagFilter::unit)
        .def_rw("comparison",&pl::TagFilter::comparison).def_rw("value",&pl::TagFilter::value);
    nb::class_<pl::SavedTagView>(module,"SavedTagView").def(nb::init<>())
        .def_rw("id",&pl::SavedTagView::id).def_rw("folder_id",&pl::SavedTagView::folder)
        .def_rw("name",&pl::SavedTagView::name).def_rw("filter",&pl::SavedTagView::filter);
    nb::enum_<pl::FolderItemKind>(module,"FolderItemKind")
        .value("Folder",pl::FolderItemKind::Folder).value("Workbook",pl::FolderItemKind::Workbook)
        .value("Graph",pl::FolderItemKind::Graph).value("Script",pl::FolderItemKind::Script).value("Note",pl::FolderItemKind::Note);
    nb::class_<pl::FolderItem>(module,"FolderItem")
        .def_ro("id",&pl::FolderItem::id).def_ro("folder_id",&pl::FolderItem::folder)
        .def_ro("name",&pl::FolderItem::name).def_ro("kind",&pl::FolderItem::kind);
    session.def("folder_contents",[](Document& d,pl::Id folder,pl::Id view){return pl::folderContents(*d.project,folder?folder:d.project->root(),view);},"folder_id"_a=0,"view_id"_a=0)
        .def("folder_create",[](Document& d,pl::Id folder,std::string name){return d.Create(folder?folder:d.project->root(),0,std::move(name));},"folder_id"_a=0,"name"_a="Folder")
        .def("object_rename",&Document::Rename,"id"_a,"name"_a)
        .def("objects_move",&Document::MoveObjects,"ids"_a,"folder_id"_a)
        .def("objects_duplicate",&Document::DuplicateObjects,"ids"_a,"folder_id"_a=0)
        .def("objects_delete",&Document::DeleteObjects,"ids"_a)
        .def("saved_tag_views",[](Document& d){return pl::savedTagViews(*d.project);})
        .def("save_tag_view",&Document::SaveTagView,"view"_a)
        .def("remove_tag_view",&Document::RemoveTagView,"view_id"_a)
        .def("enter_subproject",&Document::EnterSubproject,"folder_id"_a=0)
        .def_prop_ro("entered_folder",[](Document& d){return pl::enteredFolder(*d.project);})
        .def("subproject_windows",[](Document& d){std::vector<pl::Id> ids;for(const auto& [id,o]:d.project->objects())if((o->data.index()==2 || o->data.index()==4 || o->data.index()==8) && pl::windowInSubproject(*d.project,id))ids.push_back(id);return ids;})
        .def("note_create",[](Document& d,pl::Id folder,std::string name){return d.Create(folder?folder:d.project->root(),8,std::move(name));},"folder_id"_a=0,"name"_a="Note")
        .def("note_text",[](Document& d,pl::Id id){return std::get<pl::Note>(d.project->object(id).data).text;},"id"_a)
        .def("note_set_text",[](Document& d,pl::Id id,std::string text){d.SetNote(id,std::move(text));},"id"_a,"text"_a);
}
}
#endif
