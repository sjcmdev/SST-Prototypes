#pragma once
#include "PlotLabDocument.hpp"
#include <array>

namespace SST::Prototypes::PlotLab {
struct PlotPythonOperation { const char* operation; const char* gui; const char* python; const char* uiOnly; };
// Enum order is deliberate: adding a native edit requires a Python mapping and a replay case.
inline constexpr auto PlotPythonOperations=std::to_array<PlotPythonOperation>({
    {"axis","Axes","Axis / Layer.edit",""}, {"legend","Legend","Legend / Layer.edit",""},
    {"style","Plot Details","Curve / Layer.edit",""}, {"group_style","Plot Details > Group","Layer.edit",""},
    {"visibility","Object Manager > Show","Curve.visible",""}, {"rename","Object Manager > Rename","Curve.name",""},
    {"move","Object Manager > Order","Layer.edit",""}, {"remove","Object Manager > Remove","Curve.remove",""},
    {"rescale","Rescale","Layer.rescale",""}, {"group_colors","Plot Details > Group Colors","Layer.edit",""},
    {"kind","Plot Type","Curve.kind",""}, {"errors","Series / errors","Layer.edit",""},
    {"group","Plot Details > Group","Layer.edit",""}, {"transfer","Object Manager > Move to Layer","Curve.move",""},
    {"independent_style","Plot Details > Independent Style","Layer.edit",""},
    {"frame","Axes > Frame","Layer.edit",""}, {"layer_frame","Layers > Frame","Layer.edit",""},
    {"select_layer","Layers > Active","Layer.edit","Active UI selection is deliberately not undoable"}, {"reorder_layer","Layers > Order","Layer.edit",""},
    {"layout_lock","Layers > Lock","Layer.edit",""},
    {"axis_cancel","Axes > Cancel","","UI transaction rollback; no independent document operation"},
    {"axis_default","Axes > Set Default","","Application preferences, outside the project"},
    {"details","Plot Details","Layer.edit",""},
    {"details_cancel","Plot Details > Cancel","","UI transaction rollback; no independent document operation"},
    {"details_default","Plot Details > Set Default","","Application preferences, outside the project"},
    {"format","Paste Format","Layer.apply_format",""}, {"palette","Graph Palette","Layer.edit",""},
    {"palette_default","Graph Palette > Default","Layer.edit",""},
    {"save_color_list","Save Color List","","Application preferences, outside the project"},
    {"add_columns","Layer Contents > Add","Layer.curves.add / Layer.edit",""},
    {"annotation","Annotation","Layer.edit",""}, {"place","Object Manager > Drag","Curve.move",""},
    {"group_rules","Plot Details > Group","Layer.edit",""}
});
static_assert(PlotPythonOperations.size()==static_cast<std::size_t>(plot::PlotEditKind::Count),
              "New plot operation requires Python parity and History replay");
inline constexpr auto PlotPythonObjectOperations=std::to_array<PlotPythonOperation>({
    {"create_graph","Plot selected columns","plot",""},
    {"add_curve","Add Plot to Layer","Layer.curves.add",""},
    {"add_layer","Add Layer","Graph.layers.new",""},
    {"arrange_layers","Arrange in grid","Graph.arrange_layers",""},
    {"rename_graph","Object Manager > Rename","Graph.name",""},
    {"rename_layer","Object Manager > Rename","Layer.name",""},
    {"remove_graph","Object Manager > Remove","Graph.remove",""},
    {"remove_layer","Object Manager > Remove","Layer.remove",""}
});
std::string PlotHistory(const pl::Project&,pl::Id,const plot::PlotEdit&);
}
