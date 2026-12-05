#pragma once
#include "TagsYaml.hpp"
#include "ImportMetadataPython.hpp"
#if DS_PYTHON_CAPI_AVAILABLE
#include <nanobind/stl/optional.h>
#include <nanobind/stl/vector.h>
namespace SST::Prototypes::PlotLab::PythonBinding {
namespace nb=nanobind;
inline nb::dict TagPython(const pl::ResolvedTag& tag) {
    constexpr const char* states[]={"resolved","missing","conflict","unknown_unit","suppressed","invalid_type"};
    auto result=nb::cast<nb::dict>(MetadataPython({tag.field})[0]);
    result["state"]=states[static_cast<unsigned>(tag.state)];result["owner_id"]=tag.owner;result["source_id"]=tag.source;result["inherited"]=tag.inherited;result["definition_id"]=tag.field.definition;result["manual"]=tag.field.manual;
    return result;
}
inline void TagResult(const DataResult& result) {if(result.error)throw std::invalid_argument("tag."+std::string(*result.error==WorksheetError::Conflict?"conflict: ":"validation: ")+result.message);}
inline void BindTags(nb::class_<Document>& session) {
    session.def_prop_ro("root_id",[](Document& d){return d.project->root();})
    .def("tag_resolve",[](Document& d,pl::Id id,const std::string& key,const std::string& role,const std::string& unit,std::optional<std::size_t> row){
        auto value=role.empty()?pl::resolveTag(*d.project,id,key,row):pl::resolveTagRole(*d.project,id,role,row);
        if(!unit.empty())value=pl::tagInUnit(std::move(value),unit);return TagPython(value);
    },nb::arg("id"),nb::arg("key")="",nb::arg("use_as")="",nb::arg("unit")="",nb::arg("row")=nb::none())
    .def("tag_names",[](Document& d,pl::Id id){return pl::tagNames(*d.project,id);})
    .def("tag_set",[](Document& d,pl::Id id,const std::string& key,nb::object value,const std::string& unit){
        auto f=pl::resolveTag(*d.project,id,key).field;f.name=key;if(!unit.empty())f.units=unit;
        f.manual=true;f.suppressed=value.is_none();f.value=value.is_none()?std::optional<pl::MetadataValue>{}:std::optional{MetadataPythonValue(value)};
        f.status=f.value?pl::MetadataStatus::Confirmed:pl::MetadataStatus::Missing;f.resolution="Manual Python edit";
        if(f.value)f.candidates.push_back({*f.value,"manual","project object "+std::to_string(id),pl::MetadataSource::Manual});
        pl::TagEdit edit;edit.target=id;edit.fields.push_back(std::move(f));TagResult(d.TagCommand(std::move(edit)));
    },nb::arg("id"),nb::arg("name"),nb::arg("value").none(),nb::arg("unit")="")
    .def("tag_define",[](Document& d,const std::string& name,const std::string& unit,const std::string& role,const std::string& ask,nb::list values){
        pl::TagDefinition definition;definition.name=name;definition.unit=unit;definition.useAs=role;definition.ask=ask;
        for(auto value:values)definition.values.push_back(MetadataPythonValue(value));
        pl::TagEdit edit;edit.target=d.project->root();edit.definitions.push_back(std::move(definition));TagResult(d.TagCommand(std::move(edit)));
        return pl::tagDefinition(*d.project,name)->id;
    },nb::arg("name"),nb::arg("unit")="",nb::arg("use_as")="",nb::arg("ask")="",nb::arg("values")=nb::list())
    .def("tag_legend",[](Document& d,pl::Id id,const std::string& pattern){pl::TagEdit edit;edit.target=id;edit.legendPattern=pattern;TagResult(d.TagCommand(std::move(edit)));})
    .def("tag_rename",[](Document& d,const std::string& from,const std::string& to){pl::TagEdit edit;edit.target=d.project->root();edit.rename={{from,to}};TagResult(d.TagCommand(std::move(edit)));})
    .def("tag_filter",[](Document& d,const std::string& key,const std::string& comparison,nb::object value,const std::string& unit){
        const auto expected=value.is_none()?std::optional<pl::MetadataValue>{}:std::optional{MetadataPythonValue(value)};
        if(comparison!="eq" && comparison!="gt" && comparison!="lt" && comparison!="missing" && comparison!="conflict")throw std::invalid_argument("tag.filter: unknown comparison");
        pl::TagFilter filter;filter.key=key;filter.unit=unit;filter.value=expected;
        filter.comparison=comparison=="gt"?pl::TagComparison::Greater:comparison=="lt"?pl::TagComparison::Less:comparison=="missing"?pl::TagComparison::Missing:comparison=="conflict"?pl::TagComparison::Conflict:pl::TagComparison::Equal;
        return pl::filterTags(*d.project,filter);
    },nb::arg("name"),nb::arg("comparison")="eq",nb::arg("value").none()=nb::none(),nb::arg("unit")="")
    .def("tags_preview_current",[](Document& d,pl::Id id){d.tagsPreview=std::make_shared<TagsPreview>(PreviewCurrentTags(*d.project,id));nb::list rows;for(const auto& row:d.tagsPreview->rows)rows.append(TagPython(row.after));return rows;})
    .def("tags_preview",[](Document& d,pl::Id id,const std::string& path){
        d.tagsPreview=std::make_shared<TagsPreview>(PreviewTagsYaml(*d.project,id,std::filesystem::u8path(path)));nb::list rows;
        for(const auto& row:d.tagsPreview->rows){nb::dict item;item["before"]=TagPython(row.before);item["after"]=TagPython(row.after);rows.append(item);}return rows;
    })
    .def("tags_apply",[](Document& d){if(!d.tagsPreview || d.tagsPreview->project!=d.project->id() || d.tagsPreview->revision!=d.project->revision())throw std::invalid_argument("tag.preview: preview missing or stale");TagResult(d.TagCommand(d.tagsPreview->edit));d.tagsPreview.reset();})
    .def("tags_save",[](Document& d,const std::string& path){if(!d.tagsPreview)throw std::invalid_argument("tag.preview: preview required");SaveTagsYaml(*d.tagsPreview,std::filesystem::u8path(path));});
}
}
#endif
