#include "Library/LibraryUi.hpp"
#include "Panel.hpp"
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <imgui_internal.h>

namespace SST::ScapsLab::Library {
namespace {
namespace widgets=sst::ui::widgets;
void Send(Workflow& w,Request r){const auto reply=w.Exec(Cmd::LibraryOperation::Make(std::move(r)));if(!reply.value("ok",false))w.library.message=reply.at("error").at("message").get<std::string>();}
bool Combo(const char* label,std::string& value,const std::vector<std::string>& choices){bool changed=false;widgets::BeginLabelledRow(label);if(ImGui::BeginCombo("##value",value.empty()?"All":value.c_str())){for(const auto& item:choices)if(ImGui::Selectable(item.empty()?"All":item.c_str(),item==value)){value=item;changed=true;}ImGui::EndCombo();}widgets::EndLabelledRow();return changed;}
void Stack(const Payload& payload){
    const auto* device=std::get_if<Device>(&payload);const auto* layer=std::get_if<Layer>(&payload);if(!device && !layer)return;
    if(ImGui::BeginTable("Stack preview",5,ImGuiTableFlags_BordersInnerV)){
        for(const auto* label:{"Layer","Thickness [nm]","Nd [cm^-3]","Na [cm^-3]","Eg [eV]"})ImGui::TableSetupColumn(label);ImGui::TableHeadersRow();
        const auto row=[&](const scaps_core::ProjectLayer& l,const std::vector<std::string>& missing){
            ImGui::TableNextRow();ImGui::TableNextColumn();ImGui::TextUnformatted(l.name.c_str());
            for(const auto& [path,value]:std::initializer_list<std::pair<const char*,double>>{{"thickness_m",l.thickness_m*1e9},{"doping.Nd_m3",l.Nd_m3*1e-6},{"doping.Na_m3",l.Na_m3*1e-6},{"material.Eg_eV",l.material.Eg_eV}}){ImGui::TableNextColumn();if(std::find(missing.begin(),missing.end(),path)!=missing.end())ImGui::TextColored({1,.65f,.2f,1},"missing");else ImGui::Text("%.5g",value);}
        };
        if(layer)row(layer->value,layer->missingParameters);
        if(device)for(std::size_t i=0;i<device->value.layers.size();++i){std::vector<std::string> missing;if(device->snapshot)for(const auto& g:device->snapshot->parameterGaps)if(!g.accepted && g.layerId==device->snapshot->layers[i].id)missing.push_back(g.path);row(device->value.layers[i],missing);}
        ImGui::EndTable();
    }
    if((layer && !layer->missingParameters.empty()) || (device && device->snapshot && std::any_of(device->snapshot->parameterGaps.begin(),device->snapshot->parameterGaps.end(),[](const auto& g){return !g.accepted;})))ImGui::TextColored({1,.65f,.2f,1},"Incomplete: missing parameters (resolve in Layers)");
}
void ContactEditor(const char* label,scaps_core::ProjectContact& c){
    ImGui::PushID(label);widgets::BeginLabelledRow((std::string(label)+" flat band").c_str());bool flat=c.flat_band.value_or(false);if(ImGui::Checkbox("##flat",&flat))c.flat_band=flat;widgets::EndLabelledRow();
    if(!flat){widgets::BeginLabelledRow("Work function [eV]");DrawBoundValue("##phi",c.phi_m_eV,"phi_m_eV");widgets::EndLabelledRow();}
    for(auto [name,value]:{std::pair{"Sn",&c.Sn_mps},std::pair{"Sp",&c.Sp_mps}}){ImGui::PushID(name);bool infinite=std::isinf(*value);widgets::BeginLabelledRow((std::string(name)+" infinite").c_str());if(ImGui::Checkbox("##infinite",&infinite))*value=infinite?INFINITY:1e5;widgets::EndLabelledRow();if(!infinite){widgets::BeginLabelledRow((std::string(name)+" [m/s]").c_str());DrawBoundValue("##speed",*value,std::string(name)=="Sn"?"Sn_m_s":"Sp_m_s");widgets::EndLabelledRow();}ImGui::PopID();}ImGui::PopID();
}
struct Picker {
    std::string search,tag,scope,library="sst-examples",item="device-template-4",name="Composed device",destination="user",saveName,tags,description;
    bool compose=false;
    std::vector<Assets::Reference> layers;
    scaps_core::ProjectContact left,right;
};
}
void DrawDevicePicker(Workflow& w){
    static Picker p;
    const auto prefill=[&]{const auto c=w.library.state->libraries.find(p.destination);if(c==w.library.state->libraries.end())return;for(const auto& [id,h]:c->second.catalog.Items())if(h.back()->meta.name==p.saveName && std::holds_alternative<Device>(*h.back()->payload)){p.tags.clear();for(const auto& tag:h.back()->meta.tags){if(!p.tags.empty())p.tags+=", ";p.tags+=tag;}p.description=h.back()->meta.description;break;}};
    if(w.openDevicePicker){w.openDevicePicker=false;p.layers.clear();ImGui::OpenPopup("New device###device-picker");}
    if(w.openSaveDevice){w.openSaveDevice=false;p.saveName=w.Current().name;p.description=w.Current().description;p.tags.clear();for(const auto& tag:w.Current().draft->classification.tags){if(!p.tags.empty())p.tags+=", ";p.tags+=tag;}prefill();ImGui::OpenPopup("Save device to library###device-save");}
    ImGui::SetNextWindowSize({760,p.compose?650.f:470.f},ImGuiCond_Appearing);
    if(ImGui::BeginPopupModal("New device###device-picker",nullptr,ImGuiWindowFlags_NoSavedSettings)){
        std::string mode=p.compose?"Compose from layers":"Device templates";if(Combo("Source",mode,{"Device templates","Compose from layers"})){p.compose=mode=="Compose from layers";ImGui::SetWindowSize({ImGui::GetWindowSize().x,p.compose?650.f:470.f});const auto center=ImGui::GetMainViewport()->GetCenter();ImGui::SetWindowPos({center.x-ImGui::GetWindowSize().x*.5f,center.y-(p.compose?650.f:470.f)*.5f});}
        widgets::Text("Search",&p.search);std::vector<std::string> tags{""},libraries{""};
        for(const auto& [id,m]:w.library.state->libraries){libraries.push_back(id);for(const auto& [key,h]:m.catalog.Items())if((p.compose && std::holds_alternative<Layer>(*h.back()->payload)) || (!p.compose && std::holds_alternative<Device>(*h.back()->payload)))for(const auto& t:h.back()->meta.tags)if(std::find(tags.begin(),tags.end(),t)==tags.end())tags.push_back(t);}
        Combo("Library",p.scope,libraries);Combo("Tag",p.tag,tags);
        ImGui::BeginChild("Picker items",{0,140},ImGuiChildFlags_Borders);
        RevisionRef selected;
        for(const auto& [id,m]:w.library.state->libraries){if(!p.scope.empty() && p.scope!=id)continue;for(const auto& r:m.catalog.Search({p.search,"",p.tag})){
            if(p.compose?!std::holds_alternative<Layer>(*r->payload):!std::holds_alternative<Device>(*r->payload))continue;
            const auto key=id+"/"+r->meta.id;ImGui::PushID(key.c_str());const auto label=r->meta.name+"  ["+m.catalog.name+", v"+std::to_string(r->version)+"]";
            if(ImGui::Selectable(label.c_str(),p.library==id && p.item==r->meta.id)){p.library=id;p.item=r->meta.id;}
            if(p.library==id && p.item==r->meta.id)selected=r;ImGui::PopID();
        }}ImGui::EndChild();
        if(selected){ImGui::TextWrapped("%s",selected->meta.description.c_str());Stack(*selected->payload);}
        if(p.compose){
            ImGui::BeginDisabled(!selected || p.layers.size()>=100);if(ImGui::Button("Add layer"))p.layers.push_back({p.library,p.item,selected->version});ImGui::EndDisabled();
            ImGui::BeginChild("Ordered layers",{0,90},ImGuiChildFlags_Borders);
            for(std::size_t i=0;i<p.layers.size();++i){ImGui::PushID(int(i));const auto& ref=p.layers[i];ImGui::Text("%zu. %s (v%u)",i+1,ref.itemId.c_str(),ref.version);ImGui::SameLine();bool removed=false;
                if(ImGui::SmallButton("Up") && i>0)std::swap(p.layers[i],p.layers[i-1]);ImGui::SameLine();if(ImGui::SmallButton("Down") && i+1<p.layers.size())std::swap(p.layers[i],p.layers[i+1]);ImGui::SameLine();if(ImGui::SmallButton("Remove")){p.layers.erase(p.layers.begin()+i);removed=true;}ImGui::PopID();if(removed)break;
            }ImGui::EndChild();widgets::Text("Name",&p.name);
            if(ImGui::CollapsingHeader("Contacts")){ContactEditor("Left contact",p.left);ContactEditor("Right contact",p.right);}
        }
        ImGui::BeginDisabled(w.Pending() || (p.compose?p.layers.empty():!selected));
        if(ImGui::Button("Create device")){Request r;r.action=p.compose?Action::ComposeDevice:Action::NewDevice;r.libraryId=p.library;r.itemId=p.item;r.version=selected?selected->version:0;r.layers=p.layers;r.metadata.name=p.name;r.leftContact=p.left;r.rightContact=p.right;Send(w,std::move(r));ImGui::CloseCurrentPopup();}ImGui::EndDisabled();
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Choose a template or add layers. Values and pinned provenance are copied into the project; no automatic updates.");
        ImGui::SameLine();if(ImGui::Button("Cancel"))ImGui::CloseCurrentPopup();ImGui::EndPopup();
    }
    ImGui::SetNextWindowSize({540,0},ImGuiCond_Appearing);
    if(ImGui::BeginPopupModal("Save device to library###device-save",nullptr,ImGuiWindowFlags_AlwaysAutoResize|ImGuiWindowFlags_NoSavedSettings)){
        std::vector<std::string> destinations;for(const auto& [id,m]:w.library.state->libraries)if(!m.catalog.ReadOnly())destinations.push_back(id);
        Combo("Library",p.destination,destinations);if(widgets::Text("Name",&p.saveName))prefill();widgets::Text("Tags (comma separated)",&p.tags);widgets::Text("Description",&p.description);
        ImGui::TextWrapped("The same name creates a new revision. Contacts, illumination, interfaces, defects, classification and layer provenance are retained.");
        ImGui::BeginDisabled(w.Pending() || p.saveName.empty());if(ImGui::Button("Save device")){Request r;r.action=Action::SaveDevice;r.libraryId=p.destination;r.metadata.name=p.saveName;r.metadata.description=p.description;std::size_t start=0;
            while(start<p.tags.size()){const auto end=p.tags.find(',',start);auto tag=p.tags.substr(start,end==p.tags.npos?p.tags.npos:end-start);const auto first=tag.find_first_not_of(" \t"),last=tag.find_last_not_of(" \t");if(first!=tag.npos)r.metadata.tags.push_back(tag.substr(first,last-first+1));if(end==p.tags.npos)break;start=end+1;}
            Send(w,std::move(r));ImGui::CloseCurrentPopup();}ImGui::EndDisabled();ImGui::SameLine();if(ImGui::Button("Cancel"))ImGui::CloseCurrentPopup();ImGui::EndPopup();
    }
}
void DrawDeviceUpdates(Workflow& w){
    bool changed=false;for(const auto& use:w.Current().draft->assetUses){const auto c=w.library.state->libraries.find(use.source.libraryId);if(c!=w.library.state->libraries.end() && UpdateAvailable(use,c->second.catalog))changed=true;}
    if(!changed)return;
    ImGui::TextColored({1,.75f,.2f,1},"A newer library revision exists");
    if(ImGui::Button("Compare revisions")){Request r;r.action=Action::Compare;for(const auto& use:w.Current().draft->assetUses){const auto c=w.library.state->libraries.find(use.source.libraryId);if(c!=w.library.state->libraries.end() && UpdateAvailable(use,c->second.catalog))r.layers.push_back(use.source);}w.library.comparison.clear();Send(w,std::move(r));ImGui::OpenPopup("Compare device revisions");}
    if(ImGui::BeginPopupModal("Compare device revisions",nullptr,ImGuiWindowFlags_AlwaysAutoResize)){
        for(const auto& use:w.Current().draft->assetUses){const auto c=w.library.state->libraries.find(use.source.libraryId);if(c==w.library.state->libraries.end() || !UpdateAvailable(use,c->second.catalog))continue;
            const auto latest=c->second.catalog.Find(use.source.itemId);ImGui::Text("%s: v%u -> v%u",latest->meta.name.c_str(),use.source.version,latest->version);

        }
        for(const auto& d:w.library.comparison)if(d.beforeText.empty() && d.afterText.empty())ImGui::Text("%s: %.6g -> %.6g %s",d.path.c_str(),d.before,d.after,d.unit.c_str());else ImGui::TextWrapped("%s: %s -> %s",d.path.c_str(),d.beforeText.c_str(),d.afterText.c_str());
        if(w.library.Busy())ImGui::TextUnformatted("Comparing revisions...");else if(!w.library.errorCode.empty())ImGui::TextWrapped("%s",w.library.message.c_str());
        ImGui::TextWrapped("Applying replaces asset values, including local edits. Undo restores the previous device.");
        ImGui::BeginDisabled(w.Pending() || !w.library.errorCode.empty());if(ImGui::Button("Apply compared revisions")){Request r;r.action=Action::Refresh;Send(w,std::move(r));ImGui::CloseCurrentPopup();}ImGui::EndDisabled();ImGui::SameLine();if(ImGui::Button("Keep current device"))ImGui::CloseCurrentPopup();ImGui::EndPopup();
    }
}
}
