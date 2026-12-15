#include "PlotLabWorkspace.hpp"
#include <imgui_internal.h>
#include <implot.h>
#include <cmath>

namespace SST::Prototypes::PlotLab {
namespace {
const char* Unit(const std::string& unit) {return unit.empty()?"?":unit.c_str();}
}
void WorkspacePanel::ReaderTools(pl::Id graph) {
    auto& doc=*state->document;const auto layer=doc.ReaderLayer(graph);if(!layer)return;
    auto& reader=state->views.at(layer).reader;
    if(!reader.enabled && !reader.Points()[0] && !reader.Points()[1])return;
    ImGui::PushID("Reader");ImGui::PushID(static_cast<int>(graph));
    ImGui::Separator();ImGui::TextUnformatted("Cursor");ImGui::SameLine();
    for(int i=0;i<2;++i) {
        if(i)ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button,ImGui::GetStyleColorVec4(reader.cursor==i?ImGuiCol_ButtonActive:ImGuiCol_Button));
        if(ImGui::Button(i?"B##cursor":"A##cursor",{32,0}))doc.ReaderMode(layer,true,i,reader.linkedX);
        ImGui::PopStyleColor();
        if(ImGui::IsItemHovered())ImGui::SetTooltip("Place cursor %s: click or drag anywhere in the plot; it snaps to the nearest visible, unmasked source point.",i?"B":"A");
    }
    ImGui::SameLine();ImGui::TextUnformatted("Linked X");ImGui::SameLine();ImGui::Checkbox("##linked-x",&reader.linkedX);
    if(ImGui::IsItemHovered())ImGui::SetTooltip("Show both X cursors in open graphs with matching X units and axis transforms. Unknown units require the same source column. No interpolation.");
    ImGui::SameLine();if(ImGui::Button("Clear")){reader.points={};doc.EndReader();}
    if(ImGui::IsItemHovered())ImGui::SetTooltip("Clear both cursors without changing source data or Undo history.");
    ImGui::SameLine();if(ImGui::Button(reader.enabled?"End (Esc)":"Resume"))doc.ReaderMode(layer,!reader.enabled,reader.cursor,reader.linkedX);
    if(ImGui::IsItemHovered())ImGui::SetTooltip("Toggle point picking. Ending the tool keeps both readouts visible.");
    if(!keymapRegistered && reader.enabled && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape))doc.EndReader();
    const auto readout=doc.ReaderReadout(layer);
    if(ImGui::BeginTable("##readout",4,ImGuiTableFlags_BordersInnerV|ImGuiTableFlags_RowBg|ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Cursor / curve",ImGuiTableColumnFlags_WidthStretch,2);
        ImGui::TableSetupColumn("Row",ImGuiTableColumnFlags_WidthFixed,ImGui::CalcTextSize("2147483647").x+ImGui::GetStyle().CellPadding.x*2);
        ImGui::TableSetupColumn("X (physical)");ImGui::TableSetupColumn("Y (physical)");ImGui::TableHeadersRow();
        const pl::ReaderPoint* points[]={&readout.first,&readout.second};
        for(int i=0;i<2;++i) {
            const auto& point=*points[i];ImGui::TableNextRow();ImGui::TableNextColumn();
            ImGui::Text("%s: %s",i?"B":"A",point.name.empty()?"--":point.name.c_str());
            if(ImGui::IsItemHovered())ImGui::SetTooltip("Curve ID %llu, row ID %llu",point.curve,point.row);
            ImGui::TableNextColumn();if(point.row && point.status!=pl::ReaderStatus::Missing)ImGui::Text("%zu",point.rowIndex+1);else ImGui::TextUnformatted("--");
            ImGui::TableNextColumn();
            if(point.status==pl::ReaderStatus::Ready)ImGui::Text("%.9g %s",point.x,Unit(point.xUnits));
            else ImGui::TextDisabled("%s",pl::readerStatusText(point.status));
            ImGui::TableNextColumn();if(point.status==pl::ReaderStatus::Ready)ImGui::Text("%.9g %s",point.y,Unit(point.yUnits));else ImGui::TextUnformatted("--");
        }
        ImGui::EndTable();
    }
    if(readout.deltaX)ImGui::Text("Delta X (B - A): %.9g %s",*readout.deltaX,Unit(readout.first.xUnits));else ImGui::TextDisabled("Delta X: -- (select two points with compatible units)");
    ImGui::SameLine();if(readout.deltaY)ImGui::Text("   Delta Y: %.9g %s",*readout.deltaY,Unit(readout.first.yUnits));else ImGui::TextDisabled("   Delta Y: --");
    ImGui::Separator();ImGui::PopID();ImGui::PopID();
}
void WorkspacePanel::ReaderOverlay(pl::Id layer) {
    auto& doc=*state->document;
    const auto local=doc.ReaderLayer(doc.project->object(layer).parent);
    const auto global=doc.ReaderLayer();
    const pl::Id owners[]={local,global!=local?global:0};
    for(const auto sourceLayer:owners) {
    if(!sourceLayer)continue;
    const auto& reader=state->views.at(sourceLayer).reader;
    const auto result=doc.ReaderReadout(sourceLayer);
    const pl::ReaderPoint* points[]={&result.first,&result.second};
    const auto position=ImPlot::GetPlotPos(),size=ImPlot::GetPlotSize();
    auto* draw=ImPlot::GetPlotDrawList();ImPlot::PushPlotClipRect();
    for(int i=0;i<2;++i) {
        const auto& point=*points[i];
        if(point.status!=pl::ReaderStatus::Ready)continue;
        if(point.layer!=layer && (!reader.linkedX || !pl::readerAxesCompatible(*doc.project,point.curve,layer,&state->views)))continue;
        const auto pixel=ImPlot::PlotToPixels(point.x,point.layer==layer?point.y:ImPlot::GetPlotLimits().Y.Min);
        if(!std::isfinite(pixel.x) || !std::isfinite(pixel.y))continue;
        const auto color=i?IM_COL32(0,175,220,255):IM_COL32(240,130,20,255);
        draw->AddLine({pixel.x,position.y},{pixel.x,position.y+size.y},color,1.5f);
        draw->AddText({pixel.x+4,position.y+4},color,i?"B":"A");
        if(point.layer==layer) {
            draw->AddLine({position.x,pixel.y},{position.x+size.x,pixel.y},color,1);
            draw->AddCircle(pixel,6,color,16,2);
        }
    }
    ImPlot::PopPlotClipRect();
    }
}
}
