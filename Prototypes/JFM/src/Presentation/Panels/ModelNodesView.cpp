#include "Presentation/Panels/ModelNodesView.hpp"
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <algorithm>
#include <chrono>
#include <functional>
#include <set>

namespace SST::Prototypes::JFM {
using namespace sst::math::model;
namespace {
void tip(const char* s){if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("%s",s);}
const Node* find(const ModelDefinition& d,NodeId id){auto it=std::find_if(d.nodes.begin(),d.nodes.end(),[&](const auto& n){return n.id==id;});return it==d.nodes.end()?nullptr:&*it;}
}
int ModelNodesView::Canvas::Id(int kind,NodeId node,std::size_t pin) {
    auto [it,inserted]=ids.try_emplace({kind,node,pin},nextId);if(inserted)++nextId;return it->second;
}
ModelNodesView::ModelNodesView(Ref<JFMModelDocuments> m,Ref<JFMWorkspaceStore> s):models(std::move(m)),store(std::move(s)){}
ModelNodesView::~ModelNodesView(){FinishGesture();for(auto& [project,c]:canvases)if(c.context)ImNodes::DestroyContext(c.context);}
void ModelNodesView::FinishGesture() {
    if(!gesture)return;auto& s=models->Session(gestureProject);s.gesture=false;
    if(s.compiling||(s.preview&&s.preview->coarse))models->RefinePreview(gestureProject);gesture=0;
}
void ModelNodesView::AddMenu(const JFMModelDraft& draft,std::optional<JFMNodeEdit>& pending) {
    for(auto op:{Op::Constant,Op::Negate,Op::Add,Op::Subtract,Op::Multiply,Op::Divide,Op::Exp,Op::Expm1,Op::Log,Op::Log1p,Op::Sqrt,Op::Pow}) {
        Node n;n.op=op;if(ImGui::MenuItem(JFMNodeName(n))){JFMNodeEdit e;e.op=op;pending=e;}
    }
    if(ImGui::BeginMenu("Inputs")) {
        for(unsigned i=0;i<2;++i)if(ImGui::MenuItem(i?"T [K]":"V [V]")){JFMNodeEdit e;e.op=Op::Input;e.pin=i;pending=e;}ImGui::EndMenu();
    }
    if(ImGui::BeginMenu("Parameters")) {
        for(const auto& p:draft.parameters)if(ImGui::MenuItem((p.name+" ["+JFMUnitLabel(p.signature.unit)+"]").c_str())){JFMNodeEdit e;e.op=Op::Parameter;e.pin=std::uint32_t(p.id);pending=e;}
        ImGui::EndMenu();
    }
    if(ImGui::BeginMenu("Diode blocks")) {
        for(std::size_t i=0;i<JFMNodeCatalog().size();++i) {
            Node n;n.op=Op::Primitive;n.primitive=JFMNodeCatalog()[i].id;
            if(ImGui::MenuItem(JFMNodeName(n))){JFMNodeEdit e;e.action=JFMNodeAction::AddBlock;e.block=int(i);pending=e;}
        }ImGui::EndMenu();
    }
}
void ModelNodesView::Render(ProjectHandle project,JFMModelSession& session,bool readOnly) {
    const auto start=std::chrono::steady_clock::now();
    if(gesture&&gestureProject!=project)FinishGesture();
    auto& canvas=canvases[project];auto* previous=ImNodes::GetCurrentContext();
    if(!canvas.context)canvas.context=ImNodes::CreateContext();
    auto& selected=canvas.selected;
    ImNodes::SetCurrentContext(canvas.context);
    const auto& draft=*session.draft;const auto& graph=draft.authoredIR?*draft.authoredIR:draft.ir;
    const bool dirtyText=!draft.authoredIR&&draft.validRevision!=draft.revision;
    const bool disabled=readOnly||dirtyText;
    if(dirtyText)ImGui::TextDisabled("Resolve the formula or Undo before changing node semantics; layout remains editable.");
    std::optional<JFMNodeEdit> pending;std::vector<JFMNodeEdit> detach;std::optional<JFMModelDraft> next;bool layoutChanged=false;
    auto editLayout=[&]()->std::vector<JFMModelNodeLayout>& {if(!next)next=draft;return next->layout;};
    ImGui::BeginDisabled(disabled);
    if(ImGui::Button("Add node"))ImGui::OpenPopup("##add-node");tip("Add scalar operation, shared parameter or diode block");
    if(ImGui::BeginPopup("##add-node")){AddMenu(draft,pending);ImGui::EndPopup();}
    ImGui::SameLine();ImGui::TextUnformatted("Output [A]");ImGui::SameLine();ImGui::SetNextItemWidth(200);
    const auto output="Node "+std::to_string(std::uint32_t(graph.output));
    if(ImGui::BeginCombo("##output-node",output.c_str())) {
        for(const auto& n:graph.nodes)if(n.signature==graph.outputSignature) {
            const auto label=std::to_string(std::uint32_t(n.id))+" "+JFMNodeName(n);
            if(ImGui::Selectable(label.c_str(),n.id==graph.output)){JFMNodeEdit e;e.action=JFMNodeAction::Output;e.node=n.id;pending=e;}
        }ImGui::EndCombo();
    }tip("Choose the current output; the runtime validates its SI signature");
    ImGui::SameLine();ImGui::BeginDisabled(!selected);
    if(ImGui::Button("Remove selected")){JFMNodeEdit e;e.action=JFMNodeAction::Remove;e.node=*selected;pending=e;}
    tip("Select a node; disconnect its outgoing links and choose another output before removing it");ImGui::EndDisabled();ImGui::EndDisabled();
    ImGui::SameLine();ImGui::TextDisabled("%zu nodes | drag pins to connect",graph.nodes.size());
    const auto* diagnostic=session.nodeDiagnostic?&*session.nodeDiagnostic:
        (!dirtyText&&!session.compiling&&session.completion&&session.completion->diagnostic?&*session.completion->diagnostic:nullptr);
    if(ImGui::GetStyle().Colors[ImGuiCol_WindowBg].x>.5f)ImNodes::StyleColorsLight();else ImNodes::StyleColorsDark();
    auto& style=ImNodes::GetStyle();style.Colors[ImNodesCol_GridBackground]=ImGui::GetColorU32(ImGuiCol_FrameBg);
    style.Colors[ImNodesCol_NodeBackground]=ImGui::GetColorU32(ImGuiCol_WindowBg);
    style.Colors[ImNodesCol_TitleBar]=ImGui::GetColorU32(ImGuiCol_Header);
    style.Colors[ImNodesCol_TitleBarSelected]=ImGui::GetColorU32(ImGuiCol_HeaderActive);
    ImGui::BeginChild("##node-canvas",ImVec2(0,360),ImGuiChildFlags_Borders,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
    ImNodes::BeginNodeEditor();
#ifdef SST_GUI_TESTS
    pinPositions.clear();titlePositions.clear();
#endif
    std::map<NodeId,int> depths;std::set<NodeId> visiting;
    std::function<int(NodeId)> depth=[&](NodeId id) {
        if(auto it=depths.find(id);it!=depths.end())return it->second;
        if(!visiting.insert(id).second)return 0;int value=0;
        if(auto* n=find(graph,id))for(auto operand:n->operands)if(find(graph,operand))value=std::max(value,1+depth(operand));
        visiting.erase(id);return depths[id]=value;
    };
    int sources=0;for(const auto& n:graph.nodes)if(depth(n.id)==0)++sources;
    const int sourceColumns=std::max(1,(sources+2)/3);
    std::map<int,int> rows;std::map<int,float> bottoms;std::map<NodeId,ImVec2> defaults;
    for(const auto& n:graph.nodes) {
        const auto id=canvas.Id(0,n.id);const int rank=depth(n.id),row=rows[rank]++;
        const int col=rank?sourceColumns+rank-1:row/3;
        defaults[n.id]=ImVec2(20+col*230.f,15+bottoms[col]);
        auto pos=std::find_if(draft.layout.begin(),draft.layout.end(),[&](const auto& p){return p.node==n.id;});
        ImNodes::SetNodeGridSpacePos(id,pos==draft.layout.end()?defaults[n.id]:ImVec2(pos->x,pos->y));
        ImNodes::SetNodeDraggable(id,!readOnly);
        const bool error=diagnostic&&diagnostic->node==n.id;
        if(error)ImNodes::PushColorStyle(ImNodesCol_NodeOutline,IM_COL32(232,87,72,255));
        ImNodes::BeginNode(id);ImNodes::BeginNodeTitleBar();
        const auto title=std::to_string(std::uint32_t(n.id))+" "+JFMNodeName(n)+(graph.output==n.id?"  I [A]":"");ImGui::TextUnformatted(title.c_str());
#ifdef SST_GUI_TESTS
        titlePositions[n.id]=ImGui::GetItemRectMin();
#endif
        if(error&&ImGui::IsItemHovered())ImGui::SetTooltip("%s",diagnostic->message.c_str());
        ImNodes::EndNodeTitleBar();
        const bool collapsed=pos!=draft.layout.end()&&pos->collapsed;
        ImNodes::BeginStaticAttribute(canvas.Id(3,n.id));ImGui::BeginDisabled(readOnly);
        if(ImGui::SmallButton(collapsed?"Expand":"Collapse")) {
            auto& layout=editLayout();auto item=std::find_if(layout.begin(),layout.end(),[&](const auto& p){return p.node==n.id;});
            if(item==layout.end()){auto p=ImNodes::GetNodeGridSpacePos(id);layout.push_back({n.id,p.x,p.y,!collapsed});}else item->collapsed=!collapsed;layoutChanged=true;
        }tip("Collapse node controls; pins remain available. Undoable layout change, no compile");ImGui::EndDisabled();
        if(!collapsed) {
            ImGui::BeginDisabled(disabled);
            if(n.op==Op::Constant) {
                double value=n.constant;
                if(sst::ui::widgets::LogValue("Value",&value,-323,308,"Constant in the selected SI unit; Ctrl+click for exact typing")){
                    JFMNodeEdit e;e.action=JFMNodeAction::Constant;e.node=n.id;e.value=value;e.unit=n.signature.unit;pending=e;}
                ImGui::TextUnformatted("Unit");ImGui::SameLine();ImGui::SetNextItemWidth(100);
                if(ImGui::BeginCombo("##constant-unit",JFMUnitLabel(n.signature.unit).c_str())) {
                    for(auto unit:{dimensionless,amp,volt,ohm,kelvin})if(ImGui::Selectable(JFMUnitLabel(unit).c_str(),unit==n.signature.unit)){
                        JFMNodeEdit e;e.action=JFMNodeAction::Constant;e.node=n.id;e.value=n.constant;e.unit=unit;pending=e;}
                    ImGui::EndCombo();
                }tip("SI dimensions; incompatible downstream links are refused");
            }
            if(n.op==Op::Parameter) {
                auto p=std::find_if(draft.parameters.begin(),draft.parameters.end(),[&](const auto& p){return p.id==n.parameter;});
                if(p!=draft.parameters.end())ImGui::Text("%s = %.5g %s",p->name.c_str(),p->value,JFMUnitLabel(p->signature.unit).c_str());
            }
            ImGui::EndDisabled();
        }ImNodes::EndStaticAttribute();
        for(std::size_t pin=0;pin<JFMNodeArity(n);++pin) {
            const bool pinError=error&&(!diagnostic->pin||*diagnostic->pin==pin);
            if(pinError)ImNodes::PushColorStyle(ImNodesCol_Pin,IM_COL32(232,87,72,255));
            ImNodes::BeginInputAttribute(canvas.Id(1,n.id,pin));const auto label=JFMNodePinName(n,pin);ImGui::TextUnformatted(label.c_str());
#ifdef SST_GUI_TESTS
            const auto rect=ImGui::GetItemRectMin();pinPositions[{n.id,int(pin)}]=ImVec2(ImNodes::GetNodeScreenSpacePos(id).x,rect.y+ImGui::GetTextLineHeight()*.5f);
#endif
            if(pinError&&ImGui::IsItemHovered())ImGui::SetTooltip("%s",diagnostic->message.c_str());
            ImNodes::EndInputAttribute();if(pinError)ImNodes::PopColorStyle();
        }
        ImNodes::BeginOutputAttribute(canvas.Id(2,n.id));
        const auto unit=JFMUnitLabel(n.signature.unit);ImGui::Text("%s [%s]",n.op==Op::Input?(n.input?"T":"V"):"out",unit.c_str());
#ifdef SST_GUI_TESTS
        const auto rect=ImGui::GetItemRectMin();pinPositions[{n.id,-1}]=ImVec2(0,rect.y+ImGui::GetTextLineHeight()*.5f);
#endif
        ImNodes::EndOutputAttribute();ImNodes::EndNode();if(error)ImNodes::PopColorStyle();
        bottoms[col]+=ImNodes::GetNodeDimensions(id).y+14.f;
#ifdef SST_GUI_TESTS
        pinPositions[{n.id,-1}].x=ImNodes::GetNodeScreenSpacePos(id).x+ImNodes::GetNodeDimensions(id).x;
#endif
    }
    for(const auto& n:graph.nodes)for(std::size_t pin=0;pin<n.operands.size();++pin)if(find(graph,n.operands[pin]))
        ImNodes::Link(canvas.Id(4,n.id,pin),canvas.Id(2,n.operands[pin]),canvas.Id(1,n.id,pin));
    ImNodes::MiniMap(.13f,ImNodesMiniMapLocation_BottomRight);ImNodes::EndNodeEditor();
    if(ImNodes::NumSelectedNodes()) {std::vector<int> ids(ImNodes::NumSelectedNodes());ImNodes::GetSelectedNodes(ids.data());
        for(const auto& n:graph.nodes)if(canvas.Id(0,n.id)==ids.front())selected=n.id;}else selected.reset();
    int from=0,to=0;
    if(!disabled&&ImNodes::IsLinkCreated(&from,&to)) {
        std::optional<NodeId> source,target;std::size_t pin=0;
        for(const auto& n:graph.nodes) {
            if(canvas.Id(2,n.id)==from||canvas.Id(2,n.id)==to)source=n.id;
            for(std::size_t k=0;k<JFMNodeArity(n);++k)if(canvas.Id(1,n.id,k)==from||canvas.Id(1,n.id,k)==to){target=n.id;pin=k;}
        }
        if(source&&target){JFMNodeEdit e;e.action=JFMNodeAction::Connect;e.node=*target;e.source=*source;e.pin=std::uint32_t(pin);pending=e;}
    }
    if(!disabled&&ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows)&&!ImGui::IsAnyItemActive()&&ImGui::IsKeyPressed(ImGuiKey_Delete)&&ImNodes::NumSelectedLinks()) {
        std::vector<int> links(ImNodes::NumSelectedLinks());ImNodes::GetSelectedLinks(links.data());
        for(const auto& n:graph.nodes)for(std::size_t k=0;k<n.operands.size();++k)if(std::find(links.begin(),links.end(),canvas.Id(4,n.id,k))!=links.end()){
            JFMNodeEdit e;e.action=JFMNodeAction::Disconnect;e.node=n.id;e.pin=std::uint32_t(k);detach.push_back(e);}
    }
    if(ImNodes::IsEditorHovered()&&ImGui::IsMouseClicked(ImGuiMouseButton_Right))ImGui::OpenPopup("##canvas-add");
    if(ImGui::BeginPopup("##canvas-add")){ImGui::BeginDisabled(disabled);AddMenu(draft,pending);ImGui::EndDisabled();ImGui::EndPopup();}
    for(const auto& n:graph.nodes) {
        auto p=ImNodes::GetNodeGridSpacePos(canvas.Id(0,n.id));
        auto old=std::find_if(draft.layout.begin(),draft.layout.end(),[&](const auto& q){return q.node==n.id;});
        // Only user movement persists auto layout; opening the view creates no undo entry.
        const auto initial=old==draft.layout.end()?defaults[n.id]:ImVec2(old->x,old->y);
        if(!readOnly&&ImGui::IsMouseDragging(ImGuiMouseButton_Left)&&ImNodes::IsNodeSelected(canvas.Id(0,n.id))&&
            (p.x!=initial.x||p.y!=initial.y)) {
            auto& layout=editLayout();auto item=std::find_if(layout.begin(),layout.end(),[&](const auto& q){return q.node==n.id;});
            if(item==layout.end())layout.push_back({n.id,p.x,p.y});else {item->x=p.x;item->y=p.y;}layoutChanged=true;
        }
    }
    ImGui::EndChild();ImNodes::SetCurrentContext(previous);
    if((pending||!detach.empty()||layoutChanged)&&!gesture) {
        gesture=models->NextGesture();gestureProject=project;session.gesture=true;session.reference=session.preview;
    }
    if(pending)(void)models->EditNode(project,*pending,gesture);
    else if(detach.empty()&&layoutChanged)(void)models->Edit({project,std::move(*next),gesture});
    for(const auto& edit:detach)(void)models->EditNode(project,edit,gesture);
    if(pending||!detach.empty()||layoutChanged)session.draft=store->GetModelDraft(project);
    if(gesture&&!ImGui::IsMouseDown(ImGuiMouseButton_Left)&&!ImGui::IsAnyItemActive())FinishGesture();
    frameMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
}
}
