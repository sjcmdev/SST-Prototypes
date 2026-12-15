#include "ImportPanel.hpp"
#include "PlotLabWorkspace.hpp"
#include "PlotWorkflow.hpp"
#include "Core/Platform/NativeFileDialog.hpp"
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <algorithm>
#include "Core/IO/ImportSources.hpp"
#include "Core/IO/TextFileIO.hpp"
#include "Core/Presentation/Panels/MeasurementImportPanel.hpp"

namespace SST::Prototypes::PlotLab {
namespace {
namespace widgets=sst::ui::widgets;
constexpr const char* tabIds[]={"source","format","columns","variables","target"};
constexpr const char* tabNames[]={"Source","Format","Columns","Variables","Target"};
constexpr const char* signatures[]={"hook(data: bytes, context, settings) -> bytes | UTF-8 str","hook(column: dict, context, settings) -> column dict","hook(table: dict, context, settings) -> table dict","hook(table, context, settings) -> None; raise to reject","hook(table, name, context, settings) -> str"};
std::string utf8(const std::filesystem::path& p){auto s=p.u8string();return {s.begin(),s.end()};}
void tablePreview(const char* id,const pl::Table& t) {
    if(t.columns.empty())return;
    const auto columns=std::min<std::size_t>(16,t.columns.size());
    const auto count=std::min<std::size_t>(5,std::visit([](const auto& v){return v.size();},t.columns.front().values()));
    if(columns<t.columns.size())ImGui::Text("First %zu of %zu columns; mapping and validation cover the complete schema.",columns,t.columns.size());
    if(ImGui::BeginTable(id,static_cast<int>(columns),ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollX,ImVec2(0,(ImGui::GetTextLineHeight()+2*ImGui::GetStyle().CellPadding.y)*static_cast<float>(count+1)+ImGui::GetStyle().ScrollbarSize+2))) {
        for(std::size_t c=0;c<columns;++c)ImGui::TableSetupColumn((t.names[c]+plot::UnitSuffix(t.columns[c].units)).c_str());
        ImGui::TableHeadersRow();
        for(std::size_t row=0;row<count;++row){ImGui::TableNextRow();for(std::size_t c=0;c<columns;++c){ImGui::TableSetColumnIndex(static_cast<int>(c));std::visit([&](const auto& v){using T=typename std::decay_t<decltype(v)>::value_type;if constexpr(std::is_same_v<T,double>)ImGui::Text("%.8g",v[row]);else ImGui::TextUnformatted(v[row].c_str());},t.columns[c].values());}}
        ImGui::EndTable();
    }
}
void rawText(const char* id,const std::string& text,float height) {
    if(ImGui::BeginChild(id,ImVec2(0,height),ImGuiChildFlags_Borders,ImGuiWindowFlags_HorizontalScrollbar))ImGui::TextUnformatted(text.c_str());
    ImGui::EndChild();
}
int hookTab(pl::ImportStage stage) {
    if(stage==pl::ImportStage::PreParse)return ImportPanel::Format;
    if(stage==pl::ImportStage::Column)return ImportPanel::Columns;
    return ImportPanel::Target;
}
int trustStage(const pl::ImportRecipe& recipe) {
    for(unsigned s=0;s<recipe.hooks.size();++s)if(!recipe.hooks[s].source.empty())return static_cast<int>(s);
    return 0;
}
// ImportStage alone is ambiguous: mapping errors and the "no mapping" error are raised while the stage is still PreParse.
int diagnosticTab(const pl::ImportDiagnostic& e,const pl::ImportRecipe& recipe,bool item) {
    using E=pl::ImportError;
    if(e.code==E::Cancelled)return -1;
    if(e.code==E::File)return ImportPanel::Source;
    if(e.code==E::Conflict)return item?ImportPanel::Target:ImportPanel::Variables;
    if(item || e.code==E::Naming || e.code==E::Collision)return ImportPanel::Target;
    if(e.code==E::Trust || e.message.starts_with("Every enabled hook") || e.message.starts_with("Hook settings"))return hookTab(static_cast<pl::ImportStage>(trustStage(recipe)));
    if(e.code==E::Hook)return hookTab(e.stage);
    if(e.message.starts_with("Required metadata missing"))return ImportPanel::Variables;
    if(e.code==E::Units || !e.column.empty() || e.message.starts_with("Confirm explicit column") || e.stage!=pl::ImportStage::PreParse)return ImportPanel::Columns;
    return ImportPanel::Format;
}
int diagnosticHook(const pl::ImportDiagnostic& e,const pl::ImportRecipe& recipe) {
    if(e.code==pl::ImportError::Trust || e.message.starts_with("Every enabled hook") || e.message.starts_with("Hook settings"))return trustStage(recipe);
    return e.code==pl::ImportError::Hook?static_cast<int>(e.stage):-1;
}
}
ImportPanel::ImportPanel(Session& session):state(session) {
    const auto& ui=state.document->importUi;recipe=ui.recipe;paths=ui.paths;open=ui.open;excluded={ui.excluded.begin(),ui.excluded.end()};recursive=ui.recursive;focused=ui.focused;placement=ui.placement;refreshSheet=ui.refreshWorksheet;refreshSource=ui.refreshSource;
    tab=requestTab=std::clamp(ui.tab,0,TabCount-1);selectedFolderFile=std::max(0,ui.folderFile);view=std::clamp(ui.view,0,2);
    if(auto it=state.document->importPresets.find(recipe.name);it!=state.document->importPresets.end() && it->second==recipe)selectedPreset=recipe.name;
    if(open)message="Import settings restored. Preview explicitly to validate files; Python hooks require trust.";
}
void ImportPanel::Open(std::vector<std::filesystem::path> sources) {
    placement={};refreshSheet=refreshSource=0;replaceLocal=acceptGrid=false;
    paths.clear();excluded.clear();focused=0;selectedFolderFile=0;AddSources(std::move(sources));
    lastValid.clear();lastPreview.reset();lastResult.reset();
    // Files, folders and drag-drop always enter the pipeline at Source.
    tab=requestTab=Source;open=true;Changed();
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
    // Re-import is reviewed as a diff on Target.
    recipe=*saved->second;paths={std::filesystem::u8path(link.path)};refreshSheet=sheet;refreshSource=source;tab=requestTab=Target;Changed();
}
void ImportPanel::Persist() {
    auto& doc=*state.document;
    doc.importUi={recipe,paths,open,{excluded.begin(),excluded.end()},recursive,focused,placement,refreshSheet,refreshSource,tab,selectedFolderFile,view};
    doc.importPresetsDirty=true;
}
void ImportPanel::Changed() {replaceLocal=acceptGrid=false;generation=generations.Next();stale=true;refresh=true;due=ImGui::GetTime()+.25;staleTab=tab;scriptPending.fill(false);state.document->CancelImport();Persist();}
// Python edits never start a job; "Run preview" does.
void ImportPanel::HookEdited() {replaceLocal=acceptGrid=false;generation=generations.Next();stale=true;refresh=false;staleTab=tab;scriptPending[tab]=true;state.document->CancelImport();Persist();}
void ImportPanel::AddSources(std::vector<std::filesystem::path> sources) {
    for(auto path:sources){path=std::filesystem::absolute(path).lexically_normal();if(std::find(paths.begin(),paths.end(),path)==paths.end())paths.push_back(std::move(path));}
}
void ImportPanel::Preview(bool validate) {
    replaceLocal=acceptGrid=false;
    ImportRequest request;request.recipe=recipe;request.validate=validate;request.recursive=recursive;request.generation=generation;
    request.placement=placement;request.refreshWorksheet=refreshSheet;request.refreshSource=refreshSource;
    if(refreshSheet)request.validate=true;
    for(const auto& path:paths)if(!excluded.contains(path))request.paths.push_back(path);
    message.clear();try{state.document->ImportCommand(std::move(request));}catch(const std::exception& e){message=e.what();}committing=false;refresh=false;
}
const ImportItemResult* ImportPanel::Current() const {
    if(!lastPreview)return nullptr;
    const auto& items=lastPreview->items;
    if(focused>=0 && static_cast<std::size_t>(focused)<paths.size())for(const auto& item:items)if(item.plan && std::filesystem::u8path(item.plan->path)==paths[focused])return &item;
    if(!lastPreview->folderRoots.empty() && selectedFolderFile>=0 && static_cast<std::size_t>(selectedFolderFile)<items.size() && items[selectedFolderFile].plan)return &items[selectedFolderFile];
    return nullptr;
}
void ImportPanel::Select(std::size_t index,int target,const std::string& column) {
    const auto path=std::filesystem::u8path(lastPreview->items[index].plan->path);
    if(auto it=std::find(paths.begin(),paths.end(),path);it!=paths.end())focused=static_cast<int>(it-paths.begin());
    else {
        selectedFolderFile=static_cast<int>(index);
        const auto file=utf8(path);
        for(std::size_t k=0;k<paths.size();++k)if(file.starts_with(utf8(paths[k])))focused=static_cast<int>(k);
    }
    if(target>=0)tab=requestTab=target;
    focusColumn=column;Persist();
}
void ImportPanel::HookEditor(pl::ImportStage stage,const ImportItemResult* current) {
    auto& doc=*state.document;const auto s=static_cast<unsigned>(stage);const std::string id=pl::importStageNames[s];auto& h=recipe.hooks[s];
    if(focusHook==static_cast<int>(s))ImGui::SetNextItemOpen(true);
    if(!ImGui::CollapsingHeader(("Script: "+id+"###import.script.header."+id).c_str(),h.source.empty()?0:ImGuiTreeNodeFlags_DefaultOpen))return;
    if(focusHook==static_cast<int>(s)){ImGui::SetScrollHereY(0);focusHook=-1;}
    ImGui::PushID(("import.script."+id).c_str());
    ImGui::TextWrapped("def %s",signatures[s]);
    ImGui::TextWrapped("context: path, fingerprint, recipe, recipe_version, preview. settings: numbers, strings. Saved in the recipe/profile. Python has your worksheet permissions; no sandbox. A raised exception blocks the batch.");
    bool edit=widgets::Text("Source reference",&h.reference);edit|=widgets::Text("Hook version",&h.version);edit|=widgets::CodeText("Python source",&h.source,Code("hook."+id),ImVec2(-1,110));
    ImGui::PushID("numeric_settings");int numberIndex=0;for(auto& [name,value]:h.numbers){ImGui::PushID(numberIndex++);edit|=widgets::Double(name.c_str(),&value,.001f,"%.8g","Typed numeric hook setting; Ctrl+click for exact value.");ImGui::PopID();}ImGui::PopID();
    ImGui::PushID("text_settings");int stringIndex=0;for(auto& [name,value]:h.strings){ImGui::PushID(stringIndex++);edit|=widgets::Text(name.c_str(),&value);ImGui::PopID();}ImGui::PopID();
    if(ImGui::Button("Add numeric setting")){std::string name="value";for(unsigned n=2;h.numbers.contains(name);++n)name="value"+std::to_string(n);h.numbers[name]=1;edit=true;}
    ImGui::SameLine();if(ImGui::Button("Add text setting")){std::string name="text";for(unsigned n=2;h.strings.contains(name);++n)name="text"+std::to_string(n);h.strings[name]="";edit=true;}
    if(edit)HookEdited();
    if(ImGui::Button(("Run preview###import.script.run."+id).c_str())){Changed();due=0;}
    if(ImGui::IsItemHovered())ImGui::SetTooltip("Runs the whole pipeline on the selected files with the current scripts. Editing a script never runs it.");
    if(pl::hasImportHooks(recipe) && !doc.ImportRecipeTrusted(recipe)){ImGui::SameLine();if(ImGui::Button("Trust this recipe's Python hooks")){doc.TrustImportRecipe(recipe);Changed();}}
    if(current && current->plan) {
        const auto& p=*current->plan;const bool ran=std::find(p.executedHooks.begin(),p.executedHooks.end(),stage)!=p.executedHooks.end();
        ImGui::Text("Last preview: %s%s",h.source.empty()?"stage disabled (empty source)":ran?"ran":"did not run",scriptPending[tab]?" | edited since, Run preview to update":"");
        if(stage==pl::ImportStage::PreParse) {
            ImGui::TextUnformatted("Before: raw bytes");rawText("before",p.rawPreview,90);
            ImGui::TextUnformatted("After: parsed sample");tablePreview("after",p.parsedPreview);
        } else if(stage==pl::ImportStage::Column || stage==pl::ImportStage::PostImport) {
            ImGui::TextUnformatted("Before: parsed sample");tablePreview("before",p.parsedPreview);
            ImGui::TextUnformatted("After: transformed");if(p.table)tablePreview("after",*p.table);else ImGui::TextUnformatted("No result; see diagnostics.");
        } else if(stage==pl::ImportStage::Validation) {
            bool failed=false;
            for(const auto& e:p.diagnostics)if(e.stage==pl::ImportStage::Validation){failed=true;ImGui::TextWrapped("Rejected: %s",e.message.c_str());}
            if(!failed)ImGui::TextUnformatted(p.table?"Passed":"Not reached; see diagnostics.");
        } else {
            ImGui::Text("Before: %s",utf8(std::filesystem::u8path(p.path).stem()).c_str());
            ImGui::Text("After: %s",p.outputName.c_str());
        }
    }
    ImGui::PopID();
}
void ImportPanel::RenderSource(const ImportItemResult* current,bool running) {
    auto& doc=*state.document;
    if(ImGui::CollapsingHeader("Linked sources",ImGuiTreeNodeFlags_DefaultOpen)) {
        if(widgets::BeginCombo("Re-import source",refreshSheet?doc.project->object(refreshSheet).name.c_str():"Select saved source",0,"Refresh previews a diff using the saved profile; Apply is manual.")) {
            for(const auto& [id,object]:doc.project->objects())if(const auto* sheet=std::get_if<pl::Worksheet>(&object->data))for(const auto& link:sheet->importLinks) {
                ImGui::PushID(std::to_string(id).c_str());ImGui::PushID(std::to_string(link.id).c_str());
                const auto label=object->name+" / "+utf8(std::filesystem::u8path(link.path).filename())+" (rows "+std::to_string(link.firstRow+1)+"-"+std::to_string(link.firstRow+link.rowCount)+")";
                if(ImGui::Selectable(label.c_str(),refreshSheet==id && refreshSource==link.id))OpenLinked(id,link.id);
                if(ImGui::IsItemHovered())ImGui::SetTooltip("%s\nOriginal: %s",link.path.c_str(),link.originalPath.c_str());ImGui::PopID();ImGui::PopID();
            }
            widgets::EndCombo();
        }
        if(refreshSheet) {
            ImGui::TextUnformatted("Mode: Re-import / manual diff and Apply (review on Target)");
            ImGui::BeginDisabled(running);
            if(ImGui::Button("Relink Source..."))if(auto path=OpenFileDialog({"Import source","csv,tsv,txt,dat"})){try{doc.RelinkImport(refreshSheet,refreshSource,path->Native());paths={path->Native()};Changed();}catch(const std::exception& e){message=e.what();}}
            ImGui::SameLine();if(ImGui::Button("Re-import from..."))if(auto path=OpenFileDialog({"Import source","csv,tsv,txt,dat"})){paths={path->Native()};Changed();}
            ImGui::SameLine();if(ImGui::Button("New import")){refreshSheet=refreshSource=0;replaceLocal=acceptGrid=false;Changed();}
            ImGui::EndDisabled();
        }
    }
    ImGui::Text("%zu selected / %zu inputs",paths.size()-excluded.size(),paths.size());
    if(!paths.empty() && ImGui::BeginTable("inputs",4,ImGuiTableFlags_Borders|ImGuiTableFlags_Resizable|ImGuiTableFlags_ScrollX|ImGuiTableFlags_ScrollY,ImVec2(0,std::min(185.f,(ImGui::GetFrameHeight()+2*ImGui::GetStyle().CellPadding.y)*static_cast<float>(paths.size()+1)+ImGui::GetStyle().ScrollbarSize+2)))) {
        for(const auto* name:{"File","Use","Status / variables","Action"})ImGui::TableSetupColumn(name);ImGui::TableHeadersRow();
        for(std::size_t i=0;i<paths.size();++i){ImGui::PushID(static_cast<int>(i));ImGui::TableNextRow();ImGui::TableSetColumnIndex(0);
            auto relative=paths[i].lexically_relative(doc.path.empty()?std::filesystem::current_path():doc.path.parent_path());
            if(ImGui::Selectable(utf8(relative.empty()?paths[i].filename():relative).c_str(),focused==static_cast<int>(i))){focused=static_cast<int>(i);Persist();}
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
    ImGui::TextUnformatted("Folders include subfolders; directory symlinks are not followed.");
    if(lastPreview && !lastPreview->folderRoots.empty()) {
        ImGui::Text("Folder files: %zu (errors stay visible; valid files import together). Select one to view it.",lastPreview->items.size());
        if(ImGui::BeginChild("##folder-files",ImVec2(0,140),ImGuiChildFlags_Borders)) {
            ImGuiListClipper clipper;clipper.Begin(static_cast<int>(lastPreview->items.size()));
            while(clipper.Step())for(int i=clipper.DisplayStart;i<clipper.DisplayEnd;++i)if(const auto& item=lastPreview->items[i];item.plan) {
                const auto label=std::filesystem::u8path(item.plan->path).lexically_relative(lastPreview->folderRoots.front());
                if(ImGui::Selectable((utf8(label)+(item.plan->ready() && item.diagnostics.empty()?" [ready]":" [review]")+"###import.folder."+std::to_string(i)).c_str(),current==&item))Select(static_cast<std::size_t>(i),-1,{});
            }
        }ImGui::EndChild();
    }
    HookEditor(pl::ImportStage::PreParse,current);
}
void ImportPanel::RenderParser(const ImportItemResult* current) {
    auto& doc=*state.document;auto& extra=recipe.options.extra;
    const std::string parser=extra.contains("parser")?extra.at("parser"):std::string{};
    int choice=parser=="lab_dat"?1:parser=="python"?2:0;
    if(widgets::Combo("Parser",&choice,"Built-in CSV / delimited\0Lab .dat (SST-Physics reader)\0Python importer (import_file)\0",-1,
                      "Built-in: delimiter, header and units detection. Lab .dat: 3-line header (name/value/unit triples, names, units) and numeric rows; header values become Variables, Name names the sheet. Python: your import_file(path, options) returns the table.")) {
        if(choice==0)extra.erase("parser");else extra["parser"]=choice==1?"lab_dat":"python";
        Changed();
    }
    if(choice!=2)return;
    auto load=[&](const std::filesystem::path& path) {
        std::string text,error;
        if(!SST::TextFileIO::Load(path,text,error)){message="Cannot open importer script: "+utf8(path)+" ("+error+")";return;}
        extra["parser.source"]=std::move(text);extra["parser.path"]=utf8(path);
        HookEdited();
    };
    const auto folder=(doc.path.empty()?std::filesystem::current_path():doc.path.parent_path())/"importers";
    if(widgets::BeginCombo("Importers folder","Choose script",0,"Python scripts in <project>/importers. Choosing one loads its text below; the recipe keeps the text, so the profile works without the file.")) {
        std::error_code ec;
        if(std::filesystem::is_directory(folder,ec))for(const auto& entry:std::filesystem::directory_iterator(folder,ec)) {
            if(!entry.is_regular_file(ec) || entry.path().extension()!=".py")continue;
            const auto label=utf8(entry.path().filename());ImGui::PushID(label.c_str());
            if(ImGui::Selectable(label.c_str()))load(entry.path());
            ImGui::PopID();
        }
        widgets::EndCombo();
    }
    ImGui::SameLine();if(ImGui::Button("Load script...###import.parser.load"))if(auto path=OpenFileDialog({"Python importer","py"}))load(path->Native());
    if(extra.contains("parser.path") && !extra.at("parser.path").empty())ImGui::TextUnformatted(("Script file: "+utf8(std::filesystem::u8path(extra.at("parser.path")).filename())).c_str());
    ImGui::TextWrapped("Contract: def import_file(path, options) -> dict: columns [{name, units, role, numeric, values}] with NumPy arrays, source {}, metadata [{name, value, units}]. Runs as an import job with a time limit and Cancel; trusted per recipe, no sandbox.");
    std::string& source=extra["parser.source"];
    if(widgets::CodeText("import_file(path, options)",&source,Code("parser"),ImVec2(-1,140),"Python importer source. Editing does not run it; press Run preview."))HookEdited();
    if(ImGui::Button("Run preview###import.parser.run")){Changed();due=0;}
    if(ImGui::IsItemHovered())ImGui::SetTooltip("Runs the whole pipeline on the selected files with the current importer script.");
    if(pl::hasImportHooks(recipe) && !doc.ImportRecipeTrusted(recipe)){ImGui::SameLine();if(ImGui::Button("Trust this recipe's Python hooks###import.parser.trust")){doc.TrustImportRecipe(recipe);Changed();}}
}
void ImportPanel::RenderFormat(const ImportItemResult* current) {
    if(widgets::Text("Encoding",&recipe.encoding,0,"Supported: UTF-8. Other encodings are rejected explicitly."))Changed();
    RenderParser(current);
    const bool builtin=!recipe.options.extra.contains("parser");
    if(!builtin)ImGui::TextUnformatted("Delimiter, header and units settings belong to the built-in parser; the selected parser reads the file itself.");
    else if(RenderImportFormat(recipe))Changed();
    if(current && current->plan) {
        const auto& p=*current->plan;ImGui::TextUnformatted("Detected in the viewed file:");
        for(auto key:{"delimiter","decimal","header","units"})if(auto it=p.parsedPreview.source.find(key);it!=p.parsedPreview.source.end()){ImGui::SameLine();ImGui::Text("%s: %s",key,it->second=="\t"?"Tab":it->second==" "?"Whitespace":it->second.c_str());}
        for(const auto& note:p.parsedPreview.diagnostics)ImGui::TextWrapped("%s",note.c_str());
    }
    HookEditor(pl::ImportStage::PreParse,current);
}
void ImportPanel::RenderColumns(const ImportItemResult* current) {
    const pl::ImportPlan* p=current && current->plan?&*current->plan:nullptr;
    bool recognition=pl::measurementRecognitionEnabled(recipe.options.extra,!recipe.mapping.empty());
    if(widgets::Checkbox("Recognition",&recognition,"Rank profiles by instrument, named columns, units and values. Ambiguous files require a choice; Generic Table is always available.")){recipe.options.extra["measurement.recognition"]=recognition?"1":"0";Changed();}
    if(p && !p->measurement.candidates.empty()) {
        const auto& recognized=p->measurement;
        const auto candidate=std::find_if(recognized.candidates.begin(),recognized.candidates.end(),[&](const auto& c){return c.profile==recognized.selected;});
        const auto label=recognized.selected=="generic"?"Generic Table":candidate==recognized.candidates.end()?"Unrecognized":candidate->label.c_str();
        ImGui::Text("Measurement: %s%s",label,recognized.manual?" (owner choice)":"");
        if(widgets::BeginCombo("File profile",recognized.selected.empty()?"Choose / Generic Table":label,0,"Apply a profile only to the viewed source. Source numeric values are preserved.")) {
            if(ImGui::Selectable("Generic Table")){recipe.options.extra["measurement.file."+p->path]="generic";Changed();}
            for(const auto& c:recognized.candidates)if(ImGui::Selectable(c.label.c_str())){recipe.options.extra["measurement.file."+p->path]=c.profile;Changed();}
            widgets::EndCombo();
        }
        if(widgets::BeginCombo("Group profile",recognized.selected.empty()?"Choose / Generic Table":label,0,"One choice for files with the same source column names and units. Per-file choices take priority.")) {
            auto choose=[&](const std::string& id){recipe.options.extra["measurement.group."+recognized.group]=id;Changed();};
            if(ImGui::Selectable("Generic Table"))choose("generic");
            for(const auto& c:recognized.candidates)if(ImGui::Selectable(c.label.c_str()))choose(c.profile);
            widgets::EndCombo();
        }
        if(!recognized.selected.empty() && recognized.selected!="generic") {
            ImGui::TextWrapped("Default processing: preserve source columns; I-V adds missing J from area role and current-limit markers; AS plots C(f); CV/DLCP keeps source units and profiles; Suns-Voc plots voltage versus Suns. One Undo includes the complete import.");
            bool confirmed=recognized.processingConfirmed;
            if(widgets::Checkbox("Confirm processing",&confirmed,"Saved with this import recipe. Later files use the same confirmed processing; existing result columns are preserved.")){recipe.options.extra["measurement.confirm."+recognized.selected]=confirmed?"1":"0";Changed();}
        }
        if(!recognized.instrument.empty()) {
            bool mask=recipe.options.extra.contains("measurement.mask."+recognized.instrument) && recipe.options.extra.at("measurement.mask."+recognized.instrument)=="1";
            if(widgets::Checkbox("Mask limit points",&mask,"Only enable after confirming that this instrument's plateau indicates compliance. Otherwise points are marked, never masked.")){recipe.options.extra["measurement.mask."+recognized.instrument]=mask?"1":"0";Changed();}
        }
        if(ImGui::TreeNode("Recognition evidence")) {
            for(const auto& c:recognized.candidates) {
                ImGui::Text("%s | %s",c.label.c_str(),c.contradiction?"Contradicting evidence":c.compatible?"Compatible":"Hints only");
                for(const auto& e:c.evidence)ImGui::TextWrapped("  %s",e.message.c_str());
            }ImGui::TreePop();
        }
    }
    // Uses the file shown in the preview, not the first file of the batch.
    if(p && ImGui::Button("Use displayed column names / roles")) {
        const auto& table=p->parsedPreview;recipe.mapping.clear();
        for(std::size_t c=0;c<table.columns.size();++c)recipe.mapping.push_back({table.names[c],table.names[c],table.columns[c].units,table.columns[c].role,true,table.columns[c].values().index()==0});Changed();
    }
    ImGui::TextWrapped("Match exact source names, never positions. Required columns and units are checked for every input. Optional columns may be absent; conversion requires an explicit hook.");
    if(ImGui::Button("Add mapping")){recipe.mapping.emplace_back();Changed();}
    if(!recipe.mapping.empty() && ImGui::BeginTable("mapping",7,ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY,ImVec2(0,ImGui::GetFrameHeightWithSpacing()*static_cast<float>(std::min<std::size_t>(recipe.mapping.size()+1,8))+ImGui::GetStyle().ScrollbarSize))) {
        for(auto label:{"Source column","Output name","Expected units","Role","Required","Numeric","Action"})ImGui::TableSetupColumn(label);ImGui::TableHeadersRow();
        for(std::size_t i=0;i<recipe.mapping.size();++i){ImGui::PushID(static_cast<int>(i));auto& m=recipe.mapping[i];ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            if(!focusColumn.empty() && (m.sourceName==focusColumn || m.outputName==focusColumn)){ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1,ImGui::GetColorU32(ImGuiCol_TextSelectedBg));ImGui::SetScrollHereY();focusColumn.clear();}
            ImGui::SetNextItemWidth(-1);bool edit=ImGui::InputText("##source",&m.sourceName);
            ImGui::TableSetColumnIndex(1);ImGui::SetNextItemWidth(-1);edit|=ImGui::InputText("##name",&m.outputName);
            ImGui::TableSetColumnIndex(2);ImGui::SetNextItemWidth(-1);edit|=ImGui::InputText("##units",&m.units);
            ImGui::TableSetColumnIndex(3);ImGui::SetNextItemWidth(-1);int role=static_cast<int>(m.role);edit|=ImGui::Combo("##role",&role,"None\0X\0Y\0Z\0yErr\0Label\0xErr\0Disregard\0");m.role=static_cast<pl::Role>(role);
            ImGui::TableSetColumnIndex(4);edit|=ImGui::Checkbox("##required",&m.required);ImGui::TableSetColumnIndex(5);edit|=ImGui::Checkbox("##numeric",&m.numeric);
            ImGui::TableSetColumnIndex(6);const bool remove=ImGui::SmallButton("Remove##mapping");
            if(edit)Changed();ImGui::PopID();
            if(remove){recipe.mapping.erase(recipe.mapping.begin()+i);Changed();break;}
        }ImGui::EndTable();
    }
    HookEditor(pl::ImportStage::Column,current);
}
void ImportPanel::RenderVariables(const ImportItemResult* current) {
    auto& doc=*state.document;
    if(ImGui::Button("Tags / tags.yaml...")) {state.selected=placement.worksheet?placement.worksheet:doc.project->root();const auto result=doc.commands->Execute(CommandID{"plotlab.ui.tags"});if(!result)message=result.Error().technicalDetails;}
    if(RenderImportVariableRules(recipe))Changed();
    if(current && current->plan) {
        const auto& p=*current->plan;
        ImGui::Text("Values in the viewed file: %s",utf8(std::filesystem::u8path(p.path).filename()).c_str());
        if(!p.namePattern.empty())ImGui::TextWrapped("Name pattern: %s",p.namePattern.c_str());
        if(!p.unreadName.empty())ImGui::TextWrapped("Unread name text: %s",p.unreadName.c_str());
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
    }
    HookEditor(pl::ImportStage::Naming,current);
}
void ImportPanel::RenderTarget(const ImportItemResult* current) {
    auto& doc=*state.document;
    if(refreshSheet)ImGui::Text("Re-import into %s: review the diff, then Apply.",doc.project->object(refreshSheet).name.c_str());
    else {
        int mode=static_cast<int>(placement.mode);
        if(widgets::Combo("Destination",&mode,"New sheets per file\0One sheet - Append Columns\0One sheet - Append Rows\0")){placement.mode=static_cast<pl::ImportDestination>(mode);placement.worksheet=0;Changed();}
        if(placement.mode!=pl::ImportDestination::PerFileSheets && widgets::BeginCombo("Target worksheet",placement.worksheet?doc.project->object(placement.worksheet).name.c_str():"New worksheet")) {
            if(ImGui::Selectable("New worksheet",!placement.worksheet)){placement.worksheet=0;Changed();}
            for(const auto& [id,o]:doc.project->objects())if(std::holds_alternative<pl::Worksheet>(o->data)){ImGui::PushID(std::to_string(id).c_str());if(ImGui::Selectable((doc.project->object(o->parent).name+" / "+o->name).c_str(),placement.worksheet==id)){placement.worksheet=id;Changed();}ImGui::PopID();}widgets::EndCombo();
        }
    }
    if(current && current->plan)ImGui::Text("Output name of the viewed file: %s",current->plan->outputName.c_str());
    const pl::ImportDiff* diff=lastPreview && !lastPreview->items.empty() && lastPreview->items.front().diff?&*lastPreview->items.front().diff:nullptr;
    if(diff) {
        if(refreshSheet && diff->localEdits)widgets::Checkbox("Replace imported data after review",&replaceLocal,"Explicitly discard local edits in imported cells. User columns and styles remain.");
        if(refreshSheet && diff->gridChanged)widgets::Checkbox("Accept grid invalidation",&acceptGrid,"Clear row-dependent masks, filters and formulas shown in the diff. Undo restores them.");
        ImGui::Text("Affected cells: rows %zu-%zu | columns %zu-%zu",diff->firstRow+1,diff->firstRow+diff->rowCount,diff->firstColumn+1,diff->firstColumn+diff->columnCount);
        RenderMeasurementImportDiff(*diff);
    }
    HookEditor(pl::ImportStage::PostImport,current);
    HookEditor(pl::ImportStage::Validation,current);
    HookEditor(pl::ImportStage::Naming,current);
}
void ImportPanel::RenderPreview(const ImportItemResult* current,bool running) {
    auto& doc=*state.document;
    if(!current || !current->plan)ImGui::TextWrapped(lastPreview?"Select a file on Source to view it.":running?"Running preview...":"No preview yet. Add files on Source; settings run the preview automatically, scripts run with Run preview.");
    else {
        const auto& p=*current->plan;const auto path=std::filesystem::u8path(p.path);auto relative=path.lexically_relative(doc.path.empty()?std::filesystem::current_path():doc.path.parent_path());
        ImGui::Text("File: %s -> %s",utf8(relative.empty()?path.filename():relative).c_str(),p.outputName.c_str());if(ImGui::IsItemHovered())ImGui::SetTooltip("%s\n%s",p.path.c_str(),p.fingerprint.c_str());
        ImGui::Text("State: %s | %s%s",p.ready() && current->diagnostics.empty()?"Ready":"Review errors",p.fullyValidated?"Validated (full file)":"Sample only (Validate All before Import)",
            running?" | Running":stale?" | Stale: last good preview shown":"");
    }
    int mode=view;
    ImGui::RadioButton("Raw",&mode,Raw);ImGui::SameLine();ImGui::RadioButton("Parsed",&mode,Parsed);ImGui::SameLine();ImGui::RadioButton("Result",&mode,Result);
    if(mode!=view){view=mode;Persist();}
    if(current && current->plan) {
        const auto& p=*current->plan;
        if(view==Raw)rawText("raw",p.rawPreview,std::max(120.f,ImGui::GetContentRegionAvail().y*.5f));
        else if(view==Parsed){ImGui::TextUnformatted(p.fullyValidated?"Parsed (first 5 rows; full file validated)":"Parsed (bounded sample; Validate All required)");tablePreview("parsed",p.parsedPreview);for(const auto& note:p.parsedPreview.diagnostics)ImGui::TextWrapped("%s",note.c_str());}
        else {
            auto previous=lastValid.find(p.path);const auto table=p.table?p.table:previous==lastValid.end()?nullptr:previous->second;
            if(table){if(table!=plottedTable){plotView.dataChanged=true;++plotView.dataRevision;plottedTable=table;}RenderImportPreviewPlot(*table,plotView,plotEditor);ImGui::TextUnformatted(p.table?"Transformed (first 5 rows)":"Last valid transformed preview (stale)");tablePreview("transformed",*table);}
            else ImGui::TextUnformatted("No result for this file; see diagnostics.");
        }
    }
    ImGui::SeparatorText("Diagnostics");
    int count=0;
    if(lastPreview)for(std::size_t i=0;i<lastPreview->items.size();++i)if(const auto& item=lastPreview->items[i];item.plan) {
        const auto file=utf8(std::filesystem::u8path(item.plan->path).filename());
        auto show=[&](const pl::ImportDiagnostic& e,bool itemLevel) {
            const int target=diagnosticTab(e,recipe,itemLevel);
            const auto label=file+" | "+(target<0?"-":tabNames[target])+" | "+pl::importErrorNames[static_cast<unsigned>(e.code)]+" / "+pl::importStageNames[static_cast<unsigned>(e.stage)]+(e.column.empty()?"":" / "+e.column)+": "+e.message+"###import.diag."+std::to_string(count++);
            if(ImGui::Selectable(label.c_str(),&item==current)){Select(i,target,e.column);focusHook=diagnosticHook(e,recipe);}
            if(ImGui::IsItemHovered())ImGui::SetTooltip("Click to open the file and the setting on %s.",target<0?"Source":tabNames[target]);
        };
        for(const auto& e:item.plan->diagnostics)show(e,false);
        for(const auto& e:item.diagnostics)show(e,true);
    }
    if(!count)ImGui::TextUnformatted(lastPreview?"None":"--");
    const auto summary=committing?lastResult:nullptr;
    if(summary)for(const auto& item:summary->items){if(item.worksheet)ImGui::Text("Worksheet %llu%s",static_cast<unsigned long long>(item.worksheet),item.reused?" (existing result)":"");for(const auto& e:item.diagnostics)ImGui::TextWrapped("%s: %s",pl::importErrorNames[static_cast<unsigned>(e.code)],e.message.c_str());}
}
void ImportPanel::RenderFooter() {
    auto& doc=*state.document;
    const auto current=doc.PollImport();const bool busy=current && current->running;
    if(busy){if(ImGui::Button("Stop")){doc.CancelImport();refresh=false;stale=true;}}
    else {if(ImGui::Button(refreshSheet?"Refresh Preview":"Preview")){Changed();due=0;}}
    ImGui::SameLine();ImGui::BeginDisabled(busy);if(ImGui::Button("Validate All")){Preview(true);stale=true;}ImGui::EndDisabled();
    ImGui::SameLine();
    const bool canImport=lastPreview && !stale && !busy && lastPreview->project==doc.project->id() && lastPreview->revision==doc.project->revision() &&
        !lastPreview->items.empty() && lastPreview->validated;
    const pl::ImportDiff* diff=lastPreview && !lastPreview->items.empty() && lastPreview->items.front().diff?&*lastPreview->items.front().diff:nullptr;
    const bool canApply=canImport && (!refreshSheet || (diff && diff->canApply && (!diff->localEdits || replaceLocal) && (!diff->gridChanged || acceptGrid)));
    ImGui::BeginDisabled(!canApply);if(ImGui::Button(refreshSheet?"Apply":"Import selected files") || (canApply && widgets::DialogAcceptShortcut())){doc.CommitImport(lastPreview,replaceLocal,acceptGrid);committing=true;stale=true;}ImGui::EndDisabled();
    if(!canApply && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Validate All and resolve the errors shown on the tabs. Review local edits and grid invalidation on Target; changed schema requires Import as New. Any source/settings/project change requires a fresh preview.");
    if(refreshSheet) {
        ImGui::SameLine();ImGui::BeginDisabled(busy);if(ImGui::Button("Re-import with diff")){Preview(true);stale=true;}ImGui::EndDisabled();
        ImGui::SameLine();ImGui::BeginDisabled(!canImport);if(ImGui::Button("Import as New")){doc.CommitImport(lastPreview,false,false,true);committing=true;stale=true;}ImGui::EndDisabled();
    }
    // plreimp4: the same files through a saved analysis template, each as a new book (job; rows below).
    auto& templateJobs=doc.Workflow().templateJobs;const bool replaying=templateJobs.Status().stage==SnapshotStage::Running;
    ImGui::SameLine();ImGui::BeginDisabled(busy || replaying || paths.empty());
    if(ImGui::Button("Apply analysis template..."))try {
        if(auto file=OpenFileDialog({"Analysis template","plotanalysis"})) {
            std::vector<std::filesystem::path> files;
            // Selected files as listed; a folder source contributes the files its preview found.
            for(const auto& path:paths)if(!excluded.contains(path) && std::filesystem::is_regular_file(path))files.push_back(path);
            if(lastPreview && std::any_of(paths.begin(),paths.end(),[](const auto& path){return std::filesystem::is_directory(path);}))
                for(const auto& item:lastPreview->items)if(item.plan && std::find(files.begin(),files.end(),std::filesystem::u8path(item.plan->path))==files.end())files.push_back(std::filesystem::u8path(item.plan->path));
            templateJobs.ReplayTemplate(std::make_shared<const pl::AnalysisTemplate>(pl::loadAnalysisTemplateFile(file->Native())),std::move(files));message.clear();
        }
    } catch(const std::exception& e){message=e.what();}
    ImGui::EndDisabled();
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Import every file as a new book and rebuild the template's formulas, fits and graphs on it. Files that fail the template's checks are listed and skipped.");
    ImGui::SameLine();if(ImGui::Button("Cancel") || ImportCancelShortcut()){doc.CancelImport();open=false;refresh=false;}
    if(ImportRefreshShortcut()){Preview(true);stale=true;}
    ImGui::Text("%s | %zu / %zu inputs | %s",busy?(committing?"Importing":"Previewing"):"Idle",current?current->items.size():0,current?current->total:0,stale?"Preview stale; last good result retained":"Preview current");
    if(!message.empty())ImGui::TextWrapped("%s",message.c_str());
    if(const auto& job=templateJobs.Status();job.stage!=SnapshotStage::Idle && (!job.files.empty() || job.stage!=SnapshotStage::Published)) {
        ImGui::TextUnformatted("Analysis template");ImGui::SameLine();ImGui::TextWrapped("%s",job.message.c_str());
        if(!job.files.empty() && ImGui::BeginTable("##template.files",3,ImGuiTableFlags_Borders|ImGuiTableFlags_RowBg|ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("File");ImGui::TableSetupColumn("Result");ImGui::TableSetupColumn("Reason");ImGui::TableHeadersRow();
            for(const auto& row:job.files) {
                ImGui::TableNextRow();ImGui::TableNextColumn();ImGui::TextUnformatted(Path(std::filesystem::u8path(row.path).filename()).Utf8().c_str());
                ImGui::TableNextColumn();ImGui::TextUnformatted(pl::replayStatusNames[static_cast<unsigned>(row.status)]);
                ImGui::TableNextColumn();ImGui::TextWrapped("%s",row.message.empty()?"-":row.message.c_str());
            }
            ImGui::EndTable();
        }
    }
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
        // Results of older generations (superseded settings or scripts) never replace the shown preview.
        if(!committing && !refresh && result->generation==generation && !result->cancelled && result->items.size()==result->total &&
           !result->items.empty() && result->items.front().plan && result->items.front().plan->recipe==recipe) {lastPreview=result;stale=false;}
        if(committing)message="Import finished. Open results from Project Explorer; active worksheet unchanged.";
    }
    errors.fill(0);
    if(lastPreview)for(const auto& item:lastPreview->items)if(item.plan) {
        for(const auto& e:item.plan->diagnostics)if(const int t=diagnosticTab(e,recipe,false);t>=0)++errors[t];
        for(const auto& e:item.diagnostics)if(const int t=diagnosticTab(e,recipe,true);t>=0)++errors[t];
    }
    const auto* viewport=ImGui::GetMainViewport();
    ImGui::SetNextWindowSize(ImVec2(std::min(1280.f,viewport->WorkSize.x-16),std::min(850.f,viewport->WorkSize.y-48)),ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x+viewport->WorkSize.x*.5f,viewport->WorkPos.y+viewport->WorkSize.y*.5f),ImGuiCond_FirstUseEver,ImVec2(.5f,.5f));
    if(!ImGui::Begin("Import Measurements",&open)){ImGui::End();if(!open){doc.CancelImport();refresh=false;Persist();}return;}
    ImGui::PushID(this);
    MeasurementImportPanel panel(3);
    if(!panel.Begin()){ImGui::PopID();ImGui::End();return;}
    // Keeps the viewed result alive while controls below reopen or reset the preview this frame.
    [[maybe_unused]] const auto shown=lastPreview;const auto* current=Current();
    try {
        if(RenderImportProfiles(recipe,doc.importPresets,selectedPreset,message))Changed();
        if(!doc.ImportRecipeHistory().empty() && ImGui::CollapsingHeader("Accepted recipe history")) {
            const auto selectedFingerprint=pl::importRecipeFingerprint(recipe);
            for(const auto& [fingerprint,accepted]:doc.ImportRecipeHistory()){ImGui::PushID(fingerprint.c_str());
                if(ImGui::Selectable((accepted->name+" @ "+accepted->version).c_str(),selectedFingerprint==fingerprint)){recipe=*accepted;selectedPreset=doc.importPresets.contains(recipe.name)?recipe.name:"";Changed();}
                if(ImGui::IsItemHovered())ImGui::SetTooltip("%s\nSelect to inspect/reuse; loading does not grant Python trust.",fingerprint.c_str());ImGui::PopID();
            }
        }
    } catch(const std::exception& e){message=e.what();}
    if(ImGui::BeginTabBar("import.tabs")) {
        const int requested=requestTab;requestTab=-1;
        for(int t=0;t<TabCount;++t) {
            // Badges are text, not colour: errors, unrun script edits, stale or running preview.
            std::string label=tabNames[t];
            if(errors[t])label+=" (!"+std::to_string(errors[t])+")";
            if(scriptPending[t])label+=" (script edited)";
            else if(stale && staleTab==t)label+=running?" (running)":" (stale)";
            label+="###import.tab.";label+=tabIds[t];
            if(!ImGui::BeginTabItem(label.c_str(),nullptr,requested==t?ImGuiTabItemFlags_SetSelected:0))continue;
            // Switching tabs only records the tab; it never starts a job.
            if(tab!=t && requested<0){tab=t;Persist();}
            if(ImGui::BeginChild("tab-body")) {
                try {
                    if(t==Source)RenderSource(current,running);else if(t==Format)RenderFormat(current);else if(t==Columns)RenderColumns(current);
                    else if(t==Variables)RenderVariables(current);else RenderTarget(current);
                } catch(const std::exception& e){message=e.what();}
            }
            ImGui::EndChild();ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    panel.Preview();
    try{RenderPreview(Current(),running);}catch(const std::exception& e){message=e.what();}
    panel.Footer();
    try{RenderFooter();}catch(const std::exception& e){message=e.what();ImGui::TextWrapped("%s",message.c_str());}
    ImGui::PopID();ImGui::End();
    if(!open){doc.CancelImport();refresh=false;Persist();}
}
}
