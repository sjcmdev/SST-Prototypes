#include "PlotPythonHistory.hpp"
#include "Core/ScientificRuntime/Python/PythonSource.hpp"
#include "WorksheetPython.hpp"
#include <sst/plotlab/PlotEditing.hpp>
#include <sst/ui/Plot/AxisJson.hpp>
#include <sst/plotlab/edges/PlotDefaultsJson.hpp>
#include <sst/plotlab/edges/GroupRulesJson.hpp>
#include <nlohmann/json.hpp>

namespace SST::Prototypes::PlotLab {
namespace {
using Json=nlohmann::json;
using SST::PythonSource::Literal;
std::string Object(pl::Id id) {return "project.by_id("+std::to_string(id)+")";}
Json Style(const plot::SeriesStyle& style) {plot::PlotFormat f;f.series={style};return pl::edges::plotFormat(f);}
}
std::string PlotHistory(const pl::Project& project,pl::Id layer,const plot::PlotEdit& edit) {
    using K=plot::PlotEditKind;
    const auto index=static_cast<std::size_t>(edit.kind);
    if(index>=PlotPythonOperations.size() || *PlotPythonOperations[index].uiOnly)return {};
    const auto target=Object(layer);
    const char* sides[]={"x","y","top","right"};
    const char* rawSides[]={"bottom","left","top","right"};
    const char* scales[]={"linear","log10","ln","log2","reciprocal","offset_reciprocal","probability","logit","formula"};
    const char* lines[]={"solid","dashed","dotted","dash_dot"};
    const char* markers[]={"none","circle","square","diamond","cross","plus","asterisk","up","down","left","right"};
    const char* connects[]={"straight","step_horizontal","step_vertical","step_horizontal_center","step_vertical_center"};
    Json request={{"action",PlotPythonOperations[index].operation}};
    if(!edit.series.empty())request["series_ids"]=edit.series;
    const auto curve=[&](const std::string& id){return Object(std::stoull(plot::SeriesKey(id)));};
    if(edit.kind==K::Axis && edit.axis) {
        const auto& spec=std::get<pl::Layer>(project.object(layer).data).spec;
        const auto old=edit.side==plot::AxisSide::Bottom?spec.x:edit.side==plot::AxisSide::Left?spec.y:edit.side==plot::AxisSide::Top?spec.top.value_or(spec.x):spec.right.value_or(spec.y);
        const auto& a=*edit.axis;auto basic=old;
        basic.unit=a.unit;basic.scale=a.scale;basic.range=a.range;
        basic.label=a.label;basic.title.text=a.title.text;basic.ticks.mode=a.ticks.mode;basic.ticks.positions=a.ticks.positions;
        if(basic==a && (a.label==old.label && a.title.text==old.title.text || a.label==a.title.text) &&
           (a.ticks.mode==plot::TickMode::Auto || a.ticks.mode==plot::TickMode::Positions) && edit.axes.empty() && edit.scope==plot::AxisApplyScope::Axis && edit.textScope==plot::TextApplyScope::This) {
            const auto axis=target+"."+sides[static_cast<unsigned>(edit.side)];std::string code;
            if(a.title.text!=old.title.text || a.label!=old.label)code+=axis+".title = "+PythonString(a.title.text)+"\n";
            if(a.unit!=old.unit)code+=axis+".unit = "+PythonString(a.unit)+"\n";
            if(a.scale!=old.scale)code+=axis+".scale = "+PythonString(scales[static_cast<unsigned>(a.scale)])+"\n";
            if(a.range!=old.range)code+=axis+".range = "+Literal(a.range?Json(*a.range):Json(nullptr))+"\n";
            if(a.ticks.mode!=old.ticks.mode || a.ticks.positions!=old.ticks.positions)code+=axis+".ticks = "+Literal(a.ticks.mode==plot::TickMode::Auto?Json(nullptr):Json(a.ticks.positions))+"\n";
            if(!code.empty())return code;
        }
        request["side"]=rawSides[static_cast<unsigned>(edit.side)];request["axis"]=plot::EncodeAxis(a);
        const char* scopes[]={"axis","layer","window","project"};request["apply_to"]=scopes[static_cast<unsigned>(edit.scope)];
        if(!edit.axes.empty()){request["axes"]=Json::array();for(const auto& axis:edit.axes)request["axes"].push_back({{"layer_id",axis.layer},{"side",rawSides[static_cast<unsigned>(axis.side)]}});}
    } else if(edit.kind==K::Style || edit.kind==K::GroupStyle) {
        if(edit.kind==K::Style && edit.series.size()==1) {
            const auto old=project.series(std::stoull(plot::SeriesKey(edit.series.front()))).style;auto basic=old;
            basic.color=edit.style.color;basic.lineStyle=edit.style.lineStyle;basic.marker=edit.style.marker;basic.connect=edit.style.connect;
            if(old.marker!=basic.marker)basic.markerAuto=false;
            if(basic==edit.style) {
                const auto c=curve(edit.series.front());std::string code;
                if(old.color!=basic.color)code+=c+".color = "+Literal(basic.color)+"\n";
                if(old.lineStyle!=basic.lineStyle)code+=c+".line = "+PythonString(lines[static_cast<unsigned>(basic.lineStyle)])+"\n";
                if(old.marker!=basic.marker)code+=c+".symbol = "+PythonString(markers[static_cast<unsigned>(basic.marker)])+"\n";
                if(old.connect!=basic.connect)code+=c+".connect = "+PythonString(connects[static_cast<unsigned>(basic.connect)])+"\n";
                if(!code.empty())return code;
            }
        }
        request["style_format"]=Style(edit.style);
    } else if(edit.kind==K::Legend) {
        const auto& a=edit.legend;auto& legend=request["legend"];
        legend={{"visible",a.visible},{"position",a.position},{"text",a.text},{"outside",a.outside},{"include_units",a.includeUnits},
            {"interactive",a.interactive},{"frame",a.frame},{"padding_pt",a.paddingPt},{"fill",a.fill},{"font_family",a.fontFamily},
            {"text_color",a.textColor},{"rotation_deg",a.rotationDeg},{"bold",a.bold},{"italic",a.italic},{"reverse",a.reverse},{"horizontal",a.horizontal},
            {"columns",a.columns},{"font_pt",a.fontSizePt},{"relative_position",a.relativePosition?Json(*a.relativePosition):Json(nullptr)},
            {"apply_to","layer"},{"entries",Json::array()}};
        for(const auto& e:a.entries) {
            Json item={{"series",e.series},{"text",e.text},{"text_override",e.textOverride},{"hidden",e.hidden},{"symbol",e.symbol}};
            if(e.style) {const auto& s=*e.style;item["style"]={{"color",s.color},{"fill",s.markerFill},{"outline",s.markerOutline},{"marker",s.marker},{"line_style",s.lineStyle},{"line_pt",s.lineWidthPt},{"marker_pt",s.markerSizePt}};}
            legend["entries"].push_back(std::move(item));
        }
        if(edit.preserveFrame)request["data_frame"]=*edit.preserveFrame;
    } else if(edit.kind==K::Details) {
        request["details"]=Json::array();
        for(const auto& d:edit.details) {
            Json a;
            if(const auto* p=std::get_if<plot::PageSpec>(&d.after))a={{"width_mm",p->widthMm},{"height_mm",p->heightMm},{"background",p->background}};
            else if(const auto* l=std::get_if<plot::LayerAppearance>(&d.after))a={{"background",l->background},{"equal_aspect",l->equalAspect},{"frame",l->frame?Json(*l->frame):Json(nullptr)}};
            else {const auto& p=std::get<plot::PlotAppearance>(d.after);a={{"kind",p.kind},{"format",Style(p.style)},{"visible",p.visible},{"name",p.name},{"name_overridden",p.nameOverridden}};}
            request["details"].push_back({{"target_id",d.target},{"appearance",std::move(a)}});
        }
    } else if(edit.kind==K::Place || edit.kind==K::Transfer) {
        std::string code;
        for(const auto& id:edit.series)code+=curve(id)+".move("+Object(edit.targetLayer?edit.targetLayer:layer)+", before="+(edit.beforeSeries?Object(edit.beforeSeries):"None")+")\n";
        if(edit.targetGroup)for(const auto& id:edit.series)code+=Object(edit.targetLayer?edit.targetLayer:layer)+".edit(action='group', series_ids=["+plot::SeriesKey(id)+"], text="+PythonString(*edit.targetGroup)+")\n";
        return code;
    } else if(edit.kind==K::Remove || edit.kind==K::Rename || edit.kind==K::Visibility) {
        std::string code;
        for(const auto& id:edit.series)code+=curve(id)+(edit.kind==K::Remove?".remove()":edit.kind==K::Rename?".name = "+PythonString(edit.text):std::string(".visible = ")+(edit.visible?"True":"False"))+"\n";
        return code;
    } else if(edit.kind==K::Format) {
        if(!edit.format)return {};
        request["format"]=pl::edges::plotFormat(*edit.format);request["targets"]=edit.formatTargets;request["scope"]=edit.formatScope;
    } else if(edit.kind==K::Palette || edit.kind==K::PaletteDefault || edit.kind==K::GroupColors)request["colors"]=edit.palette;
    else if(edit.kind==K::Frame || edit.kind==K::LayerFrame)request["frame"]=edit.frame;
    else if(edit.kind==K::LayoutLock)request["locked"]=edit.visible;
    else if(edit.kind==K::Annotation)request.update({{"annotation_index",edit.offset},{"x_axis_value",edit.annotation.x},{"y_axis_value",edit.annotation.y},{"text",edit.annotation.text},{"annotation",plot::EncodeAnnotation(edit.annotation)}});
    else if(edit.kind==K::AddColumns) {
        const auto pairing=pl::resolvePlotColumns(project,edit.worksheet,edit.columns,plot::SeriesKind::LineScatter,edit.columnMappings);
        if(!pairing.valid())return {};
        std::string code="from _sst_plotlab import ColumnMapping\n_column_mappings = []\n";
        for(const auto& series:pairing.series) {
            code+="_m = ColumnMapping()\n_m.y = "+std::to_string(series.y)+"\n";
            for(const auto& [key,id]:std::initializer_list<std::pair<const char*,pl::Id>>{{"x",series.x},{"y_error",series.yError},{"x_error",series.xError},{"label",series.label}})
                code+="_m."+std::string(key)+" = "+std::to_string(id)+"\n";
            code+="_column_mappings.append(_m)\n";
        }
        return code+target+".add_columns("+std::to_string(edit.worksheet)+", "+Literal(edit.columns)+", _column_mappings)\n";
    }
    else if(edit.kind==K::Errors)request.update({{"x_error_column_id",edit.xError},{"y_error_column_id",edit.yError},{"x_error_plus_column_id",edit.xErrorPlus},{"y_error_plus_column_id",edit.yErrorPlus}});
    else if(edit.kind==K::Kind)request["kind"]=edit.seriesKind;
    else if(edit.kind==K::Group)request["text"]=edit.text;
    else if(edit.kind==K::GroupRules) {
        request.erase("series_ids");request["group"]=edit.text;request["rules"]=edit.groupRules?pl::edges::groupRules(*edit.groupRules):Json(nullptr);
        if(edit.targetLayer)request["layer_id"]=edit.targetLayer;
    }
    else if(edit.kind==K::IndependentStyle)request["visible"]=edit.visible;
    else if(edit.kind==K::Move)request["offset"]=edit.offset;
    else if(edit.kind==K::ReorderLayer)request["target_layer_id"]=edit.targetLayer;
    if(edit.kind==K::Rescale && edit.bounds)request["bounds"]={edit.bounds->minX,edit.bounds->maxX,edit.bounds->minY,edit.bounds->maxY};
    if(edit.textScope!=plot::TextApplyScope::This && edit.textStyleParts) { // pltext1: Text Object "Apply to Layer / Page" (style only).
        const char* scopes[]={"this","layer","page"};const auto& s=edit.textStyle;
        request["text_apply_to"]=scopes[static_cast<unsigned>(edit.textScope)];request["text_style_parts"]=edit.textStyleParts;
        request["text_style"]={{"font_family",s.fontFamily},{"font_pt",s.fontSizePt},{"color",s.color},{"bold",s.bold},{"italic",s.italic},{"box",plot::EncodeTextBox(s.box)}};
    }
    return target+".edit(**"+Literal(request)+")\n";
}
}
