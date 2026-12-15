#pragma once
#include <sst/plotlab/ImportWorkflow.hpp>
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <sst/ui/Plot/ImPlotRenderer.hpp>
#include <algorithm>
#include <span>
#include "Core/Platform/NativeFileDialog.hpp"
#include "Core/IO/ImportProfiles.hpp"

namespace SST {
// App adapters provide domain controls; scrolling and actions stay in one place.
class MeasurementImportPanel {
public:
    // footerLines: rows reserved below both columns for the app's action bar.
    explicit MeasurementImportPanel(float footerLines=1):footer(footerLines) {}
    bool Begin() {
        if(!ImGui::BeginTable("wizard-columns",2,ImGuiTableFlags_Resizable))return false;
        ImGui::TableSetupColumn("Files and settings",ImGuiTableColumnFlags_WidthStretch,1);
        ImGui::TableSetupColumn("Live preview",ImGuiTableColumnFlags_WidthStretch,1.15f);
        ImGui::TableNextRow();ImGui::TableNextColumn();
        ImGui::BeginChild("settings",ImVec2(0,std::max(80.f,ImGui::GetContentRegionAvail().y-footer*ImGui::GetFrameHeightWithSpacing())),false);
        return true;
    }
    void Preview() {ImGui::EndChild();ImGui::TableNextColumn();ImGui::BeginChild("preview",ImVec2(0,std::max(80.f,ImGui::GetContentRegionAvail().y-footer*ImGui::GetFrameHeightWithSpacing())),false);}
    void Footer() {ImGui::EndChild();ImGui::EndTable();}
private:
    float footer;
};
inline bool ImportRefreshShortcut() {
    return ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_F5,false);
}
inline bool ImportCancelShortcut() {
    return ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape,false);
}
inline void RenderMeasurementImportDiff(const sst::plotlab::ImportDiff& diff,std::span<const std::string> names={},std::span<const std::string> units={}) {
    ImGui::TextUnformatted(diff.unchanged?"Same content - no-op":"Review changes");
    ImGui::Text("Changed cells: %zu | rows +%zu / -%zu | metadata: %s",diff.changedCells,diff.addedRows,diff.removedRows,diff.metadataChanged?"changed":"same");
    for(const auto& note:diff.notes)ImGui::TextWrapped("%s",note.c_str());
    if(diff.metadataChanged && ImGui::TreeNode("Metadata before / after")) {
        auto show=[](const char* title,const auto& fields) {
            ImGui::TextUnformatted(title);
            for(std::size_t n=0;n<std::min<std::size_t>(32,fields.size());++n) {
                const auto& f=fields[n];ImGui::Text("%s [%s]:",f.name.c_str(),f.units.empty()?"Unknown":f.units.c_str());ImGui::SameLine();
                if(f.value)std::visit([](const auto& v){if constexpr(std::is_same_v<std::decay_t<decltype(v)>,double>)ImGui::Text("%.12g",v);else ImGui::TextUnformatted(v.c_str());},*f.value);else ImGui::TextUnformatted("--");
            }
        };
        show("Before",diff.metadataBefore);show("After",diff.metadataAfter);ImGui::TreePop();
    }
    if(!diff.cells.empty() && ImGui::BeginTable("source-diff",4,ImGuiTableFlags_Borders|ImGuiTableFlags_ScrollY,ImVec2(0,120))) {
        for(const auto* label:{"Row","Column","Current","Source"})ImGui::TableSetupColumn(label);ImGui::TableHeadersRow();
        auto cell=[](const auto& value){if(!value)ImGui::TextUnformatted("--");else std::visit([](const auto& v){if constexpr(std::is_same_v<std::decay_t<decltype(v)>,double>)ImGui::Text("%.12g",v);else ImGui::TextUnformatted(v.c_str());},*value);};
        for(const auto& change:diff.cells) {
            ImGui::TableNextRow();ImGui::TableNextColumn();ImGui::Text("%zu",change.row+1);ImGui::TableNextColumn();
            if(change.column<names.size())ImGui::Text("%s [%s]",names[change.column].c_str(),change.column<units.size()?units[change.column].c_str():"Unknown");else ImGui::Text("%zu",change.column+1);
            ImGui::TableNextColumn();cell(change.before);ImGui::TableNextColumn();cell(change.after);
        }
        ImGui::EndTable();
    }
}
inline bool RenderImportProfiles(sst::plotlab::ImportRecipe& recipe,std::map<std::string,sst::plotlab::ImportRecipe>& presets,std::string& selected,std::string& message,const char* label="Preset",const char* hzbLabel="HZB IV(T) [built-in; raw Unknown units]") {
    namespace widgets=sst::ui::widgets;namespace pl=sst::plotlab;bool changed=false;
    if(widgets::BeginCombo(label,recipe.name.c_str(),0,"Shared measurement profile. Instrument parsers remain selected below.")) {
        if(ImGui::Selectable("Generic Delimited")){recipe={};selected.clear();changed=true;}
        if(ImGui::Selectable(hzbLabel)){recipe=pl::hzbImportRecipe();selected.clear();changed=true;}
        int n=0;for(const auto& [name,preset]:presets){ImGui::PushID(n++);if(ImGui::Selectable(name.c_str(),name==recipe.name)){recipe=preset;selected=name;changed=true;}ImGui::PopID();}
        widgets::EndCombo();
    }
    changed|=widgets::Text("Preset name",&recipe.name);changed|=widgets::Text("Recipe version",&recipe.version);
    auto store=[&] {
        if(recipe.name.find_first_not_of(" \t\r\n")==std::string::npos)throw std::invalid_argument("Preset name cannot be empty");
        if(recipe.name==pl::hzbImportRecipe().name)throw std::invalid_argument("Built-in profiles are immutable; use a new name with Save As");
        if(selected!=recipe.name && presets.contains(recipe.name))throw std::invalid_argument("Preset name already exists; choose a different name");
        presets[recipe.name]=recipe;selected=recipe.name;changed=true;
    };
    try {
        if(ImGui::Button("Save As profile"))store();
        ImGui::SameLine();if(ImGui::Button("Duplicate preset")){auto base=recipe.name+" copy",name=base;for(unsigned i=2;presets.contains(name);++i)name=base+" "+std::to_string(i);recipe.name=name;selected.clear();store();}
        if(ImGui::Button("Save presets..."))if(auto path=SaveFileDialog({"Import presets","json"},"presets.plotimport.json")){store();SaveMeasurementImportProfiles(*path,presets);message="Preset file saved.";}
        ImGui::SameLine();if(ImGui::Button("Load presets..."))if(auto path=OpenFileDialog({"Import presets","json"})){auto loaded=LoadMeasurementImportProfiles(*path);for(auto& [name,preset]:loaded)presets[name]=std::move(preset);changed=true;message="Definitions loaded. Select a preset; loading does not grant hook trust.";}
    }catch(const std::exception& e){message=e.what();}
    return changed;
}
inline bool RenderImportFormat(sst::plotlab::ImportRecipe& recipe) {
    namespace widgets=sst::ui::widgets;namespace pl=sst::plotlab;
    const char separators[]={0,',',';','\t',' ','|'},decimals[]={0,'.',','};int delimiter=0,decimal=0,header=static_cast<int>(recipe.options.header),units=static_cast<int>(recipe.options.units);
    for(int i=0;i<6;++i)if(separators[i]==recipe.options.delimiter)delimiter=i;
    for(int i=0;i<3;++i)if(decimals[i]==recipe.options.decimal)decimal=i;
    bool changed=widgets::Combo("Delimiter",&delimiter,"Detect\0Comma\0Semicolon\0Tab\0Whitespace\0Pipe\0");
    changed|=widgets::Combo("Decimal",&decimal,"Detect\0Point\0Comma\0");
    changed|=widgets::Combo("Header",&header,"Detect\0Present\0Absent\0");changed|=widgets::Combo("Units row",&units,"Detect\0Present\0Absent\0");
    int preamble=static_cast<int>(recipe.preambleLines);changed|=widgets::Int("Preamble (lines)",&preamble,1,0,100000,"Physical lines before data. Ctrl+click for exact count.");
    if(changed){recipe.options.delimiter=separators[delimiter];recipe.options.decimal=decimals[decimal];recipe.options.header=static_cast<pl::RowMode>(header);recipe.options.units=static_cast<pl::RowMode>(units);recipe.preambleLines=static_cast<std::size_t>(std::max(0,preamble));}
    return changed;
}
inline bool RenderImportVariableRules(sst::plotlab::ImportRecipe& recipe) {
    namespace widgets=sst::ui::widgets;namespace pl=sst::plotlab;
    bool changed=false;
    if(!ImGui::CollapsingHeader("Variables",ImGuiTreeNodeFlags_DefaultOpen))return false;
    ImGui::TextWrapped("Token, character and line positions below start at 1. Profiles store index_base = 0. Unknown units preserve raw numbers.");
    if(ImGui::Button("Add variable rule")){pl::MetadataRule r;r.id="variable-"+std::to_string(recipe.variables.size()+1);r.field=r.id;recipe.variables.push_back(std::move(r));changed=true;}
    for(std::size_t n=0;n<recipe.variables.size();++n) {
        auto& r=recipe.variables[n];ImGui::PushID(static_cast<int>(n));
        if(ImGui::TreeNodeEx("rule",ImGuiTreeNodeFlags_None,"%s (%s)",r.field.c_str(),r.id.c_str())) {
            changed|=widgets::Text("Field",&r.field);changed|=widgets::Text("Rule ID",&r.id);
            int source=static_cast<int>(r.source);if(widgets::Combo("Source",&source,"File stem\0Parent folder\0Header key/value\0Header position\0")){r.source=static_cast<pl::MetadataSource>(source);changed=true;}
            if(r.source==pl::MetadataSource::HeaderKey)changed|=widgets::Text("Header key",&r.key);
            if(r.source==pl::MetadataSource::HeaderPosition){int line=r.line+1;if(widgets::Int("Header line",&line,1,1,100000)){r.line=line-1;changed=true;}}
            changed|=widgets::Text("Token delimiter",&r.delimiter,0,"Empty means the entire source value.");
            int token=r.token+1,start=r.start+1;
            if(!r.delimiter.empty() && widgets::Int("Token",&token,1,1,100000)){r.token=token-1;changed=true;}
            if(widgets::Int("First character",&start,1,1,100000)){r.start=start-1;changed=true;}
            changed|=widgets::Int("Character count",&r.length,1,-1,100000,"-1 means to the end. Positions count Unicode characters.");
            changed|=widgets::Text("Strip prefix",&r.prefix);changed|=widgets::Text("Strip suffix",&r.suffix);
            changed|=widgets::Checkbox("Numeric",&r.numeric);changed|=widgets::Text("Units",&r.units,0,"Empty = Unknown; no scaling or conversion.");
            changed|=widgets::Checkbox("Required",&r.required);changed|=widgets::Checkbox("Confirm matching candidates",&r.confirm);
            const bool remove=ImGui::Button("Remove rule");ImGui::TreePop();
            if(remove){recipe.variables.erase(recipe.variables.begin()+n);changed=true;ImGui::PopID();break;}
        }
        ImGui::PopID();
    }
    return changed;
}
inline bool RenderImportMetadata(const sst::plotlab::ImportPlan& plan,sst::plotlab::ImportRecipe& recipe) {
    namespace pl=sst::plotlab;bool changed=false;
    if(ImGui::BeginTable("metadata",4,ImGuiTableFlags_Borders|ImGuiTableFlags_Resizable)) {
        for(const auto* name:{"Field / units","Value","State","Candidates / resolution"})ImGui::TableSetupColumn(name);ImGui::TableHeadersRow();
        int fieldIndex=0;
        for(const auto& f:plan.parsedPreview.metadata) {
            ImGui::PushID(fieldIndex++);ImGui::TableNextRow();ImGui::TableSetColumnIndex(0);ImGui::Text("%s [%s]",f.name.c_str(),f.units.empty()?"Unknown":f.units.c_str());
            ImGui::TableSetColumnIndex(1);if(f.value)std::visit([](const auto& v){if constexpr(std::is_same_v<std::decay_t<decltype(v)>,double>)ImGui::Text("%.12g",v);else ImGui::TextUnformatted(v.c_str());},*f.value);else ImGui::TextUnformatted("--");
            ImGui::TableSetColumnIndex(2);const char* states[]={"Extracted","Confirmed","Missing","Conflict"};ImGui::TextUnformatted(states[static_cast<unsigned>(f.status)]);
            ImGui::TableSetColumnIndex(3);
            for(std::size_t n=0;n<f.candidates.size();++n){const auto& c=f.candidates[n];ImGui::PushID(static_cast<int>(n));auto location=c.location;
                if(c.source==pl::MetadataSource::Sidecar){const auto slash=location.find_last_of("/\\");if(slash!=std::string::npos)location.erase(0,slash+1);}
                ImGui::TextWrapped("%s / %s:",c.rule.c_str(),location.c_str());if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",c.location.c_str());
                std::visit([](const auto& value){if constexpr(std::is_same_v<std::decay_t<decltype(value)>,double>)ImGui::Text("%.12g",value);else ImGui::TextWrapped("%s",value.c_str());},c.value);
                if(f.status==pl::MetadataStatus::Conflict){
                    if(n==0 && !plan.conflictGroups.empty())ImGui::TextWrapped("One choice applies to all files with this difference.");
                    if(ImGui::SmallButton("Use candidate")){
                    auto group=std::find_if(plan.conflictGroups.begin(),plan.conflictGroups.end(),[&](const auto& g){return g.first==f.name;});
                    auto path=group==plan.conflictGroups.end()?plan.path:group->second;
                    std::erase_if(recipe.resolutions,[&](const auto& r){return r.path==path && r.field==f.name;});recipe.resolutions.push_back({path,f.name,group==plan.conflictGroups.end()?c.rule+"/"+c.location:c.rule,"Selected "+c.rule+" for matching conflict group",{}});changed=true;
                }}ImGui::PopID();}
            if(!f.resolution.empty())ImGui::TextWrapped("%s",f.resolution.c_str());ImGui::PopID();
        }
        ImGui::EndTable();
    }
    return changed;
}
inline void RenderImportPreviewPlot(const sst::plotlab::Table& table,sst::ui::plot::PlotViewState& view,sst::ui::plot::PlotEditorState& editor) {
    namespace plot=sst::ui::plot;namespace pl=sst::plotlab;
    const std::vector<double>* x=nullptr;std::string xLabel;
    for(std::size_t n=0;n<table.columns.size();++n)if(table.columns[n].role==pl::Role::X){x=std::get_if<std::vector<double>>(&table.columns[n].values());xLabel=table.names[n]+" ["+(table.columns[n].units.empty()?"Unknown":table.columns[n].units)+"]";break;}
    if(!x)return;
    std::vector<plot::SeriesEntryView> series;
    for(std::size_t n=0;n<table.columns.size();++n)if(table.columns[n].role==pl::Role::Y)if(const auto* y=std::get_if<std::vector<double>>(&table.columns[n].values())) {
        plot::SeriesEntryView s;s.id=table.names[n]+" ["+(table.columns[n].units.empty()?"Unknown":table.columns[n].units)+"]";s.data={x->data(),y->data(),std::min<std::size_t>({x->size(),y->size(),512})};s.style.color=plot::ResolveColor({0,0,0,-1},plot::ColorRole::Series,plot::DefaultPlotDefaults().palette,series.size());
        if(s.style.color[3]<0){const auto color=ImPlot::GetColormapColor(static_cast<int>(series.size()));s.style.color={color.x,color.y,color.z,color.w};}
        series.push_back(std::move(s));
    }
    plot::PlotSpec spec;spec.customAxes=true;spec.x.label=xLabel;spec.y.label="Raw values (units in legend)";spec.legend.position=plot::LegendPosition::OutsideRight;
    plot::RenderPlot("##import-live-preview",spec,series.data(),series.size(),view,{},ImVec2(-1,240),&editor);
}
}
