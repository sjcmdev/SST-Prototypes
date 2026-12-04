#include "ImportPanel.hpp"
#include "PlotLabWorkspace.hpp"
#include "Core/Platform/NativeFileDialog.hpp"
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <algorithm>
#include "Core/IO/ImportSources.hpp"
#include "Core/Presentation/Panels/MeasurementImportPanel.hpp"

namespace SST::Prototypes::PlotLab {
namespace {
namespace widgets=sst::ui::widgets;
std::string utf8(const std::filesystem::path& p){auto s=p.u8string();return {s.begin(),s.end()};}
void tablePreview(const char* id,const pl::Table& t) {
    if(t.columns.empty())return;
    const auto columns=std::min<std::size_t>(16,t.columns.size());
    const auto count=std::min<std::size_t>(5,std::visit([](const auto& v){return v.size();},t.columns.front().values));
    if(columns<t.columns.size())ImGui::Text("First %zu of %zu columns; mapping and validation cover the complete schema.",columns,t.columns.size());
    if(ImGui::BeginTable(id,static_cast<int>(columns),ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollX,ImVec2(0,(ImGui::GetTextLineHeight()+2*ImGui::GetStyle().CellPadding.y)*static_cast<float>(count+1)+ImGui::GetStyle().ScrollbarSize+2))) {
        for(std::size_t c=0;c<columns;++c)ImGui::TableSetupColumn((t.names[c]+" ["+t.columns[c].units+"]").c_str());
        ImGui::TableHeadersRow();
        for(std::size_t row=0;row<count;++row){ImGui::TableNextRow();for(std::size_t c=0;c<columns;++c){ImGui::TableSetColumnIndex(static_cast<int>(c));std::visit([&](const auto& v){using T=typename std::decay_t<decltype(v)>::value_type;if constexpr(std::is_same_v<T,double>)ImGui::Text("%.8g",v[row]);else ImGui::TextUnformatted(v[row].c_str());},t.columns[c].values);}}
        ImGui::EndTable();
    }
}
}
ImportPanel::ImportPanel(Session& session):state(session) {
    const auto& ui=state.document->importUi;recipe=ui.recipe;paths=ui.paths;open=ui.open;excluded={ui.excluded.begin(),ui.excluded.end()};recursive=ui.recursive;focused=ui.focused;placement=ui.placement;refreshSheet=ui.refreshWorksheet;refreshSource=ui.refreshSource;
    if(auto it=state.document->importPresets.find(recipe.name);it!=state.document->importPresets.end() && it->second==recipe)selectedPreset=recipe.name;
    if(open)message="Import settings restored. Preview explicitly to validate files; Python hooks require trust.";
}
void ImportPanel::Open(std::vector<std::filesystem::path> sources) {
    placement={};refreshSheet=refreshSource=0;replaceLocal=acceptGrid=false;
    paths.clear();excluded.clear();focused=0;AddSources(std::move(sources));
    lastValid.clear();lastPreview.reset();lastResult.reset();
    open=true;Changed();
    if(paths.empty()){refresh=false;message="Select a saved source above to re-import or locate a missing file.";}
}
void ImportPanel::OpenLinked(pl::Id sheet,pl::Id source) {
    Open({});auto& doc=*state.document;
    if(!sheet || !doc.project->objects().contains(sheet))return;
    const auto& links=std::get<pl::Worksheet>(doc.project->object(sheet).data).importLinks;
    if(!source && links.size()==1)source=links.front().id;
    if(!source)return;
    const auto& link=pl::importLink(*doc.project,sheet,source);const auto saved=doc.ImportRecipeHistory().find(link.recipeFingerprint);
    if(saved==doc.ImportRecipeHistory().end()){message="Saved profile missing; import as new with explicit settings.";return;}
    recipe=*saved->second;paths={std::filesystem::u8path(link.path)};refreshSheet=sheet;refreshSource=source;Changed();
}
void ImportPanel::Changed() {replaceLocal=acceptGrid=false;generation=generations.Next();stale=true;refresh=true;due=ImGui::GetTime()+.25;auto& doc=*state.document;doc.CancelImport();doc.importUi={recipe,paths,open,{excluded.begin(),excluded.end()},recursive,focused,placement,refreshSheet,refreshSource};doc.importPresetsDirty=true;}
void ImportPanel::AddSources(std::vector<std::filesystem::path> sources) {
    std::vector<Path> inputs;for(const auto& path:sources)inputs.emplace_back(path);
    for(const auto& entry:CollectMeasurementSources(inputs,recursive))if(std::find(paths.begin(),paths.end(),entry.source.path.Native())==paths.end())paths.push_back(entry.source.path.Native());
}
void ImportPanel::Preview(bool validate) {
    replaceLocal=acceptGrid=false;
    ImportRequest request;request.recipe=recipe;request.validate=validate;request.generation=generation;
    request.placement=placement;request.refreshWorksheet=refreshSheet;request.refreshSource=refreshSource;
    if(refreshSheet)request.validate=true;
    for(const auto& path:paths)if(!excluded.contains(path))request.paths.push_back(path);
    message.clear();try{state.document->ImportCommand(std::move(request));}catch(const std::exception& e){message=e.what();}committing=false;refresh=false;
}
void ImportPanel::Render() {
    // Explorer clones share the session's one import window.
    if(!open || renderedFrame==ImGui::GetFrameCount())return;
    renderedFrame=ImGui::GetFrameCount();
    auto& doc=*state.document;
    if(refreshSheet && (!doc.project->objects().contains(refreshSheet) || !std::holds_alternative<pl::Worksheet>(doc.project->object(refreshSheet).data) || std::none_of(std::get<pl::Worksheet>(doc.project->object(refreshSheet).data).importLinks.begin(),std::get<pl::Worksheet>(doc.project->object(refreshSheet).data).importLinks.end(),[&](const auto& link){return link.id==refreshSource;}))){refreshSheet=refreshSource=0;lastPreview.reset();Changed();}
    if(placement.worksheet && !doc.project->objects().contains(placement.worksheet)){placement.worksheet=0;Changed();}
    auto result=doc.PollImport();const bool running=result && result->running;
    if(!running && refresh && ImGui::GetTime()>=due)try{Preview();result=doc.PollImport();}catch(const std::exception& e){message=e.what();refresh=false;}
    if(result && !result->running && result!=lastResult) {
        lastResult=result;
        for(const auto& item:result->items)if(item.plan && item.plan->ready() && item.diagnostics.empty())lastValid[item.plan->path]=item.plan->table;
        if(!committing && !refresh && result->generation==generation && !result->cancelled && result->items.size()==result->total &&
           !result->items.empty() && result->items.front().plan && result->items.front().plan->recipe==recipe) {lastPreview=result;stale=false;}
        if(committing)message="Import finished. Open results from Project Explorer; active worksheet unchanged.";
    }
    const auto* viewport=ImGui::GetMainViewport();
    ImGui::SetNextWindowSize(ImVec2(std::min(1280.f,viewport->WorkSize.x-16),std::min(850.f,viewport->WorkSize.y-48)),ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x+viewport->WorkSize.x*.5f,viewport->WorkPos.y+viewport->WorkSize.y*.5f),ImGuiCond_FirstUseEver,ImVec2(.5f,.5f));
    if(!ImGui::Begin("Import Measurements",&open)){ImGui::End();if(!open){doc.CancelImport();refresh=false;doc.importUi.open=false;doc.importPresetsDirty=true;}return;}
    ImGui::PushID(this);
    if(!ImGui::BeginTable("wizard-columns",2,ImGuiTableFlags_Resizable)){ImGui::PopID();ImGui::End();return;}
    ImGui::TableSetupColumn("Files and settings",ImGuiTableColumnFlags_WidthFixed,540);ImGui::TableSetupColumn("Live preview");
    ImGui::TableNextRow();ImGui::TableNextColumn();ImGui::BeginChild("settings",ImVec2(0,ImGui::GetContentRegionAvail().y),false);
    try {
        if(ImGui::CollapsingHeader("Linked sources",ImGuiTreeNodeFlags_DefaultOpen)) {
            if(widgets::BeginCombo("Re-import source",refreshSheet?doc.project->object(refreshSheet).name.c_str():"Select saved source",0,"Refresh previews a diff using the saved profile; Apply is manual.")) {
            for(const auto& [id,object]:doc.project->objects())if(const auto* sheet=std::get_if<pl::Worksheet>(&object->data))for(const auto& link:sheet->importLinks) {
                ImGui::PushID(std::to_string(id).c_str());ImGui::PushID(std::to_string(link.id).c_str());
                const auto label=object->name+" / "+utf8(std::filesystem::u8path(link.path).filename())+" (rows "+std::to_string(link.firstRow+1)+"-"+std::to_string(link.firstRow+link.rowCount)+")";
                if(ImGui::Selectable(label.c_str(),refreshSheet==id && refreshSource==link.id))OpenLinked(id,link.id);
                if(ImGui::IsItemHovered())ImGui::SetTooltip("%s\nOriginal: %s",link.path.c_str(),link.originalPath.c_str());ImGui::PopID();ImGui::PopID();
            }
            widgets::EndCombo();}
        }
        if(refreshSheet) {
            ImGui::TextUnformatted("Mode: Re-import / manual diff and Apply");
            ImGui::BeginDisabled(running);
            if(ImGui::Button("Relink Source..."))if(auto path=OpenFileDialog({"Import source","csv,tsv,txt,dat"})){try{doc.RelinkImport(refreshSheet,refreshSource,path->Native());paths={path->Native()};Changed();}catch(const std::exception& e){message=e.what();}}
            ImGui::SameLine();if(ImGui::Button("Re-import from..."))if(auto path=OpenFileDialog({"Import source","csv,tsv,txt,dat"})){paths={path->Native()};Changed();}
            if(ImGui::Button("New import")){refreshSheet=refreshSource=0;replaceLocal=acceptGrid=false;Changed();}
            ImGui::EndDisabled();
        } else {
            int mode=static_cast<int>(placement.mode);
            if(widgets::Combo("Destination",&mode,"New sheets per file\0One sheet - Append Columns\0One sheet - Append Rows\0")){placement.mode=static_cast<pl::ImportDestination>(mode);placement.worksheet=0;Changed();}
            if(placement.mode!=pl::ImportDestination::PerFileSheets && widgets::BeginCombo("Target worksheet",placement.worksheet?doc.project->object(placement.worksheet).name.c_str():"New worksheet")) {
                if(ImGui::Selectable("New worksheet",!placement.worksheet)){placement.worksheet=0;Changed();}
                for(const auto& [id,o]:doc.project->objects())if(std::holds_alternative<pl::Worksheet>(o->data)){ImGui::PushID(std::to_string(id).c_str());if(ImGui::Selectable((doc.project->object(o->parent).name+" / "+o->name).c_str(),placement.worksheet==id)){placement.worksheet=id;Changed();}ImGui::PopID();}widgets::EndCombo();
            }
        }
        auto checkPresetName=[&] {
            if(recipe.name.find_first_not_of(" \t\r\n")==std::string::npos)throw std::invalid_argument("Preset name cannot be empty");
            if(recipe.name==pl::hzbImportRecipe().name)throw std::invalid_argument("Built-in profiles are immutable; use a new name with Save As");
            if(selectedPreset!=recipe.name && doc.importPresets.contains(recipe.name))throw std::invalid_argument("Preset name already exists; select it to update, or choose a different name");
        };
        const char* destinations[]={"one sheet per file","one sheet / append columns","one sheet / append rows"};
        ImGui::Text("%zu selected / %zu files | %s",paths.size()-excluded.size(),paths.size(),refreshSheet?"Re-import selected source":destinations[static_cast<int>(placement.mode)]);
        if(!paths.empty() && ImGui::BeginTable("inputs",4,ImGuiTableFlags_Borders|ImGuiTableFlags_Resizable|ImGuiTableFlags_ScrollX|ImGuiTableFlags_ScrollY,ImVec2(0,std::min(185.f,(ImGui::GetFrameHeight()+2*ImGui::GetStyle().CellPadding.y)*static_cast<float>(paths.size()+1)+ImGui::GetStyle().ScrollbarSize+2)))) {
            for(const auto* name:{"File","Use","Status / variables","Action"})ImGui::TableSetupColumn(name);ImGui::TableHeadersRow();
            for(std::size_t i=0;i<paths.size();++i){ImGui::PushID(static_cast<int>(i));ImGui::TableNextRow();ImGui::TableSetColumnIndex(0);
                auto relative=paths[i].lexically_relative(doc.path.empty()?std::filesystem::current_path():doc.path.parent_path());
                if(ImGui::Selectable(utf8(relative.empty()?paths[i].filename():relative).c_str(),focused==static_cast<int>(i))){focused=static_cast<int>(i);doc.importUi.focused=focused;doc.importPresetsDirty=true;}
                if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",utf8(paths[i]).c_str());ImGui::TableSetColumnIndex(1);
                bool use=!excluded.contains(paths[i]);if(ImGui::Checkbox("##use",&use)){if(use)excluded.erase(paths[i]);else excluded.insert(paths[i]);Changed();}
                ImGui::TableSetColumnIndex(2);
                if(lastPreview)for(const auto& item:lastPreview->items)if(item.plan && std::filesystem::u8path(item.plan->path)==paths[i]){
                    ImGui::TextUnformatted(item.plan->ready() && item.diagnostics.empty()?item.plan->fullyValidated?"Validated":"Sample only":"Review errors");
                    for(const auto& field:item.plan->parsedPreview.metadata)if(field.value){ImGui::SameLine();ImGui::Text("%s:",field.name.c_str());ImGui::SameLine();std::visit([](const auto& value){if constexpr(std::is_same_v<std::decay_t<decltype(value)>,double>)ImGui::Text("%.8g",value);else ImGui::TextUnformatted(value.c_str());},*field.value);}
                }
                ImGui::TableSetColumnIndex(3);const bool remove=ImGui::SmallButton("Remove");ImGui::PopID();
                if(remove){excluded.erase(paths[i]);lastValid.erase(utf8(paths[i]));paths.erase(paths.begin()+i);focused=0;Changed();break;}
            }ImGui::EndTable();
        }
        if(ImGui::Button("Add files...")){auto selected=OpenFilesDialog({"Delimited data","csv,tsv,txt,dat"});std::vector<std::filesystem::path> sources;for(const auto& path:selected)sources.push_back(path.Native());AddSources(std::move(sources));if(!selected.empty())Changed();}
        ImGui::SameLine();if(ImGui::Button("Add folder...")){auto selected=PickFoldersDialog(false);std::vector<std::filesystem::path> sources;for(const auto& path:selected)sources.push_back(path.Native());AddSources(std::move(sources));if(!selected.empty())Changed();}
        if(widgets::Checkbox("Recursive folders",&recursive,"Applies when adding a folder. Directory symlinks are not followed.")){doc.importUi.recursive=recursive;doc.importPresetsDirty=true;}
        if(widgets::BeginCombo("Preset",recipe.name.c_str(),0,"Named dialect, mapping and five hook stages; selecting does not grant trust.")) {
            if(ImGui::Selectable("Generic Delimited")){recipe={};selectedPreset.clear();Changed();}
            if(ImGui::Selectable("HZB IV(T) [built-in; raw Unknown units]")){recipe=pl::hzbImportRecipe();selectedPreset.clear();Changed();}
            int presetIndex=0;for(const auto& [name,preset]:doc.importPresets){ImGui::PushID(presetIndex++);if(ImGui::Selectable(name.c_str(),name==recipe.name)){recipe=preset;selectedPreset=name;Changed();}ImGui::PopID();}
            widgets::EndCombo();
        }
        if(widgets::Text("Preset name",&recipe.name,0,"Name used to select and store this recipe."))Changed();
        if(widgets::Text("Recipe version",&recipe.version,0,"Change version when the scientific meaning changes."))Changed();
        if(!doc.ImportRecipeHistory().empty() && ImGui::CollapsingHeader("Accepted recipe history")) {
            const auto selectedFingerprint=pl::importRecipeFingerprint(recipe);
            for(const auto& [fingerprint,accepted]:doc.ImportRecipeHistory()){ImGui::PushID(fingerprint.c_str());
                if(ImGui::Selectable((accepted->name+" @ "+accepted->version).c_str(),selectedFingerprint==fingerprint)){recipe=*accepted;selectedPreset=doc.importPresets.contains(recipe.name)?recipe.name:"";Changed();}
                if(ImGui::IsItemHovered())ImGui::SetTooltip("%s\nSelect to inspect/reuse; loading does not grant Python trust.",fingerprint.c_str());ImGui::PopID();
            }
        }
        if(ImGui::Button("Save As profile")){checkPresetName();doc.importPresets[recipe.name]=recipe;selectedPreset=recipe.name;doc.importPresetsDirty=true;message="Preset stored; Save project or Save presets file to persist.";}
        ImGui::SameLine();if(ImGui::Button("Duplicate preset")) {auto base=recipe.name+" copy";auto candidate=base;for(unsigned i=2;doc.importPresets.contains(candidate);++i)candidate=base+" "+std::to_string(i);recipe.name=candidate;selectedPreset=candidate;doc.importPresets[candidate]=recipe;doc.importPresetsDirty=true;Changed();}
        ImGui::SameLine();if(ImGui::Button("Save presets..."))if(auto path=SaveFileDialog({"Import presets","json"},"presets.plotimport.json")){checkPresetName();auto presets=doc.importPresets;presets[recipe.name]=recipe;SaveImportPresets(path->Native(),presets);doc.importPresets=std::move(presets);selectedPreset=recipe.name;doc.importPresetsDirty=true;message="Preset file saved.";}
        ImGui::SameLine();if(ImGui::Button("Load presets..."))if(auto path=OpenFileDialog({"Import presets","json"})){auto loaded=LoadImportPresets(path->Native());for(auto& [name,preset]:loaded)doc.importPresets[name]=std::move(preset);doc.importPresetsDirty=true;message="Definitions loaded. Select a preset; hook trust must be granted explicitly.";}
        if(widgets::Text("Encoding",&recipe.encoding,0,"Supported: UTF-8. Other encodings are rejected explicitly."))Changed();
        const char separators[]={0,',',';','\t',' ','|'},decimals[]={0,'.',','};int delimiter=0,decimal=0,header=static_cast<int>(recipe.options.header),units=static_cast<int>(recipe.options.units);
        for(int i=0;i<6;++i)if(separators[i]==recipe.options.delimiter)delimiter=i;
        for(int i=0;i<3;++i)if(decimals[i]==recipe.options.decimal)decimal=i;
        bool changed=widgets::Combo("Delimiter",&delimiter,"Detect\0Comma\0Semicolon\0Tab\0Whitespace\0Pipe\0",-1,"Detected settings are shown in each parsed preview; override ambiguous dialects.");
        changed|=widgets::Combo("Decimal",&decimal,"Detect\0Point\0Comma\0",-1,"Decimal comma requires a different delimiter, or quoted comma values.");
        changed|=widgets::Combo("Header",&header,"Detect\0Present\0Absent\0");changed|=widgets::Combo("Units row",&units,"Detect\0Present\0Absent\0");
        int preamble=static_cast<int>(recipe.preambleLines);changed|=widgets::Int("Preamble (lines)",&preamble,1,0,100000,"Physical lines removed after pre_parse. Ctrl+click for exact count.");
        if(changed){recipe.options.delimiter=separators[delimiter];recipe.options.decimal=decimals[decimal];recipe.options.header=static_cast<pl::RowMode>(header);recipe.options.units=static_cast<pl::RowMode>(units);recipe.preambleLines=static_cast<std::size_t>(std::max(0,preamble));Changed();}
        if(lastPreview && !lastPreview->items.empty() && lastPreview->items.front().plan && ImGui::Button("Use displayed column names / roles")) {
            const auto& table=lastPreview->items.front().plan->parsedPreview;recipe.mapping.clear();
            for(std::size_t c=0;c<table.columns.size();++c)recipe.mapping.push_back({table.names[c],table.names[c],table.columns[c].units,table.columns[c].role,true,table.columns[c].values.index()==0});Changed();
        }
        if(ImGui::CollapsingHeader("Column mapping",ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::TextWrapped("Match exact source names, never positions. Required columns and units are checked for every input. Optional columns may be absent; conversion requires an explicit hook.");
            if(ImGui::Button("Add mapping")){recipe.mapping.emplace_back();Changed();}
            if(!recipe.mapping.empty() && ImGui::BeginTable("mapping",7,ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY,ImVec2(0,ImGui::GetFrameHeightWithSpacing()*static_cast<float>(std::min<std::size_t>(recipe.mapping.size()+1,8))+ImGui::GetStyle().ScrollbarSize))) {
                for(auto label:{"Source column","Output name","Expected units","Role","Required","Numeric","Action"})ImGui::TableSetupColumn(label);ImGui::TableHeadersRow();
                for(std::size_t i=0;i<recipe.mapping.size();++i){ImGui::PushID(static_cast<int>(i));auto& m=recipe.mapping[i];ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);ImGui::SetNextItemWidth(-1);bool edit=ImGui::InputText("##source",&m.sourceName);
                    ImGui::TableSetColumnIndex(1);ImGui::SetNextItemWidth(-1);edit|=ImGui::InputText("##name",&m.outputName);
                    ImGui::TableSetColumnIndex(2);ImGui::SetNextItemWidth(-1);edit|=ImGui::InputText("##units",&m.units);
                    ImGui::TableSetColumnIndex(3);ImGui::SetNextItemWidth(-1);int role=static_cast<int>(m.role);edit|=ImGui::Combo("##role",&role,"None\0X\0Y\0Z\0yErr\0Label\0xErr\0Disregard\0");m.role=static_cast<pl::Role>(role);
                    ImGui::TableSetColumnIndex(4);edit|=ImGui::Checkbox("##required",&m.required);ImGui::TableSetColumnIndex(5);edit|=ImGui::Checkbox("##numeric",&m.numeric);
                    ImGui::TableSetColumnIndex(6);const bool remove=ImGui::SmallButton("Remove##mapping");
                    if(edit)Changed();ImGui::PopID();
                    if(remove){recipe.mapping.erase(recipe.mapping.begin()+i);Changed();break;}
                }ImGui::EndTable();
            }
        }
        if(RenderImportVariableRules(recipe))Changed();
        if(ImGui::CollapsingHeader("Python hooks")) {
            ImGui::TextWrapped("Preview runs the enabled stages below on complete input. Import publishes that accepted result; it does not rerun hooks or post-actions. Python has your worksheet permissions; no sandbox.");
            ImGui::TextWrapped("Column/post_import numeric arrays are writable. Validation/naming receive read-only NumPy views; transformations belong in column/post_import.");
            const char* signatures[]={"hook(data: bytes, context, settings) -> bytes | UTF-8 str","hook(column: dict, context, settings) -> column dict","hook(table: dict, context, settings) -> table dict","hook(table, context, settings) -> None; raise to reject","hook(table, name, context, settings) -> str"};
            for(int i=0;i<5;++i){ImGui::PushID(i);if(ImGui::TreeNode(pl::importStageNames[i])){auto& h=recipe.hooks[i];ImGui::TextWrapped("def %s",signatures[i]);
                ImGui::TextWrapped("context: path, fingerprint, recipe, recipe_version, preview. settings: numbers, strings. column: name, units, role (0..7), numeric, values. table: columns, source. A raised exception prevents the selected batch from publishing.");
                bool edit=widgets::Text("Source reference",&h.reference);edit|=widgets::Text("Hook version",&h.version);edit|=widgets::MultilineText("Python source",&h.source,ImVec2(-1,110));
                ImGui::PushID("numeric_settings");int numberIndex=0;for(auto& [name,value]:h.numbers){ImGui::PushID(numberIndex++);edit|=widgets::Double(name.c_str(),&value,.001f,"%.8g","Typed numeric hook setting; Ctrl+click for exact value.");ImGui::PopID();}ImGui::PopID();
                ImGui::PushID("text_settings");int stringIndex=0;for(auto& [name,value]:h.strings){ImGui::PushID(stringIndex++);edit|=widgets::Text(name.c_str(),&value);ImGui::PopID();}ImGui::PopID();
                if(ImGui::Button("Add numeric setting")){std::string name="value";for(unsigned n=2;h.numbers.contains(name);++n)name="value"+std::to_string(n);h.numbers[name]=1;edit=true;}
                ImGui::SameLine();if(ImGui::Button("Add text setting")){std::string name="text";for(unsigned n=2;h.strings.contains(name);++n)name="text"+std::to_string(n);h.strings[name]="";edit=true;}
                if(edit)Changed();ImGui::TreePop();}ImGui::PopID();}
            if(pl::hasImportHooks(recipe) && !doc.ImportRecipeTrusted(recipe) && ImGui::Button("Trust this recipe's Python hooks")){doc.TrustImportRecipe(recipe);Changed();}
        }
    } catch(const std::exception& e){message=e.what();}
    ImGui::EndChild();ImGui::TableNextColumn();ImGui::BeginChild("preview",ImVec2(0,ImGui::GetContentRegionAvail().y),false);
    try {
        const auto current=doc.PollImport();const bool busy=current && current->running;
        ImGui::Text("%s | %zu / %zu inputs | %s",busy?(committing?"Importing":"Previewing"):"Idle",current?current->items.size():0,current?current->total:0,stale?"Preview stale; last result retained":"Preview current");
        if(busy){if(ImGui::Button("Stop")){doc.CancelImport();refresh=false;stale=true;}}
        else {if(ImGui::Button(refreshSheet?"Refresh Preview":"Preview")){Changed();due=0;}}
        ImGui::SameLine();ImGui::BeginDisabled(busy);if(ImGui::Button("Validate All")){Preview(true);stale=true;}ImGui::EndDisabled();
        ImGui::SameLine();
        const bool canImport=lastPreview && !stale && !busy && lastPreview->project==doc.project->id() && lastPreview->revision==doc.project->revision() &&
            !lastPreview->items.empty() && lastPreview->validated && std::all_of(lastPreview->items.begin(),lastPreview->items.end(),[](const auto& item){return item.plan && item.plan->ready() && item.diagnostics.empty();});
        const pl::ImportDiff* diff=lastPreview && !lastPreview->items.empty() && lastPreview->items.front().diff?&*lastPreview->items.front().diff:nullptr;
        const bool canApply=canImport && (!refreshSheet || (diff && diff->canApply && (!diff->localEdits || replaceLocal) && (!diff->gridChanged || acceptGrid)));
        ImGui::BeginDisabled(!canApply);if(ImGui::Button(refreshSheet?"Apply Refresh":"Import selected files") || (canApply && widgets::DialogAcceptShortcut())){doc.CommitImport(lastPreview,replaceLocal,acceptGrid);committing=true;stale=true;}ImGui::EndDisabled();
        if(!canApply && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Validate All and resolve source errors. Review local edits and grid invalidation below; changed schema requires Import as New. Any source/settings/project change requires a fresh preview.");
        if(refreshSheet) {
            ImGui::BeginDisabled(busy);if(ImGui::Button("Re-import with diff")){Preview(true);stale=true;}ImGui::EndDisabled();
            ImGui::SameLine();ImGui::BeginDisabled(!canImport);if(ImGui::Button("Import as New")){doc.CommitImport(lastPreview,false,false,true);committing=true;stale=true;}ImGui::EndDisabled();
            if(diff && diff->localEdits)widgets::Checkbox("Replace imported data after review",&replaceLocal,"Explicitly discard local edits in imported cells. User columns and styles remain.");
            if(diff && diff->gridChanged)widgets::Checkbox("Accept grid invalidation",&acceptGrid,"Clear row-dependent masks, filters and formulas shown in the diff. Undo restores them.");
        }
        if(diff) {
            ImGui::Text("Affected cells: rows %zu-%zu | columns %zu-%zu",diff->firstRow+1,diff->firstRow+diff->rowCount,diff->firstColumn+1,diff->firstColumn+diff->columnCount);
            if(refreshSheet)ImGui::Text("%s | rows +%zu / -%zu / changed %zu | columns +%zu / -%zu / changed %zu",diff->unchanged?"Same content - no-op":"Review changes",diff->addedRows,diff->removedRows,diff->changedRows,diff->addedColumns,diff->removedColumns,diff->changedColumns);
            if(refreshSheet)ImGui::Text("Changed cells: %zu | locally edited columns: %zu | formula caches: %zu | metadata: %s",diff->changedCells,diff->localColumns,diff->dependentFormulas,diff->metadataChanged?"changed":"same");
            for(const auto& note:diff->notes)ImGui::TextWrapped("%s",note.c_str());
            if(diff->metadataChanged && ImGui::TreeNode("Metadata before / after (first 32 fields)")) {
                auto show=[](const char* title,const auto& fields){ImGui::TextUnformatted(title);for(const auto& field:fields){ImGui::Text("%s [%s]:",field.name.c_str(),field.units.empty()?"Unknown":field.units.c_str());ImGui::SameLine();if(field.value)std::visit([](const auto& value){if constexpr(std::is_same_v<std::decay_t<decltype(value)>,double>)ImGui::Text("%.12g",value);else ImGui::TextUnformatted(value.c_str());},*field.value);else ImGui::TextUnformatted("--");}};
                show("Before",diff->metadataBefore);show("After",diff->metadataAfter);ImGui::TreePop();
            }
            if(!diff->cells.empty() && ImGui::BeginTable("source-diff",4,ImGuiTableFlags_Borders|ImGuiTableFlags_ScrollY,ImVec2(0,120))) {
                for(const auto* label:{"Row","Column","Current","Source"})ImGui::TableSetupColumn(label);ImGui::TableHeadersRow();
                for(const auto& cell:diff->cells){ImGui::TableNextRow();ImGui::TableSetColumnIndex(0);ImGui::Text("%zu",cell.row+1);ImGui::TableSetColumnIndex(1);ImGui::Text("%zu",cell.column+1);
                    auto value=[](const auto& v){if(v)std::visit([](const auto& n){if constexpr(std::is_same_v<std::decay_t<decltype(n)>,double>)ImGui::Text("%.10g",n);else ImGui::TextUnformatted(n.c_str());},*v);else ImGui::TextUnformatted("--");};
                    ImGui::TableSetColumnIndex(2);value(cell.before);ImGui::TableSetColumnIndex(3);value(cell.after);
                }ImGui::EndTable();
            }
        }
        if(ImGui::Button("Cancel")){doc.CancelImport();open=false;refresh=false;}
        if(lastPreview)for(std::size_t i=0;i<lastPreview->items.size();++i){const auto& item=lastPreview->items[i];if(!item.plan)continue;const auto& p=*item.plan;if(focused<0 || static_cast<std::size_t>(focused)>=paths.size() || std::filesystem::u8path(p.path)!=paths[focused])continue;ImGui::PushID(static_cast<int>(i));
            auto path=std::filesystem::u8path(p.path);auto relative=path.lexically_relative(doc.path.empty()?std::filesystem::current_path():doc.path.parent_path());
            if(ImGui::TreeNodeEx((utf8(relative.empty()?path.filename():relative)+" -> "+p.outputName).c_str(),ImGuiTreeNodeFlags_DefaultOpen)) {
                if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",p.path.c_str());ImGui::TextUnformatted(p.fingerprint.c_str());
                bool first=true;for(auto key:{"delimiter","decimal","header","units"})if(auto it=p.parsedPreview.source.find(key);it!=p.parsedPreview.source.end()){if(!first)ImGui::SameLine();first=false;ImGui::Text("%s: %s",key,it->second=="\t"?"Tab":it->second==" "?"Whitespace":it->second.c_str());}
                for(const auto& note:p.parsedPreview.diagnostics)ImGui::TextWrapped("%s",note.c_str());
                auto diagnostic=[](const pl::ImportDiagnostic& e){ImGui::TextWrapped("%s / %s / %s: %s",pl::importErrorNames[static_cast<unsigned>(e.code)],pl::importStageNames[static_cast<unsigned>(e.stage)],e.column.c_str(),e.message.c_str());};
                for(const auto& e:p.diagnostics)diagnostic(e);for(const auto& e:item.diagnostics)diagnostic(e);
                for(auto stage:p.executedHooks){ImGui::Text("Executed: %s",pl::importStageNames[static_cast<unsigned>(stage)]);}
                if(ImGui::TreeNode("Raw text")){ImGui::TextUnformatted(p.rawPreview.c_str());ImGui::TreePop();}
                if(RenderImportMetadata(p,recipe))Changed();
                if(ImGui::TreeNode("Manual metadata override")) {
                    widgets::Text("Field",&overrideField);widgets::Checkbox("Numeric",&overrideNumeric);
                    if(overrideNumeric)widgets::Double("Raw value",&overrideNumber);else widgets::Text("Raw value",&overrideText);
                    widgets::Text("Resolution reason",&overrideReason);widgets::Checkbox("Apply to all selected files",&overrideSelected);
                    ImGui::BeginDisabled(overrideField.empty() || overrideReason.empty());
                    if(ImGui::Button("Apply override")){for(const auto& path:paths)if((overrideSelected && !excluded.contains(path)) || (!overrideSelected && utf8(path)==p.path)){
                        const auto source=utf8(path);std::erase_if(recipe.resolutions,[&](const auto& r){return r.path==source && r.field==overrideField;});
                        pl::MetadataResolution r;r.path=source;r.field=overrideField;r.reason=overrideReason;r.manual=overrideNumeric?pl::MetadataValue{overrideNumber}:pl::MetadataValue{overrideText};recipe.resolutions.push_back(std::move(r));
                    }Changed();}ImGui::EndDisabled();ImGui::TreePop();
                }
                ImGui::TextUnformatted(p.fullyValidated?"Parsed (first 5 rows; full file validated)":"Parsed (bounded sample; Validate All required)");tablePreview("parsed",p.parsedPreview);
                auto previous=lastValid.find(p.path);const auto table=p.table?p.table:previous==lastValid.end()?nullptr:previous->second;
                if(table){if(table!=plottedTable){plotView.dataChanged=true;++plotView.dataRevision;plottedTable=table;}RenderImportPreviewPlot(*table,plotView,plotEditor);ImGui::TextUnformatted(p.table?"Transformed (first 5 rows)":"Last valid transformed preview (stale)");tablePreview("transformed",*table);}ImGui::TreePop();
            }ImGui::PopID();}
        if(lastPreview)for(const auto& item:lastPreview->items)if(item.plan){for(const auto& e:item.plan->diagnostics)ImGui::TextWrapped("%s / %s: %s",utf8(std::filesystem::u8path(item.plan->path).filename()).c_str(),pl::importErrorNames[static_cast<unsigned>(e.code)],e.message.c_str());}
        auto summary=busy?current:lastResult;
        if(committing && summary)for(const auto& item:summary->items){if(item.worksheet)ImGui::Text("Worksheet %llu%s",static_cast<unsigned long long>(item.worksheet),item.reused?" (existing result)":"");for(const auto& e:item.diagnostics)ImGui::TextWrapped("%s: %s",pl::importErrorNames[static_cast<unsigned>(e.code)],e.message.c_str());}
        if(!message.empty())ImGui::TextWrapped("%s",message.c_str());
    } catch(const std::exception& e){message=e.what();ImGui::TextWrapped("%s",message.c_str());}
    ImGui::EndChild();ImGui::EndTable();ImGui::PopID();ImGui::End();
    if(!open){doc.CancelImport();refresh=false;doc.importUi.open=false;doc.importPresetsDirty=true;}
}
}
