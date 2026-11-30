#pragma once
#include "PlotEditing.hpp"
#include "Core/Undo/UndoStack.hpp"
#include "Core/Utils/Path.hpp"
#include "Core/ScientificRuntime/PlotExport/GraphExportUi.hpp"
#include <sst/ui/Plot/ExportOptionsJson.hpp>
#include <sst/plotlab/GraphSnapshot.hpp>
#include <sst/ui/Plot/AxisJson.hpp>
#include <sst/plotlab/edges/PlotDefaultsJson.hpp>
#include <nanobind/nanobind.h>
#include <nanobind/stl/string.h>
#include <nlohmann/json.hpp>
#include <algorithm>

namespace SST::PlotEditingPython {
using Json = nlohmann::json;
namespace plot = sst::ui::plot;
namespace pl = sst::plotlab;
namespace nb = nanobind;
// Called only at nanobind edges; GUI callers construct PlotEdit directly.
inline plot::PlotEdit Decode(const Json& request, const pl::Project& project, pl::Id layer) {
    plot::PlotEdit edit;
    const char* actions[]={"axis","legend","style","group_style","visibility","rename","move","remove","rescale","group_colors","kind","errors","group","transfer","independent_style","frame","layer_frame","select_layer","reorder_layer","layout_lock"};
    const auto action=request.at("action").get<std::string>();
    if(action=="page" || action=="layer" || action=="type" || action=="details_default") {
        const auto context=pl::describePlotDetails(project,layer);edit.kind=plot::PlotEditKind::Details;
        const auto target=request.value("target",action);
        if(target=="page") {
            auto page=context.page;const auto& value=request.at("page");
            page.widthMm=value.value("width_mm",page.widthMm);page.heightMm=value.value("height_mm",page.heightMm);page.background=value.value("background",page.background);
            edit.details.push_back({context.graph,context.page,page});
        } else if(target=="layer") {
            const auto& l=*std::find_if(context.layers.begin(),context.layers.end(),[&](const auto& l){return l.id==layer;});
            auto appearance=l.appearance;const auto& value=request.at("layer");
            appearance.background=value.value("background",appearance.background);appearance.equalAspect=value.value("equal_aspect",appearance.equalAspect);
            if(value.contains("frame_fraction")) appearance.frame=value.at("frame_fraction").is_null()?std::nullopt:std::optional(value.at("frame_fraction").get<std::array<float,4>>());
            edit.details.push_back({layer,l.appearance,appearance});
        } else if(target=="type" || target=="plot") {
            const auto id=request.at("plot_id").get<pl::Id>();bool found=false;
            for(const auto& l:context.layers) for(const auto& p:l.plots) if(p.id==id) {
                auto appearance=p.appearance;
                if(target=="type") appearance.kind=static_cast<plot::SeriesKind>(request.at("kind").get<int>());
                edit.details.push_back({id,p.appearance,appearance});found=true;
            }
            if(!found) throw std::invalid_argument("plot.target: plot is not in this graph");
        } else throw std::invalid_argument("plot.details.target: expected page/layer/plot");
        if(action=="details_default") edit.kind=plot::PlotEditKind::DetailsDefault;
        return edit;
    }
    const auto found=std::find(std::begin(actions),std::end(actions),action);
    if(found==std::end(actions) && action!="axis_default") throw std::invalid_argument("plot.edit.action: unknown action");
    edit.kind=action=="axis_default"?plot::PlotEditKind::AxisDefault:static_cast<plot::PlotEditKind>(found-std::begin(actions));
    if(request.contains("series_ids")) for(const auto& id:request.at("series_ids"))
        edit.series.push_back(id.is_string()?id.get<std::string>():std::to_string(id.get<pl::Id>()));
    const auto& spec=std::get<pl::Layer>(project.object(layer).data).spec;
    if(edit.kind==plot::PlotEditKind::Axis || edit.kind==plot::PlotEditKind::AxisDefault) {
        const char* names[]={"bottom","left","top","right"};
        const auto name=request.value("side",std::string{"bottom"});
        const auto side=std::find(std::begin(names),std::end(names),name);
        if(side==std::end(names)) throw std::invalid_argument("plot.edit.side: expected bottom/left/top/right");
        edit.side=static_cast<plot::AxisSide>(side-std::begin(names));
        if(!request.at("axis").is_null()) {
            const auto base=edit.side==plot::AxisSide::Bottom?spec.x:edit.side==plot::AxisSide::Left?spec.y:edit.side==plot::AxisSide::Top?spec.top.value_or(spec.x):spec.right.value_or(spec.y);
            edit.axisBefore=base;
            auto value=plot::EncodeAxis(base);value.merge_patch(request.at("axis"));edit.axis=plot::DecodeAxis(value);
        }
        const char* scopes[]={"axis","layer","window","project"};const auto scope=request.value("apply_to",std::string{"axis"});
        const auto selected=std::find(std::begin(scopes),std::end(scopes),scope);
        if(selected==std::end(scopes)) throw std::invalid_argument("plot.edit.scope: expected axis/layer/window/project");
        edit.scope=static_cast<plot::AxisApplyScope>(selected-std::begin(scopes));
        if(request.contains("axes")) for(const auto& target:request.at("axes")) {
            const auto value=target.at("side").get<std::string>();const auto index=std::find(std::begin(names),std::end(names),value);
            if(index==std::end(names)) throw std::invalid_argument("plot.edit.side: invalid selection");
            edit.axes.push_back({target.value("layer_id",layer),static_cast<plot::AxisSide>(index-std::begin(names))});
        }
    }
    edit.legend=spec.legend;
    if(edit.kind==plot::PlotEditKind::Legend) {
        const auto& value=request.at("legend");auto& legend=edit.legend;
        legend.visible=value.value("visible",legend.visible);legend.outside=value.value("outside",legend.outside);
        legend.interactive=value.value("interactive",legend.interactive);legend.frame=value.value("frame",legend.frame);
        legend.columns=value.value("columns",legend.columns);legend.fontSizePt=value.value("font_pt",legend.fontSizePt);
        if(value.contains("relative_position"))legend.relativePosition=value.at("relative_position").is_null()?std::nullopt:std::optional{value.at("relative_position").get<std::array<float,2>>()};
        legend.position=static_cast<plot::LegendPosition>(value.value("position",static_cast<int>(legend.position)));
    }
    if(edit.kind==plot::PlotEditKind::Style || edit.kind==plot::PlotEditKind::GroupStyle) {
        for(auto id:project.children(layer)) if(!edit.series.empty() && std::to_string(id)==plot::SeriesKey(edit.series.front())) edit.style=project.series(id).style;
        const auto& value=request.at("style");auto& style=edit.style;
        style.color=value.value("color",style.color);style.markerFill=value.value("fill",style.markerFill);style.markerOutline=value.value("outline",style.markerOutline);
        if(value.contains("marker")) style.markerAuto=false;
        style.marker=static_cast<plot::Marker>(value.value("marker",static_cast<int>(style.marker)));
        style.lineStyle=static_cast<plot::LineStyle>(value.value("line_style",static_cast<int>(style.lineStyle)));
        style.lineWidthPt=value.value("line_pt",style.lineWidthPt);style.markerSizePt=value.value("marker_pt",style.markerSizePt);
        style.maskedColor=value.value("masked_color",style.maskedColor);
        style.baseline=value.value("baseline_y_units",style.baseline);style.offsetX=value.value("offset_x_units",style.offsetX);style.offsetY=value.value("offset_y_units",style.offsetY);
        style.histogramBins=value.value("bins",style.histogramBins);style.density=value.value("density",style.density);style.fillAlpha=value.value("fill_alpha",style.fillAlpha);
    }
    if(edit.kind==plot::PlotEditKind::Frame || edit.kind==plot::PlotEditKind::LayerFrame)edit.frame=request.at("frame").get<std::array<float,4>>();
    if(request.contains("data_frame"))edit.preserveFrame=request.at("data_frame").get<std::array<float,4>>();
    edit.sourceLayer=request.value("source_layer_id",pl::Id{});
    if(edit.kind==plot::PlotEditKind::LayoutLock)edit.visible=request.at("locked").get<bool>();
    if(edit.kind!=plot::PlotEditKind::LayoutLock)edit.visible=request.value("visible",true);edit.text=request.value("text",std::string{});edit.offset=request.value("offset",0);
    edit.seriesKind=static_cast<plot::SeriesKind>(request.value("kind",0));edit.xError=request.value("x_error_column_id",pl::Id{});edit.yError=request.value("y_error_column_id",pl::Id{});edit.xErrorPlus=request.value("x_error_plus_column_id",pl::Id{});edit.yErrorPlus=request.value("y_error_plus_column_id",pl::Id{});edit.targetLayer=request.value("target_layer_id",pl::Id{});
    return edit;
}
inline Json Request(nb::dict request) {
    return Json::parse(nb::cast<std::string>(nb::module_::import_("json").attr("dumps")(request)));
}
inline nb::object Response(const Json& value) { return nb::module_::import_("json").attr("loads")(nb::str(value.dump().c_str())); }

template<class Host> struct Session {
    Ref<pl::Project> project;
    Ref<CommandRegistry> commands=CreateRef<CommandRegistry>();
    Ref<UndoStack> history=CreateRef<UndoStack>();
    explicit Session(const std::string& text) : project(CreateRef<pl::Project>(pl::Project::fromJson(text))) { commands->SetUndoStack(history); }
    nb::object Edit(pl::Id layer, nb::dict request) {
        try {
            const auto result=ExecutePlotEdit(*commands,project,layer,Decode(Request(request),*project,layer));
            if(!result) return Response({{"ok",false},{"error",{{"code",result.Error().code},{"message",result.Error().technicalDetails}}}});
            return Response({{"ok",true},{"revision",project->revision()},{"error",nullptr}});
        } catch(const std::exception& e) {return Response({{"ok",false},{"error",{{"code","plot.edit.invalid"},{"message",e.what()}}}});}
    }
    nb::object Export(std::optional<pl::Id> graph,const std::string& path,nb::dict settings,bool clipboard=false) {
        try {
            const auto options=plot::DecodeExportOptions(Request(settings));
            const auto destination=std::filesystem::u8path(path);
            if(!graph && !std::filesystem::is_directory(destination))throw std::invalid_argument("Choose an existing graph export folder");
            std::vector<pl::Id> graphs;
            if(graph)graphs.push_back(*graph);
            else for(const auto& [id,o]:project->objects())if(std::holds_alternative<pl::Graph>(o->data))graphs.push_back(id);
            std::vector<PlotExportRequest> requests;Json paths=Json::array();
            for(auto id:graphs) {
                auto source=EngineGraphExportSource(project,id);
                PlotExportRequest request;
                request.destination=graph?destination:destination/std::filesystem::u8path(source.name+"."+options.format);
                if(!clipboard && source.validateDestination)source.validateDestination(request.destination);
                request.snapshot=source.snapshot({options.widthMm,options.heightMm});
                request.format=options.format;request.dpi=options.dpi;request.options=options;
                paths.push_back(Path(request.destination).Utf8());requests.push_back(std::move(request));
            }
            auto jobs=CreateRef<JobSystem>(nullptr,1);
            const auto id=SubmitGraphExports(*commands,jobs,std::move(requests),clipboard);
            {nb::gil_scoped_release release;jobs->Shutdown();}
            const auto job=jobs->GetJob(id);
            if(!job || job->status!=JobStatus::Completed)throw std::runtime_error(job?job->errorMessage:"Export was not submitted");
            StoreGraphExportSettings(*project,options);
            return Response({{"ok",true},{"job_id",id},{"paths",paths},{"error",nullptr}});
        }catch(const std::exception& e){return Response({{"ok",false},{"error",{{"code","plot.export.invalid"},{"message",e.what()}}}});}
    }
};
template<class Host> void Bind(nb::module_& module) {
    using S=Session<Host>;
    nb::class_<S>(module,"PlotSession")
        .def(nb::init<const std::string&>(),nb::arg("project_json"))
        .def("edit",&S::Edit,nb::arg("layer_id"),nb::arg("request"),
            "Typed Core edits: page {width_mm,height_mm,background}; layer {background,equal_aspect,frame_fraction:[left,bottom,width,height]}; type {plot_id,kind}; details_default {target:page/layer/plot}. Returns ok and a stable error code.")
        .def("undo",[](S& s) {auto r=s.history->Undo();return bool(r);})
        .def("redo",[](S& s) {auto r=s.history->Redo();return bool(r);})
        .def("get_style",[](S& s,pl::Id target) {return Response(pl::edges::plotFormat(pl::getFormat(*s.project,target)));},nb::arg("target"))
        .def("set_style",[](S& s,pl::Id target,nb::dict style) {
            plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Format;edit.format=std::make_shared<const plot::PlotFormat>(pl::edges::plotFormat(Request(style)));edit.formatTargets={target};
            const auto& o=s.project->object(target);const auto layer=std::holds_alternative<pl::Plot>(o.data)?o.parent:std::holds_alternative<pl::Graph>(o.data)?s.project->children(target).at(0):target;
            auto r=ExecutePlotEdit(*s.commands,s.project,layer,edit);return Response({{"ok",bool(r)},{"error",r?Json(nullptr):Json{{"code",r.Error().code},{"message",r.Error().technicalDetails}}}});
        },nb::arg("target"),nb::arg("style"))
        .def("copy_format",[](S& s,pl::Id target) {auto f=pl::getFormat(*s.project,target);plot::SetFormatClipboard(f);return Response(pl::edges::plotFormat(f));},nb::arg("target"))
        .def("paste_format",[](S& s,nb::list targets,const std::string& scope) {
            const std::vector<std::string> names={"all","series","axes","legend","text"};const auto found=std::find(names.begin(),names.end(),scope);
            if(found==names.end())throw std::invalid_argument("plot.format.scope: expected all/series/axes/legend/text");
            plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Format;edit.format=plot::GetFormatClipboard();edit.formatScope=static_cast<plot::FormatScope>(found-names.begin());
            for(auto target:targets)edit.formatTargets.push_back(nb::cast<pl::Id>(target));
            if(edit.formatTargets.empty())throw std::invalid_argument("plot.format.target: empty targets");
            const auto& o=s.project->object(edit.formatTargets.front());const auto layer=std::holds_alternative<pl::Plot>(o.data)?o.parent:std::holds_alternative<pl::Graph>(o.data)?s.project->children(o.id).at(0):o.id;
            auto r=ExecutePlotEdit(*s.commands,s.project,layer,edit);return Response({{"ok",bool(r)},{"error",r?Json(nullptr):Json{{"code",r.Error().code},{"message",r.Error().technicalDetails}}}});
        },nb::arg("target"),nb::arg("scope")="all")
        .def("project_json",[](S& s) {return s.project->toJson();})
        .def("save",[](S& s,const std::string& path) {s.project->save(std::filesystem::u8path(path));})
        .def("export_graph",[](S& s,pl::Id graph,const std::string& path,nb::dict settings,bool clipboard) {
            return s.Export(graph,path,settings,clipboard);
        },nb::arg("graph_id"),nb::arg("destination"),nb::arg("settings"),nb::arg("clipboard")=false)
        .def("export_all",[](S& s,const std::string& directory,nb::dict settings){return s.Export(std::nullopt,directory,settings);},nb::arg("directory"),nb::arg("settings"))
        .def("snapshot",[](S& s,pl::Id graph,nb::list ranges) {
            if(nb::len(ranges)!=4) throw std::invalid_argument("Expected four axis limits");
            const auto layers=s.project->children(graph);
            if(layers.empty()) throw std::invalid_argument("Expected a plot layer");
            auto view=pl::resolveLayerView(*s.project,layers.front());
            view.viewport=plot::Bounds{nb::cast<double>(ranges[0]),nb::cast<double>(ranges[1]),nb::cast<double>(ranges[2]),nb::cast<double>(ranges[3])};
            return nb::module_::import_("json").attr("loads")(nb::str(pl::snapshotJson(*pl::snapshotGraph(*s.project,graph,view)).c_str()));
        },nb::arg("graph_id"),nb::arg("ranges"));
}
}
