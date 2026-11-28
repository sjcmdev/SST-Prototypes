#pragma once
#include "Domain/ProjectDraft.hpp"
#include <imgui.h>
#include <algorithm>
#include <cstdio>
#include <sst/ui/Widgets/LabelledControls.hpp>

namespace SST::ScapsLab {
inline void DeviceIcon(const std::string& type) {
    const float h=ImGui::GetFontSize(),w=h*1.3f;const auto p=ImGui::GetCursorScreenPos();
    ImGui::Dummy({w,h});auto* d=ImGui::GetWindowDrawList();const auto c=ImGui::GetColorU32(ImGuiCol_Text);const float y=p.y+h*.5f;
    d->AddLine({p.x,y},{p.x+w*.3f,y},c,1.5f);d->AddLine({p.x+w*.7f,y},{p.x+w,y},c,1.5f);
    if(type.starts_with("bjt_") || type.starts_with("mosfet_") || type=="cmos"){
        d->AddLine({p.x+w*.4f,p.y+h*.15f},{p.x+w*.4f,p.y+h*.85f},c,1.5f);
        d->AddLine({p.x+w*.45f,y},{p.x+w*.8f,p.y+h*.15f},c,1.5f);d->AddLine({p.x+w*.45f,y},{p.x+w*.8f,p.y+h*.85f},c,1.5f);
        const bool ptype=type=="bjt_pnp" || type=="mosfet_pmos";const float x=p.x+w*(ptype?.5f:.7f);
        d->AddTriangleFilled({x,p.y+h*.63f},{x+w*.15f,p.y+h*.7f},{x,p.y+h*.78f},c);
        if(type.starts_with("mosfet_") || type=="cmos")d->AddLine({p.x+w*.3f,p.y+h*.2f},{p.x+w*.3f,p.y+h*.8f},c,1);
    }
    else if(type=="mis_mos_capacitor"){for(float x:{.4f,.6f})d->AddLine({p.x+w*x,p.y+h*.15f},{p.x+w*x,p.y+h*.85f},c,1.5f);}
    else if(type=="memristor"){d->AddRect({p.x+w*.3f,p.y+h*.2f},{p.x+w*.7f,p.y+h*.8f},c,0,0,1.5f);d->AddLine({p.x+w*.4f,p.y+h*.7f},{p.x+w*.6f,p.y+h*.3f},c,1.5f);}
    else {d->AddTriangle({p.x+w*.3f,p.y+h*.15f},{p.x+w*.3f,p.y+h*.85f},{p.x+w*.7f,y},c,1.5f);d->AddLine({p.x+w*.7f,p.y+h*.15f},{p.x+w*.7f,p.y+h*.85f},c,1.5f);if(type=="schottky_diode")d->AddLine({p.x+w*.7f,p.y+h*.15f},{p.x+w*.85f,p.y+h*.15f},c,1.5f);}
    if(type=="pv_cell" || type=="led" || type=="photodetector")for(float shift:{0.f,h*.25f}){const bool emits=type=="led";const ImVec2 a{p.x+w*.65f+shift,p.y+h*.2f},b{p.x+w*.9f+shift,p.y-h*.05f};d->AddLine(a,b,c,1);const auto tip=emits?b:a;d->AddLine(tip,{tip.x-(emits?h*.12f:-h*.12f),tip.y},c,1);}
    if(type=="tandem")d->AddLine({p.x+w*.5f,p.y+h*.15f},{p.x+w*.5f,p.y+h*.85f},c,1.5f);
    if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",type.c_str());
}
inline void DeviceTags(const std::vector<std::string>& tags) {
    for(const auto& tag:tags){ImGui::SameLine();const auto p=ImGui::GetCursorScreenPos();const auto size=ImGui::CalcTextSize(tag.c_str());ImGui::GetWindowDrawList()->AddRectFilled({p.x-2,p.y-1},{p.x+size.x+2,p.y+size.y+1},ImGui::ColorConvertFloat4ToU32(ImColor::HSV(float(std::hash<std::string>{}(tag)%360)/360.f,.45f,.55f,.45f)),3);ImGui::TextUnformatted(tag.c_str());}
}
inline bool DeviceProperties(DeviceClassification& c,const scaps_core::DeviceProject& p) {
    namespace widgets=sst::ui::widgets;bool changed=false;
    widgets::BeginLabelledRow("Device type");const auto label=c.type.empty()?SuggestedDeviceType(p)+" (suggested)":c.type;
    if(ImGui::BeginCombo("##device-type",label.c_str())){if(ImGui::Selectable("Suggest from structure",c.type.empty())){c.type.clear();changed=true;}for(const auto* type:DeviceTypes)if(ImGui::Selectable(type,c.type==type)){c.type=type;changed=true;}ImGui::EndCombo();}widgets::EndLabelledRow();
    if(Requires2D(c))ImGui::TextWrapped("Requires 2D — not simulatable in ScapsLab");
    widgets::BeginLabelledRow("Tags");std::string joined;for(const auto& tag:c.tags){if(!joined.empty())joined+=", ";joined+=tag;}char text[4096];std::snprintf(text,sizeof(text),"%s",joined.c_str());
    if(ImGui::InputText("##tags",text,sizeof(text),ImGuiInputTextFlags_EnterReturnsTrue)){std::vector<std::string> tags;std::string input=text;std::size_t start=0;while(start<input.size()){const auto end=input.find(',',start);auto tag=input.substr(start,end-start);const auto first=tag.find_first_not_of(" \t"),last=tag.find_last_not_of(" \t");if(first!=std::string::npos){tag=tag.substr(first,last-first+1);if(std::find(tags.begin(),tags.end(),tag)==tags.end() && tag.size()<=128)tags.push_back(tag);}if(end==std::string::npos)break;start=end+1;}c.tags=std::move(tags);changed=true;}
    if(ImGui::IsItemHovered())ImGui::SetTooltip("Comma-separated tags; Enter applies. Select suggestions below.");widgets::EndLabelledRow();
    widgets::BeginLabelledRow("Add tag");if(ImGui::BeginCombo("##tag-suggestions","Choose or type above")){static char search[128]{};ImGui::InputTextWithHint("##search","Find tag",search,sizeof(search));for(const auto* tag:{"c-Si","a-Si:H","CIGS","CdTe","CZTS","perovskite","OPV","III-V","Sb2Se3","homojunction","heterojunction","substrate","superstrate","literature replica","measurement fit","example","validation"})if(Assets::Fold(tag).find(Assets::Fold(search))!=std::string::npos && std::find(c.tags.begin(),c.tags.end(),tag)==c.tags.end())if(ImGui::Selectable(tag)){c.tags.emplace_back(tag);changed=true;}ImGui::EndCombo();}widgets::EndLabelledRow();return changed;
}
}
