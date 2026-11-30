#include "Core/dspch.hpp"
#include "Core/Presentation/PlotStack.hpp"
namespace SST {
PlotPaneStack::PlotPaneStack(PlotStackView& state,const char* id,int panes,bool& changed,float initialSplit,bool leadingControls):view(state),dirty(changed),count(panes),controls(leadingControls) {
    ImGui::PushID(id);
    if(count==0){controls=true;ImGui::BeginChild("controls",{0,0});return;}
    if(count>1 && ImGui::SmallButton(view.horizontal?"Plots: side by side":"Plots: stacked")){view.horizontal=!view.horizontal;dirty=true;}
    if(view.weights.size()!=std::size_t(count)) {
        view.weights.assign(count,1.f/count);
        if(count==2)view.weights={initialSplit,1-initialSplit};
    }
    if(controls) {
        controlsMaximum=std::max(48.f,ImGui::GetContentRegionAvail().y-96.f);
        ImGui::SetNextWindowSizeConstraints({0,0},{FLT_MAX,controlsMaximum});
        ImGui::BeginChild("controls",{0,view.controlsHeight>0?std::clamp(view.controlsHeight,48.f,controlsMaximum):0},view.controlsHeight>0?ImGuiChildFlags_None:ImGuiChildFlags_AutoResizeY|ImGuiChildFlags_AlwaysAutoResize);
    }else BeginPlots();
}
void PlotPaneStack::BeginPlots() {
    available=ImGui::GetContentRegionAvail();
    available.y=std::max(1.f,available.y);
    fullHeight=available.y;
    if(view.square) {
        const float gap=8+2*ImGui::GetStyle().ItemSpacing.y;
        available.y=std::min(available.y,view.horizontal?available.x/float(count):available.x*float(count)+gap*float(count-1));
    }
    extent=std::max(1.f,(view.horizontal?available.x:available.y)-float(count-1)*(8+2*(view.horizontal?ImGui::GetStyle().ItemSpacing.x:ImGui::GetStyle().ItemSpacing.y)));
    if(count>1){double total=0;for(float weight:view.weights)total+=weight;for(auto& weight:view.weights)weight=float(weight/total);}
    const float minimum=std::min(64.f/extent,.5f/count);
    float deficit=0,slack=0;
    for(float weight:view.weights){deficit+=std::max(0.f,minimum-weight);slack+=std::max(0.f,weight-minimum);}
    if(deficit>0 && slack>0)for(auto& weight:view.weights)weight=weight<minimum?minimum:weight-deficit*(weight-minimum)/slack;
    BeginPane();
}
void PlotPaneStack::BeginPane() {
    ImGui::PushID(index);
    ImGui::BeginChild("pane",view.horizontal?ImVec2(std::max(1.f,extent*view.weights[index]),available.y):ImVec2(available.x,std::max(1.f,extent*view.weights[index])));
}
void PlotPaneStack::Next() {
    if(controls) {
        controlsSize=ImGui::GetWindowSize().y;
        ImGui::EndChild();
        ImGui::InvisibleButton("controls split",{ImGui::GetContentRegionAvail().x,8});
        if(ImGui::IsItemHovered() || ImGui::IsItemActive())ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        if(ImGui::IsItemActive() && !ImGui::IsItemActivated()) {
            const float next=std::clamp(controlsSize+ImGui::GetIO().MouseDelta.y,48.f,controlsMaximum);
            if(next!=view.controlsHeight){view.controlsHeight=next;dirty=true;}
        }
        ImGui::GetWindowDrawList()->AddRectFilled(ImGui::GetItemRectMin(),ImGui::GetItemRectMax(),ImGui::GetColorU32(ImGui::IsItemHovered()?ImGuiCol_SeparatorHovered:ImGuiCol_Separator));
        controls=false;BeginPlots();return;
    }
    ImGui::EndChild();ImGui::PopID();
    if(view.horizontal)ImGui::SameLine();
    ImGui::PushID(index);
    ImGui::InvisibleButton("split",view.horizontal?ImVec2(8,available.y):ImVec2(available.x,8));
    if(ImGui::IsItemHovered() || ImGui::IsItemActive())ImGui::SetMouseCursor(view.horizontal?ImGuiMouseCursor_ResizeEW:ImGuiMouseCursor_ResizeNS);
    if(ImGui::IsItemActive() && !ImGui::IsItemActivated()) {
        const float sum=view.weights[index]+view.weights[index+1],minimum=std::min(64.f/extent,sum*.25f);
        const float next=std::clamp(view.weights[index]+(view.horizontal?ImGui::GetIO().MouseDelta.x:ImGui::GetIO().MouseDelta.y)/extent,minimum,sum-minimum);
        if(next!=view.weights[index]){view.weights[index]=next;view.weights[index+1]=sum-next;view.square=false;dirty=true;}
    }
    const auto a=ImGui::GetItemRectMin(),b=ImGui::GetItemRectMax();
    ImGui::GetWindowDrawList()->AddRectFilled(a,b,ImGui::GetColorU32(ImGui::IsItemHovered()?ImGuiCol_SeparatorHovered:ImGuiCol_Separator));
    ImGui::PopID();if(view.horizontal)ImGui::SameLine();++index;BeginPane();
}
PlotPaneStack::~PlotPaneStack(){
    ImGui::EndChild();
    if(!controls) {
        ImGui::PopID();
        if(count==1) {
            ImGui::InvisibleButton("plot size",{available.x,8});
            if(ImGui::IsItemHovered() || ImGui::IsItemActive())ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
            if(ImGui::IsItemActive() && !ImGui::IsItemActivated()) {
                view.weights[0]=std::clamp((available.y*view.weights[0]+ImGui::GetIO().MouseDelta.y)/fullHeight,.05f,1.f);
                view.square=false;dirty=true;
            }
        }
    }
    ImGui::PopID();
}
}
