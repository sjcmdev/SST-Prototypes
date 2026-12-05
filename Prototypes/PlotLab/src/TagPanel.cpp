#include "TagPanel.hpp"
#include "Core/Platform/NativeFileDialog.hpp"
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <imgui.h>
#include <algorithm>
#include <set>

namespace SST::Prototypes::PlotLab {
namespace w=sst::ui::widgets;
namespace {
bool SelectText(const std::string& text,bool selected=false) {
    const auto position=ImGui::GetCursorScreenPos();const bool clicked=ImGui::Selectable("##tag",selected);
    ImGui::GetWindowDrawList()->AddText(position,ImGui::GetColorU32(ImGuiCol_Text),text.c_str());return clicked;
}
}
void TagPanel::Open(pl::Id id) {
    target=id;open=true;preview.reset();selected.clear();name.clear();text.clear();unit.clear();useAs.clear();ask.clear();error.clear();numeric=suppressed=false;
    auto source=id;const auto& p=*doc.project;
    if(const auto* curve=std::get_if<pl::Plot>(&p.object(source).data))source=curve->y?curve->y:curve->worksheet;
    if(std::holds_alternative<pl::Column>(p.object(source).data))source=p.object(source).parent;
    if(const auto* sheet=std::get_if<pl::Worksheet>(&p.object(source).data)) {
        std::set<std::filesystem::path> files;
        for(const auto& link:sheet->importLinks)files.insert(std::filesystem::u8path(link.path).parent_path()/"tags.yaml");
        if(files.size()==1 && std::filesystem::is_regular_file(*files.begin()))try{preview=PreviewTagsYaml(p,target,*files.begin());}catch(const std::exception& e){error=e.what();}
    }
}
void TagPanel::Apply(pl::TagEdit edit) {
    const auto result=doc.TagCommand(std::move(edit));
    if(result.error)throw std::runtime_error(result.message);
    preview.reset();
}
void TagPanel::Select(const std::string& key) {
    selected=name=key;rename=key;const auto value=pl::resolveTag(*doc.project,target,key);
    unit=value.field.units;suppressed=value.state==pl::TagState::Suppressed;
    numeric=value.field.value && std::holds_alternative<double>(*value.field.value);
    if(numeric)number=std::get<double>(*value.field.value);else text=pl::tagText(value);
    useAs.clear();ask.clear();if(const auto* d=pl::tagDefinition(*doc.project,key)){useAs=d->useAs;ask=d->ask;}
}
void TagPanel::Render() {
    if(!open)return;
    if(!doc.project->objects().contains(target)){open=false;return;}
    ImGui::SetNextWindowSize({720,560},ImGuiCond_FirstUseEver);
    if(!ImGui::Begin("Tags###PlotLabTags",&open)){ImGui::End();return;}
    auto& p=*doc.project;
    auto attempt=[&](auto action){try{action();error.clear();}catch(const std::exception& e){error=e.what();}};
    ImGui::Text("Object: %s",p.object(target).name.c_str());
    if(ImGui::BeginTable("##tags",3,ImGuiTableFlags_Borders|ImGuiTableFlags_RowBg|ImGuiTableFlags_ScrollY,{0,180})) {
        ImGui::TableSetupColumn("Tag",ImGuiTableColumnFlags_WidthFixed,160);ImGui::TableSetupColumn("Value");ImGui::TableSetupColumn("Origin / state");ImGui::TableHeadersRow();
        int rowId=0;
        for(const auto& key:pl::tagNames(p,target)) {
            const auto value=pl::resolveTag(p,target,key);ImGui::PushID(rowId++);ImGui::TableNextRow();ImGui::TableSetColumnIndex(0);
            if(SelectText(key,selected==key))Select(key);
            ImGui::TableSetColumnIndex(1);const auto display=pl::tagText(value,true);
            if(value.inherited)ImGui::TextDisabled("%s",display.c_str());else ImGui::TextUnformatted(display.c_str());
            ImGui::TableSetColumnIndex(2);const char* states[]={"Resolved","Missing","Conflict","Unknown unit","Stops inheritance","Invalid type"};
            ImGui::Text("%s%s",value.inherited?"Inherited / ":value.field.manual?"Own / manual / ":"Own / ",states[static_cast<unsigned>(value.state)]);
            if(ImGui::IsItemHovered()) {
                ImGui::BeginTooltip();if(value.owner)ImGui::Text("Object: %s",p.object(value.owner).name.c_str());if(value.source)ImGui::Text("Source ID: %llu",static_cast<unsigned long long>(value.source));
                for(const auto& c:value.field.candidates)ImGui::Text("%s: %s",c.rule.c_str(),c.location.c_str());
                ImGui::TextUnformatted(value.field.resolution.c_str());ImGui::EndTooltip();
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    w::Text("Tag name",&name,0,"Any tag name; calculations use use_as from its definition.");
    for(const auto& similar:pl::similarTagNames(p,name))ImGui::TextColored({1,.65f,.2f,1},"Similar name: %s",similar.c_str());
    w::Checkbox("Stop inheritance (null)",&suppressed,"A null keeps parent values from returning on re-import.");
    ImGui::BeginDisabled(suppressed);
    w::Checkbox("Numeric value",&numeric,"Leave identifiers such as 001 as text.");
    if(numeric)w::Double(("Value"+(unit.empty()?"":" ("+unit+")")).c_str(),&number,1,"%.8g","Drag; Ctrl+click for exact typing.");else w::Text("Value",&text);
    w::Text("Unit",&unit,0,"Unknown units are preserved; calculations that need them report Unknown unit.");
    if(w::BeginCombo("Existing values","Choose...")) {
        int rowId=0;
        for(const auto& value:pl::tagSuggestions(p,name)) {
            ImGui::PushID(rowId++);
            pl::ResolvedTag item;item.state=pl::TagState::Resolved;item.field.value=value;
            const auto label=pl::tagText(item);if(SelectText(label)){numeric=std::holds_alternative<double>(value);if(numeric)number=std::get<double>(value);else text=std::get<std::string>(value);}ImGui::PopID();
        }
        w::EndCombo();
    }
    ImGui::EndDisabled();
    if(!numeric && !text.empty())for(const auto& similar:pl::similarTagValues(p,name,text))ImGui::TextColored({1,.65f,.2f,1},"Similar existing value: %s",similar.c_str());
    if(ImGui::Button("Apply value"))attempt([&]{
        pl::TagEdit edit;edit.target=target;auto f=pl::resolveTag(p,target,name).field;f.name=name;f.units=unit;f.manual=true;f.suppressed=suppressed;
        f.value=suppressed?std::optional<pl::MetadataValue>{}:std::optional<pl::MetadataValue>{numeric?pl::MetadataValue{number}:pl::MetadataValue{text}};
        f.status=f.value?pl::MetadataStatus::Confirmed:pl::MetadataStatus::Missing;f.resolution="Manual tag editor";
        if(f.value)f.candidates.push_back({*f.value,"manual","project object "+std::to_string(target),pl::MetadataSource::Manual});
        edit.fields.push_back(std::move(f));Apply(std::move(edit));Select(name);
    });
    ImGui::SameLine();if(ImGui::Button("Undo"))attempt([&]{const auto result=doc.undo->Undo();if(!result)throw std::runtime_error(result.Error().technicalDetails);});
    if(ImGui::CollapsingHeader("Definition / project rename")) {
        w::Text("Use as",&useAs,0,"Physical role, for example temperature or area; independent of the tag name.");w::Text("Ask",&ask,0,"When to ask for this tag, as declared in the tag set.");
        if(ImGui::Button("Add definition"))attempt([&]{pl::TagEdit edit;edit.target=target;edit.definitions.push_back({{},name,unit,useAs,ask,{}});Apply(std::move(edit));});
        w::Text("New name",&rename);if(ImGui::Button("Rename in project"))attempt([&]{pl::TagEdit edit;edit.target=target;edit.rename={{selected,rename}};Apply(std::move(edit));Select(rename);});
    }
    if(std::holds_alternative<pl::Plot>(p.object(target).data)) {
        w::Text("Legend pattern",&legendPattern,0,"Use {tag name} to read the live source tag.");
        if(ImGui::Button("Apply legend"))attempt([&]{pl::TagEdit edit;edit.target=target;edit.legendPattern=legendPattern;Apply(std::move(edit));});
    }
    ImGui::Separator();
    if(ImGui::Button("Preview tags.yaml..."))attempt([&]{const auto path=OpenFileDialog({"Tags YAML","yaml,yml"});if(path)preview=PreviewTagsYaml(p,target,*path);});
    ImGui::SameLine();if(ImGui::Button("Preview current tags"))attempt([&]{preview=PreviewCurrentTags(p,target);});
    ImGui::SameLine();ImGui::BeginDisabled(!preview.has_value());
    if(ImGui::Button("Save as tags.yaml..."))attempt([&]{const auto path=SaveFileDialog({"Tags YAML","yaml"},"tags.yaml");if(path)SaveTagsYaml(*preview,*path);});
    ImGui::EndDisabled();
    if(preview) {
        ImGui::Text("Preview: %s",Path(preview->path.filename()).Utf8().c_str());
        if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",Path(preview->path).Utf8().c_str());
        for(const auto& row:preview->rows) {
            const auto before=pl::tagText(row.before,true),after=pl::tagText(row.after,true);
            ImGui::Text("%s: %s -> %s%s",row.after.field.name.c_str(),before.c_str(),after.c_str(),row.after.field.manual?" (manual value retained)":row.after.field.suppressed?" (null)":"");
            for(const auto& c:row.after.field.candidates){ImGui::TextDisabled("  %s: %s",c.rule.c_str(),Path(std::filesystem::u8path(c.location).filename()).Utf8().c_str());if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",c.location.c_str());}
        }
        if(ImGui::Button("Apply tags.yaml"))attempt([&]{if(preview->project!=p.id() || preview->revision!=p.revision())throw std::invalid_argument("Preview is stale; preview tags.yaml again");auto edit=preview->edit;Apply(std::move(edit));});
    }
    if(!error.empty())ImGui::TextWrapped("%s",error.c_str());
    ImGui::End();
}
}
