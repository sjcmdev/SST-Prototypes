#include "Core/dspch.hpp"
#include "Core/Input/KeyBinding.hpp"
#include "Presentation/Panels/WindowWorkspace.hpp"
#include "Presentation/Panels/HostedEditorWindow.hpp"
#include "Core/Input/KeymapResolver.hpp"
#include "IconsFontAwesome6.h"
#include <nlohmann/json.hpp>
#include <imgui_internal.h>
#include <cmath>
#include <limits>

namespace SST
{
    namespace
    {
        Result<void> invalid(const std::string &message)
        {
            return StructuredError{ErrorCategory::Validation, Severity::Error, message,
                message, "Check the window capabilities or layout data.", "WindowWorkspace", "window.invalid"};
        }
        bool docked(const EditorWindow& window) {
            if(ImGui::GetCurrentContext())if(const auto* native=ImGui::FindWindowByName(window.ImGuiName().c_str()))return native->DockNode && ImGui::DockNodeGetRootNode(native->DockNode)->IsDockSpace();
            return window.GetState().dockId!=0;
        }
        bool validName(const std::string &name)
        {
            return !name.empty() && name.size() < 256 && name.find('#') == std::string::npos &&
                std::none_of(name.begin(), name.end(), [](unsigned char c) { return c < 32; });
        }
        nlohmann::json encode(const WindowState &s)
        {
            return {{"short", s.shortName}, {"long", s.longName}, {"mode", int(s.mode)},
                {"restore", int(s.restoreMode)}, {"visible", s.visible}, {"pinned", s.pinned},
                {"x", s.x}, {"y", s.y}, {"width", s.width}, {"height", s.height}, {"dock", s.dockId}};
        }
        WindowState decode(const nlohmann::json &j)
        {
            WindowState s;
            s.shortName = j.at("short").get<std::string>(); s.longName = j.at("long").get<std::string>();
            if (!j.at("mode").is_number_integer() || !j.at("restore").is_number_integer() || !j.at("dock").is_number_integer())
                throw std::runtime_error("Window modes and dock IDs must be integers");
            const auto mode = j.at("mode").get<std::int64_t>(), restore = j.at("restore").get<std::int64_t>();
            if (mode < 0 || mode > 2 || restore < 0 || restore > 2 || restore == 1)
                throw std::runtime_error("Invalid window mode");
            s.mode = WindowMode(mode); s.restoreMode = WindowMode(restore);
            s.visible = j.at("visible").get<bool>(); s.pinned = j.at("pinned").get<bool>();
            s.x = j.at("x").get<float>(); s.y = j.at("y").get<float>();
            s.width = j.at("width").get<float>(); s.height = j.at("height").get<float>();
            const auto dock = j.at("dock").get<std::int64_t>();
            if (dock < 0 || dock > std::numeric_limits<std::uint32_t>::max()) throw std::runtime_error("Invalid dock ID");
            s.dockId = std::uint32_t(dock);
            if (!validName(s.shortName) || !validName(s.longName) ||
                !std::isfinite(s.x) || !std::isfinite(s.y) || !std::isfinite(s.width) || !std::isfinite(s.height) ||
                std::abs(s.x) > 100000 || std::abs(s.y) > 100000 || s.width < 1 || s.height < 1 ||
                s.width > 100000 || s.height > 100000) throw std::runtime_error("Invalid window state");
            return s;
        }
        class WindowCommand final : public ICommand
        {
        public:
            WindowCommand(WeakRef<WindowWorkspace> workspace, WindowRequest request)
                : m_Workspace(std::move(workspace)), m_Request(std::move(request)) {}
            Result<void> Execute(CommandContext &) override
            {
                auto workspace = m_Workspace.lock();
                if (!workspace) return invalid("EditorWindow workspace is no longer available.");
                if (IsUndoable()) m_Before = workspace->Capture();
                auto result = workspace->Apply(m_Request, &m_ContentCommand);
                if (result && IsUndoable()) m_After = workspace->Capture();
                return result;
            }
            Result<void> Undo(CommandContext &context) override
            {
                if (m_Workspace.expired()) return invalid("Window workspace is no longer available.");
                if (m_ContentCommand) { auto result = m_ContentCommand->Undo(context); if (!result) return result; }
                return restore(m_Before);
            }
            Result<void> Redo(CommandContext &context) override
            {
                if (m_Workspace.expired()) return invalid("Window workspace is no longer available.");
                if(auto workspace=m_Workspace.lock();workspace->HasDockZones() && m_Request.action==WindowAction::MoveDirection)return workspace->Apply(m_Request);
                if (m_ContentCommand) { auto result = m_ContentCommand->Redo(context); if (!result) return result; }
                return restore(m_After);
            }
            std::string Description() const override { return "EditorWindow action"; }
            bool IsUndoable() const noexcept override
            {
                return m_Request.action != WindowAction::Reveal && m_Request.action != WindowAction::SaveWorkspace &&
                    m_Request.action != WindowAction::LoadWorkspace && m_Request.action != WindowAction::ResetLayout && m_Request.action != WindowAction::Next &&
                    m_Request.action != WindowAction::Previous && m_Request.action != WindowAction::Activate &&
                    m_Request.action != WindowAction::NextInGroup && m_Request.action != WindowAction::PreviousInGroup && m_Request.action != WindowAction::FocusGroup;
            }
        private:
            Result<void> restore(const WindowSnapshot &snapshot)
            {
                auto workspace = m_Workspace.lock();
                if (!workspace) return invalid("EditorWindow workspace is no longer available.");
                workspace->Restore(snapshot); return {};
            }
            WeakRef<WindowWorkspace> m_Workspace;
            WindowRequest m_Request;
            WindowSnapshot m_Before, m_After;
            Unique<ICommand> m_ContentCommand;
        };
    }

    EditorWindow::EditorWindow(std::string type, std::string shortName, bool visible, WindowCapabilities capabilities)
        : IPanel(shortName, visible && !capabilities.auxiliary), m_Type(std::move(type)), m_Capabilities(capabilities)
    {
        m_State.shortName = m_State.longName = std::move(shortName);
        m_State.visible = IsVisible();
    }
    EditorWindow::EditorWindow(const EditorWindow &other)
        : IPanel(other.GetTitle(), other.IsVisible()), m_Type(other.m_Type),
          m_Capabilities(other.m_Capabilities), m_State(other.GetState()) {}
    WindowState EditorWindow::GetState() const
    {
        auto state = m_State;
        state.shortName = GetTitle(); state.visible = IsVisible();
        return state;
    }
    void EditorWindow::ApplyState(const WindowState &state)
    {
        m_State = state; SetTitle(state.shortName); SetVisible(state.visible); m_ApplyGeometry = true;
    }
    std::string EditorWindow::ImGuiName() const
    {
        return std::string(ICON_FA_WINDOW_MAXIMIZE " ") + GetTitle() + (IsDirty() ? " *" : "") + "###sst-window-" + std::to_string(m_Id);
    }

    std::vector<Ref<EditorWindow>> WindowWorkspace::Windows() const
    {
        std::vector<Ref<EditorWindow>> windows;
        for (const auto &entry : m_Panels.Entries())
            if (auto window = std::dynamic_pointer_cast<EditorWindow>(entry.panel)) windows.push_back(std::move(window));
        return windows;
    }
    Ref<EditorWindow> WindowWorkspace::Find(WindowId id) const
    {
        return std::dynamic_pointer_cast<EditorWindow>(m_Panels.Get(id).lock());
    }
    WindowSnapshot WindowWorkspace::Capture() const
    {
        WindowSnapshot snapshot;
        snapshot.locked = m_Locked; snapshot.active = m_Active;
        snapshot.zonePinned = m_ZonePinned; snapshot.activeWorkspace = m_ActiveWorkspace;
        snapshot.zoneNodes = m_ZoneNodes;
        snapshot.arrangement = CaptureArrangement();
        for (const auto &entry : m_Panels.Entries())
            if (auto window = std::dynamic_pointer_cast<EditorWindow>(entry.panel)) snapshot.items.push_back({entry, window->GetState()});
        return snapshot;
    }
    void WindowWorkspace::Restore(const WindowSnapshot &snapshot)
    {
        for (const auto &window : Windows()) (void)m_Panels.Remove(window->GetId());
        for (const auto &item : snapshot.items)
        {
            (void)m_Panels.AddExisting(item.entry.panel, item.entry.id);
            auto window = std::static_pointer_cast<EditorWindow>(item.entry.panel);
            window->ApplyState(item.state); window->m_Workspace = weak_from_this();
        }
        m_Locked = snapshot.locked; m_Active = snapshot.active; m_FocusRequested = m_Active != 0;
        m_ZonePinned = snapshot.zonePinned; m_ActiveWorkspace = snapshot.activeWorkspace;
        if (m_Zones) m_ZoneNodes = snapshot.zoneNodes;
        m_LayoutRequests.clear();
        m_ArrangeRequested.reset();
        m_RestoreArrangement=snapshot.arrangement;
        m_SlideOut = 0; m_AutoHidden.clear();
        if (ImGui::GetCurrentContext()) ImGui::MarkIniSettingsDirty();
    }
    Result<void> WindowWorkspace::Bind(Ref<CommandRegistry> commands, Ref<KeymapResolver> keymap)
    {
        if (auto previous = m_Commands.lock(); previous && m_CommandObserver) previous->RemoveObserver(m_CommandObserver);
        m_Commands = commands;
        auto weak = weak_from_this();
        m_CommandObserver = commands->AddObserver([weak](const CommandExecutionEvent &event) {
            auto workspace = weak.lock();
            if (!workspace || event.state != CommandExecutionState::Succeeded) return;
            for (auto &window : workspace->Windows())
            {
                const auto &cap = window->Capabilities();
                if (!cap.auxiliary) continue;
                if (cap.openCommand == event.id.value) (void)workspace->Apply({WindowAction::Activate, window->GetId()});
                if (cap.closeCommand == event.id.value) (void)workspace->Apply({WindowAction::Close, window->GetId()});
            }
        });
        for (const auto &[id, name, action] : {
            std::tuple{"window.action", "EditorWindow action", WindowAction::Activate},
            std::tuple{"window.next", "Next window", WindowAction::Next},
            std::tuple{"window.previous", "Previous window", WindowAction::Previous},
            std::tuple{"window.group.next", "Next window in group", WindowAction::NextInGroup},
            std::tuple{"window.group.previous", "Previous window in group", WindowAction::PreviousInGroup},
            std::tuple{"window.cascade", "Cascade floating windows", WindowAction::Cascade},
            std::tuple{"window.tile_horizontal", "Tile main-window panels horizontally", WindowAction::TileHorizontal},
            std::tuple{"window.tile_vertical", "Tile main-window panels vertically", WindowAction::TileVertical},
            std::tuple{"window.grid", "Arrange floating windows as grid", WindowAction::ArrangeGrid},
            std::tuple{"window.minimize_all", "Minimize all floating windows", WindowAction::MinimizeAll},
            std::tuple{"window.restore_all", "Restore all floating windows", WindowAction::RestoreAll},
            std::tuple{"app.layout.reset", "Reset layout", WindowAction::ResetLayout}})
        {
            auto result = commands->Register({CommandID{id}, name, "EditorWindow", {}, {},
                    action == WindowAction::Activate ? CommandFlags::HiddenFromPalette : CommandFlags::None},
                [weak, action](CommandContext &context) {
                    auto request = context.TryGet<WindowRequest>("window.request");
                    return CreateUnique<WindowCommand>(weak, request ? *request : WindowRequest{action});
                });
            if (!result) return result;
        }
            for (int group = 1; group <= 9; ++group) {
                const auto id = "window.group." + std::to_string(group);
                const auto name = "Focus Main group " + std::to_string(group);
                const auto chord = "Ctrl+" + std::to_string(group);
                auto result = commands->Register({CommandID{id}, name, "Window"}, [weak, group](CommandContext&) {
                    WindowRequest request{WindowAction::FocusGroup}; request.direction = group - 1;
                    return CreateUnique<WindowCommand>(weak, request);
                }); if (!result) return result;
                result = commands->SetMenu(CommandID{id}, "Window/Groups/" + name, chord); if (!result) return result;
                if (keymap) { result = keymap->RegisterBinding({id, *ParseKeyChord(chord), CommandID{id}}); if (!result) return result; }
            }
            auto result = commands->SetMenu(CommandID{"window.group.next"}, "Window/Groups/Next window in group", "Ctrl+E, Ctrl+N"); if (!result) return result;
            result = commands->SetMenu(CommandID{"window.group.previous"}, "Window/Groups/Previous window in group", "Ctrl+E, Ctrl+P"); if (!result) return result;
        if (keymap)
        {
            auto result = keymap->RegisterBinding({"window.next", {KeyCode::Tab, KeyModifiers::Ctrl}, CommandID{"window.next"}});
            if (!result) return result;
            result=keymap->RegisterBinding({"window.previous", {KeyCode::Tab, KeyModifiers::Ctrl | KeyModifiers::Shift}, CommandID{"window.previous"}});
            if(!result)return result;
            for(auto [id,chord,command]:{std::tuple{"window.next.sequence","Ctrl+E, Ctrl+N","window.group.next"},std::tuple{"window.previous.sequence","Ctrl+E, Ctrl+P","window.group.previous"}}) {
                result=keymap->RegisterBinding({id,*ParseKeyChord(chord),CommandID{command}});if(!result)return result;
            }
            for(auto [id,name,chord,action,zone,direction]:{
                std::tuple{"window.zone.left","Toggle Left zone","Ctrl+B",WindowAction::ToggleZone,DockZone::Left,-1},
                std::tuple{"window.zone.right","Toggle Right zone","Ctrl+Alt+I",WindowAction::ToggleZone,DockZone::Right,-1},
                std::tuple{"window.zone.bottom","Toggle Bottom zone","Ctrl+Shift+J",WindowAction::ToggleZone,DockZone::Bottom,-1},
                std::tuple{"window.move.left","Move window left","Ctrl+Alt+Left",WindowAction::MoveDirection,DockZone::Left,0},
                std::tuple{"window.move.right","Move window right","Ctrl+Alt+Right",WindowAction::MoveDirection,DockZone::Right,1},
                std::tuple{"window.move.up","Move window up","Ctrl+Alt+Up",WindowAction::MoveDirection,DockZone::Main,2},
                std::tuple{"window.move.down","Move window down","Ctrl+Alt+Down",WindowAction::MoveDirection,DockZone::Bottom,3},
                std::tuple{"window.duplicate.left","Duplicate plot left","Ctrl+K, Ctrl+Left",WindowAction::DuplicateDirection,DockZone::Main,0},
                std::tuple{"window.duplicate.right","Duplicate plot right","Ctrl+K, Ctrl+Right",WindowAction::DuplicateDirection,DockZone::Main,1},
                std::tuple{"window.duplicate.up","Duplicate plot up","Ctrl+K, Ctrl+Up",WindowAction::DuplicateDirection,DockZone::Main,2},
                std::tuple{"window.duplicate.down","Duplicate plot down","Ctrl+K, Ctrl+Down",WindowAction::DuplicateDirection,DockZone::Main,3},
                std::tuple{"window.duplicate","Duplicate window","Ctrl+Backslash, Ctrl+D",WindowAction::Duplicate,DockZone::Main,-1}, // kbvs2: Origin 2025b chord
                std::tuple{"window.close","Close window","Ctrl+W, Ctrl+W",WindowAction::Close,DockZone::Main,-1},
                std::tuple{"window.float","Float window","Ctrl+M, Ctrl+E",WindowAction::Float,DockZone::Float,-1},
                std::tuple{"window.enlarge","Enlarge window","Ctrl+K, Ctrl+Shift+Up",WindowAction::Enlarge,DockZone::Main,-1},
                std::tuple{"window.shrink","Shrink window","Ctrl+K, Ctrl+Shift+Down",WindowAction::Shrink,DockZone::Main,-1}}) {
                result=commands->Register({CommandID{id},name,"Window"},[weak,action,zone,direction](CommandContext&){WindowRequest r{action};r.zone=zone;r.direction=direction;return CreateUnique<WindowCommand>(weak,r);});if(!result)return result;
                // window.close fires from a text field too (like Save); the dirty guard below still asks first.
                result=keymap->RegisterBinding({id,*ParseKeyChord(chord),CommandID{id},{},KeymapLayer::Global,true,std::string_view(id)=="window.close"});if(!result)return result;
            }
        }
        return {};
    }
    Result<void> WindowWorkspace::Execute(WindowRequest request)
    {
        if (ImGui::GetCurrentContext() && GImGui->WithinFrameScope && !m_ApplyingLayout &&
            (request.action==WindowAction::Cascade || request.action==WindowAction::TileHorizontal ||
             request.action==WindowAction::TileVertical || request.action==WindowAction::TileGrid ||
             request.action==WindowAction::ArrangeGrid || request.action==WindowAction::Tabbed)) {
            if (m_Locked) return invalid("Layout is locked.");
            m_LayoutRequests.push_back(std::move(request));
            return {};
        }
        auto commands = m_Commands.lock();
        if (!commands) return invalid("EditorWindow commands are unavailable.");
        CommandContext context; context.Set("window.request", request);
        auto result = commands->Execute(CommandID{request.action == WindowAction::ResetLayout ? "app.layout.reset" : "window.action"}, std::move(context));
        if (!result) { m_Error = result.Error().userMessage; return result.Error(); }
        m_Error.clear();
        if (ImGui::GetCurrentContext()) ImGui::MarkIniSettingsDirty();
        return {};
    }
    std::vector<std::uint32_t> WindowWorkspace::MainGroups() const
    {
        std::vector<ImGuiDockNode*> leaves;
        if (m_Zones && ImGui::GetCurrentContext()) for (const auto& entry : GImGui->DockContext.Nodes.Data) {
            auto* node = static_cast<ImGuiDockNode*>(entry.val_p);
            if (node && node->IsLeafNode() && node->Windows.Size && ImGui::DockNodeGetRootNode(node)->ID == MainDockId)
                leaves.push_back(node);
        }
        std::sort(leaves.begin(), leaves.end(), [](auto* a, auto* b) {
            if (a->Pos.y != b->Pos.y) return a->Pos.y < b->Pos.y;
            if (a->Pos.x != b->Pos.x) return a->Pos.x < b->Pos.x;
            return a->ID < b->ID;
        });
        std::vector<std::uint32_t> result;
        for (auto* node : leaves) result.push_back(node->ID);
        return result;
    }
    void WindowWorkspace::SetAvailableArea(float x, float y, float width, float height)
    {
        m_X = x; m_Y = y; m_Width = std::max(1.0f, width); m_Height = std::max(1.0f, height);
    }
    std::uint32_t WindowWorkspace::ZoneNode(DockZone zone) const
    {
        return zone == DockZone::Float ? 0 : zone == DockZone::Main ? MainDockId : m_ZoneNodes[int(zone)];
    }
    DockZone WindowWorkspace::ZoneOf(const EditorWindow &window) const
    {
        if (const auto it = m_AutoHidden.find(window.GetId()); it != m_AutoHidden.end()) return it->second;
        auto id = window.GetState().dockId;
        if (!id) return DockZone::Float;
        while (id) {
            if (id == MainDockId) return DockZone::Main;
            for (int i=1;i<4;++i) if (id == m_ZoneNodes[i]) return DockZone(i);
            const auto *node = ImGui::DockBuilderGetNode(id);
            id = node && node->ParentNode ? node->ParentNode->ID : 0;
        }
        return DockZone::Float;
    }
    bool WindowWorkspace::IsZonePinned(DockZone zone) const
    {
        return zone == DockZone::Main || zone == DockZone::Float || m_ZonePinned[int(zone)-1];
    }
    void WindowWorkspace::RegisterBuiltinWorkspace(std::string name, std::vector<WindowId> documents, WindowId focus, WindowAction arrangement, std::array<bool,3> pins)
    {
        if(m_DefaultWorkspace.empty())m_DefaultWorkspace=name;
        m_Builtins[std::move(name)] = {std::move(documents),focus,arrangement,pins};
    }
    void WindowWorkspace::BuildDefaultDockZones()
    {
        if (!m_Zones || !ImGui::GetCurrentContext()) return;
        if (!GImGui->WithinFrameScope) { m_BuildZonesRequested=true; return; }
        m_BuildZonesRequested=false;
        m_ZonePinned = {true,true,true}; m_AutoHidden.clear(); m_SlideOut = 0;
        m_ZoneCollapsed = {};
        const auto *vp = ImGui::GetMainViewport();
        const auto root = vp->ID;
        ImGui::DockBuilderRemoveNode(root); ImGui::DockBuilderRemoveNode(MainDockId);
        ImGui::DockBuilderAddNode(root, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodePos(root,vp->WorkPos); ImGui::DockBuilderSetNodeSize(root,vp->WorkSize);
        auto center=root;
        ImGui::DockBuilderSplitNode(center,ImGuiDir_Left,.22f,&m_ZoneNodes[1],&center);
        ImGui::DockBuilderSplitNode(center,ImGuiDir_Right,.24f,&m_ZoneNodes[2],&center);
        ImGui::DockBuilderSplitNode(center,ImGuiDir_Down,.20f,&m_ZoneNodes[3],&center);
        m_ZoneNodes[0]=center;
        ImGui::DockBuilderDockWindow("###sst-main-area",center);
        ImGui::DockBuilderAddNode(MainDockId,ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodeSize(MainDockId,ImVec2(vp->WorkSize.x*.56f,vp->WorkSize.y*.8f));
        for (auto &w:Windows()) if (!w->Capabilities().auxiliary) {
            auto state=w->m_DefaultState; state.dockId=ZoneNode(w->Capabilities().home); state.mode=WindowMode::Normal;state.pinned=false;
            w->ApplyState(state);
            if(state.dockId) ImGui::DockBuilderDockWindow(w->ImGuiName().c_str(),state.dockId);
        }
        ImGui::DockBuilderFinish(root); ImGui::DockBuilderFinish(MainDockId);
        m_ActiveWorkspace=m_DefaultWorkspace;
        if(const auto it=m_Builtins.find(m_ActiveWorkspace);it!=m_Builtins.end() && it->second.focus)(void)Apply({WindowAction::Activate,it->second.focus});
        if(const auto it=m_Builtins.find(m_ActiveWorkspace);it!=m_Builtins.end()) {
            m_ZonePinned=it->second.pins;
            (void)ArrangeDocuments(it->second.arrangement);
        } else (void)ArrangeDocuments(WindowAction::TileVertical);
    }
    Result<void> WindowWorkspace::ArrangeDocuments(WindowAction action)
    {
        if (m_Locked) return invalid("Layout is locked.");
        if (!ImGui::GetCurrentContext()) return invalid("Main area requires ImGui.");
        if (m_BuildZonesRequested) { m_ArrangeRequested=action;return {}; }
        auto residents=Windows();
        std::erase_if(residents,[this](const auto &w){const auto zone=ZoneOf(*w);return zone!=DockZone::Main && !(zone==DockZone::Float && w->Capabilities().home==DockZone::Main);});
        auto documents=residents;
        std::erase_if(documents,[](const auto &w){const auto hosted=std::dynamic_pointer_cast<HostedEditorWindow>(w);return w->Capabilities().kind!=PanelKind::Document || (hosted && !hosted->claimed) || !w->IsVisible() || w->GetState().pinned || w->GetState().mode==WindowMode::Minimized;});
        if(documents.empty())return {};
        auto *root=ImGui::DockBuilderGetNode(MainDockId);
        if(!root)return invalid("Main area is not available.");
        const auto position=root->Pos,size=root->Size;
        if(action==WindowAction::Cascade) {
            const float step=documents.size()>1?std::min(ImGui::GetFrameHeight(),std::min(size.x,size.y)*.4f/float(documents.size()-1)):0.f;
            for(std::size_t i=0;i<documents.size();++i) {
                auto state=documents[i]->GetState();state.mode=WindowMode::Normal;state.dockId=0;
                state.x=position.x+float(i)*step;state.y=position.y+float(i)*step;
                state.width=size.x*.6f;state.height=size.y*.6f;documents[i]->ApplyState(state);
            }
            return {};
        }
        return ArrangeDockedWindows(action, documents, MainDockId);
    }
    Result<void> WindowWorkspace::ArrangeDockedWindows(WindowAction action, const std::vector<Ref<EditorWindow>>& windows, std::uint32_t region)
    {
        auto* content=ImGui::DockBuilderGetNode(region);
        if (!content || windows.empty()) return {};
        ImGuiDockNode* first=nullptr;
        for (const auto& w : windows) {
            const auto* native=ImGui::FindWindowByName(w->ImGuiName().c_str());
            if (!native || !native->DockNode || !ImGui::DockNodeIsInHierarchyOf(native->DockNode,content)) continue;
            if (!first) first=native->DockNode;
        }
        if (first) {
            content=first;
            for (const auto& w : windows) {
                const auto* native=ImGui::FindWindowByName(w->ImGuiName().c_str());
                if (!native || !native->DockNode || !ImGui::DockNodeIsInHierarchyOf(native->DockNode,ImGui::DockBuilderGetNode(region))) continue;
                while(content->ParentNode && !ImGui::DockNodeIsInHierarchyOf(native->DockNode,content))content=content->ParentNode;
            }
        } else if (content->CentralNode) content=content->CentralNode;
        const auto arranged=[&](ImGuiID id) {
            return std::any_of(windows.begin(),windows.end(),[&](const auto& w){return ImHashStr(w->ImGuiName().c_str())==id;});
        };
        // Keep separate tool/protected docks even when they lie between document groups.
        for (auto* native : GImGui->Windows) {
            if (!arranged(native->ID) && native->DockNode && ImGui::DockNodeIsInHierarchyOf(native->DockNode,content) && first) {
                content=first;break;
            }
        }
        const auto root=content->ID;CollapseDockSubtree(root, windows);
        const auto columns=(action==WindowAction::ArrangeGrid || action==WindowAction::TileGrid)?std::size_t(std::ceil(std::sqrt(windows.size()))):action==WindowAction::TileVertical?windows.size():std::size_t{1};
        const auto rows=action==WindowAction::Tabbed?std::size_t{1}:(windows.size()+columns-1)/columns;auto remaining=root;
        for(std::size_t row=0,i=0;row<rows;++row) {
            auto line=remaining;
            if(row+1<rows)ImGui::DockBuilderSplitNode(remaining,ImGuiDir_Up,1.f/float(rows-row),&line,&remaining);
            const auto count=action==WindowAction::Tabbed?windows.size():std::min(columns,windows.size()-i);
            for(std::size_t column=0;column<count;++column,++i) {
                auto target=line;
                if(action!=WindowAction::Tabbed && column+1<count)ImGui::DockBuilderSplitNode(line,ImGuiDir_Left,1.f/float(count-column),&target,&line);
                ImGui::DockBuilderDockWindow(windows[i]->ImGuiName().c_str(),target);
                auto next=windows[i]->GetState();next.dockId=target;next.mode=WindowMode::Normal;windows[i]->ApplyState(next);
            }
        }
        ImGui::DockBuilderFinish(root);
        for (const auto& w : Windows()) {
            if (const auto* native=ImGui::FindWindowByName(w->ImGuiName().c_str())) w->m_State.dockId=native->DockId;
            else if (const auto* settings=ImGui::FindWindowSettingsByID(ImHashStr(w->ImGuiName().c_str()))) w->m_State.dockId=settings->DockId;
        }
        return {};
    }
    void WindowWorkspace::ResetWindowStates()
    {
        m_PendingSettings.clear(); m_FrozenSettings.clear();
        m_Locked = false; m_Active = 0; m_FocusRequested = false;
        for (auto &window : Windows())
        {
            auto state = window->m_DefaultState;
            if (!state.dockId)
            {
                state.width = std::clamp(state.width, 1.f, m_Width); state.height = std::clamp(state.height, 1.f, m_Height);
                state.x = std::clamp(state.x, m_X, m_X + m_Width - state.width);
                state.y = std::clamp(state.y, m_Y, m_Y + m_Height - state.height);
            }
            window->ApplyState(state);
        }
    }
    Result<void> WindowWorkspace::Apply(const WindowRequest &request, Unique<ICommand> *contentCommand)
    {
        const auto action = request.action;
        if (action == WindowAction::ResetLayout)
        {
            ResetWindowStates();
            if (ImGui::GetCurrentContext()) {
                m_DefaultLayoutChecked = true;
                ImGui::ClearIniSettings(); ImGui::MarkIniSettingsDirty();
            }
            if (m_Zones) BuildDefaultDockZones();
            else if (m_DefaultLayout && ImGui::GetCurrentContext()) m_DefaultLayout();
            return {};
        }
        auto windows = Windows();
        auto window = Find(request.id ? request.id : m_Active);
        if(action==WindowAction::ToggleZone) {
            if(m_Locked || !m_Zones)return invalid("Dock zones are unavailable or locked.");
            const bool visible=std::any_of(windows.begin(),windows.end(),[&](const auto& w){return ZoneOf(*w)==request.zone && w->IsVisible();});
            for(auto& w:windows)if(ZoneOf(*w)==request.zone)w->SetVisible(!visible);
            return {};
        }
        if(action==WindowAction::MoveDirection || action==WindowAction::DuplicateDirection) {
            if(!window || m_Locked || window->GetState().pinned || !ImGui::GetCurrentContext() || request.direction<0 || request.direction>3)return invalid("Cannot move this window.");
            if(window->Capabilities().kind==PanelKind::Tool) {WindowRequest move{WindowAction::MoveTo,window->GetId()};move.zone=request.zone;return Apply(move);}
            const auto source=window->GetState().dockId;
            auto *node=ImGui::DockBuilderGetNode(source?source:MainDockId);if(!node)return invalid("Main area is unavailable.");
            auto target=node->ID;
            if(action==WindowAction::DuplicateDirection) {
                auto result=Apply({WindowAction::Duplicate,window->GetId()},contentCommand);if(!result)return result;
                window=Find(m_Active);
            } else {
                float nearest=std::numeric_limits<float>::max();
                const bool horizontal=request.direction<2,positive=request.direction==1 || request.direction==3;
                const auto center=node->Rect().GetCenter();
                for(const auto& entry:GImGui->DockContext.Nodes.Data) {
                    auto *candidate=static_cast<ImGuiDockNode*>(entry.val_p);
                    if(!candidate || !candidate->IsLeafNode() || candidate==node || ImGui::DockNodeGetRootNode(candidate)->ID!=MainDockId)continue;
                    const auto other=candidate->Rect().GetCenter();
                    const float along=horizontal?other.x-center.x:other.y-center.y;
                    const float across=std::abs(horizontal?other.y-center.y:other.x-center.x);
                    if((positive?along>0:along<0) && across<=(horizontal?node->Size.y:candidate->Size.x)*.5f && std::abs(along)<nearest){nearest=std::abs(along);target=candidate->ID;}
                }
            }
            if(action==WindowAction::MoveDirection)if(auto *native=ImGui::FindWindowByName(window->ImGuiName().c_str())) {
                const bool split=target==node->ID;
                const auto center=ImGui::DockBuilderGetNode(target)->Rect().GetCenter();
                if(native->DockNode)ImGui::DockContextProcessUndockWindow(GImGui,native,false);
                auto *destination=ImGui::DockBuilderGetNode(target);
                if(!destination)for(const auto& entry:GImGui->DockContext.Nodes.Data) {
                    auto *candidate=static_cast<ImGuiDockNode*>(entry.val_p);
                    if(candidate && candidate->IsLeafNode() && ImGui::DockNodeGetRootNode(candidate)->ID==MainDockId && candidate->Rect().Contains(center)){destination=candidate;break;}
                }
                if(!destination)destination=ImGui::DockBuilderGetNode(MainDockId);
                if(!destination)return invalid("Main area is unavailable.");
                ImGui::DockContextQueueDock(GImGui,nullptr,destination,native,split?ImGuiDir(request.direction):ImGuiDir_None,.5f,false);
                window->m_ApplyGeometry=false;return {};
            }
            if(target==node->ID)ImGui::DockBuilderSplitNode(node->ID,ImGuiDir(request.direction),.5f,&target,nullptr);
            auto state=window->GetState();state.dockId=target;state.mode=WindowMode::Normal;window->ApplyState(state);
            ImGui::DockBuilderDockWindow(window->ImGuiName().c_str(),target);return {};
        }
        if(action==WindowAction::Enlarge || action==WindowAction::Shrink) {
            if(!window || m_Locked || window->GetState().pinned)return invalid("Cannot resize this window.");
            auto state=window->GetState();const float scale=action==WindowAction::Enlarge?1.1f:1.f/1.1f;
            if(state.dockId && ImGui::GetCurrentContext()) {
                auto *node=ImGui::DockBuilderGetNode(state.dockId);
                if(!node || !node->ParentNode)return invalid("No neighbouring split to resize.");
                auto *parent=node->ParentNode;auto *sibling=parent->ChildNodes[parent->ChildNodes[0]==node?1:0];const int axis=parent->SplitAxis;
                const float total=node->SizeRef[axis]+sibling->SizeRef[axis];
                node->SizeRef[axis]=std::clamp(node->SizeRef[axis]*scale,total*.1f,total*.9f);sibling->SizeRef[axis]=total-node->SizeRef[axis];
                ImGui::MarkIniSettingsDirty();return {};
            }
            state.width=std::clamp(state.width*scale,100.f,m_Width);state.height=std::clamp(state.height*scale,80.f,m_Height);window->ApplyState(state);return {};
        }
        if (action == WindowAction::LockLayout) { m_Locked = !m_Locked; return {}; }
        if(action == WindowAction::MinimizeAll || action == WindowAction::RestoreAll) {
            for(auto& w:windows) {
                auto s=w->GetState();const auto hosted=std::dynamic_pointer_cast<HostedEditorWindow>(w);
                if(!s.visible || docked(*w) || s.pinned || (hosted && !hosted->claimed) || !w->Capabilities().minimizable)continue;
                if(action==WindowAction::MinimizeAll && s.mode!=WindowMode::Minimized) {s.restoreMode=s.mode;s.mode=WindowMode::Minimized;w->ApplyState(s);}
                if(action==WindowAction::RestoreAll && s.mode==WindowMode::Minimized) {s.mode=s.restoreMode;s.restoreMode=WindowMode::Normal;w->ApplyState(s);}
            }
            return {};
        }
        if (action == WindowAction::ShowMinimized)
        {
            for (auto &w : windows) if (w->IsVisible() && w->GetState().mode == WindowMode::Minimized)
            { auto s = w->GetState(); s.mode = s.restoreMode; s.restoreMode = WindowMode::Normal; s.visible = true; w->ApplyState(s); }
            return {};
        }
        if (action == WindowAction::FocusGroup) {
            const auto groups = MainGroups();
            if (request.direction < 0 || std::size_t(request.direction) >= groups.size()) {
                m_GroupNoticeUntil = ImGui::GetCurrentContext() ? ImGui::GetTime() + 2.0 : 0;
                return {};
            }
            const auto* node = ImGui::DockBuilderGetNode(groups[request.direction]);
            auto* selected = node->VisibleWindow;
            for (auto& candidate : windows) if (selected && candidate->ImGuiName() == selected->Name)
                return Apply({WindowAction::Activate, candidate->GetId()});
            return {};
        }
        if (action == WindowAction::NextInGroup || action == WindowAction::PreviousInGroup) {
            if (!window || !ImGui::GetCurrentContext()) return {};
            auto* gui = ImGui::FindWindowByName(window->ImGuiName().c_str());
            auto* node = gui ? gui->DockNode : nullptr;
            if (!node || ImGui::DockNodeGetRootNode(node)->ID != MainDockId) return {};
            std::vector<WindowId> tabs;
            if (node->TabBar) for (const auto& tab : node->TabBar->Tabs)
                for (const auto& candidate : windows)
                    if (candidate->IsVisible() && tab.Window && candidate->ImGuiName() == tab.Window->Name) tabs.push_back(candidate->GetId());
            if (tabs.empty()) return {};
            const auto it = std::find(tabs.begin(), tabs.end(), window->GetId());
            const auto index = it == tabs.end() ? 0 : std::size_t(it - tabs.begin());
            return Apply({WindowAction::Activate, tabs[(index + (action == WindowAction::NextInGroup ? 1 : tabs.size()-1)) % tabs.size()]});
        }
        if (action == WindowAction::Next || action == WindowAction::Previous)
        {
            std::erase_if(windows, [](const auto &w) { return !w->IsVisible(); });
            if (m_Zones) std::erase_if(windows, [](const auto &w) { return w->Capabilities().kind != PanelKind::Document; });
            if (windows.empty()) return {};
            auto it = std::find_if(windows.begin(), windows.end(), [this](const auto &w) { return w->GetId() == m_Active; });
            auto index = it == windows.end() ? 0 : std::size_t(it - windows.begin());
            index = (index + (action == WindowAction::Next ? 1 : windows.size() - 1)) % windows.size();
            window = windows[index];
        }
        if (m_Zones && (action == WindowAction::Cascade || action == WindowAction::TileHorizontal || action == WindowAction::TileVertical || action == WindowAction::TileGrid || action == WindowAction::ArrangeGrid || action == WindowAction::Tabbed))
            return ArrangeDocuments(action);
        if (m_Zones && action == WindowAction::ToggleZonePin)
        {
            const int index = int(request.zone) - 1;
            if (m_Locked || index < 0 || index >= 3) return invalid("Invalid or locked side zone.");
            m_ZonePinned[index] = !m_ZonePinned[index]; m_SlideOut = 0;
            return {};
        }
        if (action == WindowAction::Cascade || action == WindowAction::TileHorizontal || action == WindowAction::TileVertical || action == WindowAction::TileGrid || action == WindowAction::Tabbed || action == WindowAction::ArrangeGrid)
        {
            if (m_Locked) return invalid("Layout is locked.");
            const bool documents=std::any_of(windows.begin(),windows.end(),[](const auto& w){return w->Capabilities().kind==PanelKind::Document;});
            if(documents)
                std::erase_if(windows,[](const auto& w){return w->Capabilities().kind!=PanelKind::Document;});
            if(ImGui::GetCurrentContext() && (action==WindowAction::TileHorizontal || action==WindowAction::TileVertical || action==WindowAction::TileGrid || action==WindowAction::Tabbed ||
                (action==WindowAction::ArrangeGrid && std::any_of(windows.begin(),windows.end(),[](const auto& w){return docked(*w);})))) {
                const auto main=ImGui::GetMainViewport();
                std::erase_if(windows,[&](const auto& w){
                    const auto* native=ImGui::FindWindowByName(w->ImGuiName().c_str());const auto hosted=std::dynamic_pointer_cast<HostedEditorWindow>(w);
                    return !native || !native->DockNode || ImGui::DockNodeGetRootNode(native->DockNode)->ID!=main->ID || native->Viewport!=main || !w->IsVisible() || (hosted && !hosted->claimed) || w->GetState().pinned || w->GetState().mode==WindowMode::Minimized;
                });
                if(windows.empty())return {};
                return ArrangeDockedWindows(action, windows, main->ID);
            }
            std::erase_if(windows, [action,documents](const auto &w) { const auto hosted = std::dynamic_pointer_cast<HostedEditorWindow>(w); return w->GetTitle().empty() || (hosted && !hosted->claimed) || !w->IsVisible() || ((action!=WindowAction::Cascade || !documents) && docked(*w)) || w->GetState().pinned || w->GetState().mode == WindowMode::Minimized; });
            for (std::size_t i = 0; i < windows.size(); ++i)
            {
                auto s = windows[i]->GetState(); s.dockId = 0; s.mode = WindowMode::Normal;
                const auto count = float(windows.size()), index = float(i);
                s.x = m_X; s.y = m_Y; s.width = m_Width; s.height = m_Height;
                if (action == WindowAction::TileHorizontal) { s.y += index * m_Height / count; s.height /= count; }
                else if (action == WindowAction::TileVertical) { s.x += index * m_Width / count; s.width /= count; }
                else if(action==WindowAction::ArrangeGrid) {
                    const auto columns=static_cast<std::size_t>(std::ceil(std::sqrt(count)));
                    const auto rows=(windows.size()+columns-1)/columns;
                    s.width/=float(columns);s.height/=float(rows);s.x+=float(i%columns)*s.width;s.y+=float(i/columns)*s.height;
                }
                else {
                    s.width*=.65f;s.height*=.65f;
                    s.x+=std::fmod(index*24,std::max(1.f,m_Width-s.width));s.y+=std::fmod(index*24,std::max(1.f,m_Height-s.height));
                }
                windows[i]->ApplyState(s);
            }
            return {};
        }
        if (action == WindowAction::SaveWorkspace || action == WindowAction::LoadWorkspace || action == WindowAction::RenameWorkspace || action == WindowAction::DeleteWorkspace)
            return WorkspaceOperation(request);
        if (!window) return invalid("EditorWindow does not exist.");
        const auto &cap = window->Capabilities();
        auto s = window->GetState();
        if (action == WindowAction::Close || action == WindowAction::CloseOthers || action == WindowAction::CloseType)
        {
            std::vector<Ref<EditorWindow>> closing;
            for (auto &w : windows)
                if (w->IsVisible() && ((action == WindowAction::Close && w == window) ||
                    (action == WindowAction::CloseOthers && w != window) ||
                    (action == WindowAction::CloseType && w->GetType() == window->GetType())))
                {
                    if (!w->Capabilities().closable) { if (action == WindowAction::Close) return invalid("EditorWindow cannot be closed."); else continue; }
                    closing.push_back(w);
                }
            if (!request.confirmed && std::any_of(closing.begin(), closing.end(), [](const auto &w) { return w->IsDirty(); }))
            { m_PendingClose = request; return invalid("Unsaved data: confirm closing these windows."); }
            for (auto &w : closing) w->SetVisible(false);
            if (std::any_of(closing.begin(), closing.end(), [this](const auto &w) { return w->GetId() == m_Active; }))
            { m_Active = 0; m_FocusRequested = false; }
            return {};
        }
        if (action == WindowAction::Rename)
        {
            if (!cap.renamable || !validName(request.shortName) || !validName(request.longName)) return invalid("Invalid window names.");
            s.shortName = request.shortName; s.longName = request.longName;
        }
        else if (action == WindowAction::Minimize)
        { if (!cap.minimizable) return invalid("EditorWindow cannot be minimized."); if (s.mode != WindowMode::Minimized) s.restoreMode = s.mode; s.mode = WindowMode::Minimized; }
        else if (action == WindowAction::Maximize)
        { if (!cap.maximizable || m_Locked || s.pinned) return invalid("EditorWindow cannot be maximized."); s.mode = s.mode == WindowMode::Maximized ? WindowMode::Normal : WindowMode::Maximized; s.restoreMode = WindowMode::Normal; }
        else if (action == WindowAction::Restore)
        { s.mode = s.mode == WindowMode::Minimized ? s.restoreMode : WindowMode::Normal; s.restoreMode = WindowMode::Normal; s.visible = true; }
        else if (action == WindowAction::Pin)
        { if (!cap.pinnable || m_Locked) return invalid("EditorWindow cannot be pinned."); s.pinned = !s.pinned; }
        else if (action == WindowAction::MoveTo)
        {
            if (!m_Zones || !cap.dockable || m_Locked || s.pinned) return invalid("EditorWindow docking is locked.");
            s.dockId = ZoneNode(request.zone); s.mode = WindowMode::Normal;
            m_AutoHidden.erase(window->GetId());
            if (request.zone != DockZone::Main && request.zone != DockZone::Float) m_ZonePinned[int(request.zone)-1] = true;
        }
        else if (action == WindowAction::Float || action == WindowAction::Dock)
        { if (!cap.dockable || m_Locked || s.pinned) return invalid("EditorWindow docking is locked."); s.dockId = action == WindowAction::Float ? 0 : request.dockId; s.mode = WindowMode::Normal; }
        else if (action == WindowAction::Duplicate)
        {
            if (!cap.duplicable) return invalid("EditorWindow cannot be duplicated.");
            auto factory = window->Duplicate();
            auto duplicate = factory.window;
            if (!duplicate || duplicate.get() == window.get() || duplicate->GetId() != 0 || duplicate->GetType() != window->GetType())
                return invalid("EditorWindow factory did not produce a new instance of this type.");
            if (factory.contentCommand)
            {
                if (!contentCommand || !factory.contentCommand->IsUndoable()) return invalid("Engine duplication must supply an undoable command.");
                CommandContext context;
                auto result = factory.contentCommand->Execute(context);
                if (!result) return result;
                *contentCommand = std::move(factory.contentCommand);
            }
            auto copy = s;
            if (copy.shortName.size() + 5 < 256) copy.shortName += " copy";
            if (copy.longName.size() + 5 < 256) copy.longName += " copy";
            copy.dockId = 0;
            copy.mode = WindowMode::Normal; copy.pinned = false; copy.visible = true; copy.x += 24; copy.y += 24;
            duplicate->ApplyState(copy); duplicate->m_Workspace = weak_from_this();
            m_Active = m_Panels.AddExisting(std::move(duplicate)); m_FocusRequested = true; return {};
        }
        else if (action == WindowAction::Reveal)
        { if (!cap.projectItem) return invalid("EditorWindow has no project item."); window->RevealInProject(); return {}; }
        else if (action == WindowAction::Activate || action == WindowAction::Next || action == WindowAction::Previous)
        {
            for (auto &other : windows) if (other != window && other->GetState().mode == WindowMode::Maximized)
            { auto state = other->GetState(); state.mode = WindowMode::Normal; state.restoreMode = WindowMode::Normal; other->ApplyState(state); }
            s.visible = true; if (s.mode == WindowMode::Minimized) { s.mode = s.restoreMode; s.restoreMode = WindowMode::Normal; } m_Active = window->GetId(); m_FocusRequested = true;
            if(m_Zones && !IsZonePinned(ZoneOf(*window)))m_SlideOut=window->GetId();
        }
        if (action != WindowAction::Minimize) { m_Active = window->GetId(); m_FocusRequested = true; }
        else if (m_Active == window->GetId()) { m_Active = 0; m_FocusRequested = false; }
        window->ApplyState(s); return {};
    }

    WindowLayout WindowWorkspace::CaptureLayout() const { return CaptureLayout(true); }
    WindowLayout WindowWorkspace::CaptureLayout(bool projectViews) const
    {
        WindowLayout layout; layout.locked = m_Locked; layout.active = m_Active; layout.zonePinned=m_ZonePinned; layout.zoneNodes=m_ZoneNodes; layout.activeWorkspace=m_Zones ? m_ActiveWorkspace : std::string{};
        for (const auto &w : Windows()) if (!w->Capabilities().auxiliary)
            layout.items.push_back({{w->GetId(), w}, w->GetState(), projectViews || !w->ProjectViewOnly() ? w->CaptureViewState() : std::any{}});
        if (std::none_of(layout.items.begin(), layout.items.end(), [&](const auto& item) { return item.entry.id == layout.active; })) layout.active = 0;
        return layout;
    }
    bool WindowWorkspace::ClearProjectViewSettings() {
        bool handled=false;
        for(const auto& window:Windows()) handled=window->ClearProjectViewSettings() || handled;
        return handled;
    }
    std::string WindowWorkspace::SaveLayout(const WindowLayout &layout, bool projectViews) const
    {
        nlohmann::json result = {{"version", 1}, {"locked", layout.locked}, {"active", layout.active}, {"windows", nlohmann::json::array()}, {"zone_pinned",layout.zonePinned}, {"zone_nodes",layout.zoneNodes}, {"active_workspace",layout.activeWorkspace}};
        for (const auto &item : layout.items) {
            const auto w = std::static_pointer_cast<EditorWindow>(item.entry.panel);
            result["windows"].push_back({{"id", item.entry.id}, {"type", w->GetType()},
                {"state", encode(item.state)}, {"view", w->EncodeViewState(projectViews || !w->ProjectViewOnly() ? item.view : std::any{})}});
        }
        return result.dump();
    }
    std::string WindowWorkspace::Save() const { return SaveLayout(CaptureLayout(false), false); }
    Result<WindowLayout> WindowWorkspace::ParseLayout(const std::string &json, bool rebind) const
    {
        try {
            const auto document = nlohmann::json::parse(json);
            if (document.at("version") != 1 || !document.at("windows").is_array()) return invalid("Unsupported window layout.").Error();
            WindowLayout layout; layout.locked = document.at("locked").get<bool>();
            layout.zonePinned=document.value("zone_pinned",std::array<bool,3>{true,true,true});
            layout.zoneNodes=document.value("zone_nodes",std::array<std::uint32_t,4>{});
            layout.activeWorkspace=document.value("active_workspace",std::string{});
            layout.active = document.value("active", WindowId{0});
            std::set<WindowId> ids;
            std::set<WindowId> runtimeIds;
            std::map<WindowId,WindowId> rebound;
            WindowId nextId=1;
            for(const auto id:m_Panels.GetIds())nextId=std::max(nextId,id+1);
            for (const auto &item : document.at("windows")) {
                if (!item.at("id").is_number_integer()) return invalid("Window IDs must be integers.").Error();
                const auto signedId = item.at("id").get<std::int64_t>();
                if (signedId <= 0 || signedId >= std::numeric_limits<std::int64_t>::max() || !ids.insert(WindowId(signedId)).second)
                    return invalid("Duplicate or invalid window ID in layout.").Error();
                auto id = WindowId(signedId);
                const auto type = item.at("type").get<std::string>();
                auto window = Find(id);
                if(rebind) {
                    if(window && (window->GetType()!=type || runtimeIds.contains(id)))window.reset();
                    if(!window)for(const auto& candidate:Windows())if(candidate->GetType()==type && !runtimeIds.contains(candidate->GetId())) {window=candidate;break;}
                    if(window)id=window->GetId();
                    else if(m_Panels.Contains(id) || runtimeIds.contains(id)) {
                        while(m_Panels.Contains(nextId) || runtimeIds.contains(nextId))++nextId;
                        if(nextId>=std::numeric_limits<std::int64_t>::max())return invalid("Window IDs are exhausted.").Error();
                        id=nextId++;
                    }
                    rebound[WindowId(signedId)]=id;
                }
                if(!runtimeIds.insert(id).second)return invalid("Duplicate runtime window ID.").Error();
                if (window && window->GetType() != type) return invalid("EditorWindow type does not match layout.").Error();
                if (!window)
                {
                    if (m_Panels.Contains(id)) return invalid("Layout ID conflicts with a legacy panel.").Error();
                    if (type.starts_with("hosted.")) window = CreateRef<HostedEditorWindow>(type.substr(7));
                    if (auto factory = m_Factories.find(type); !window && factory != m_Factories.end()) window = factory->second();
                    for (auto &candidate : Windows()) if (!window && candidate->GetType() == type && candidate->Capabilities().duplicable)
                    {
                        auto factory = candidate->Duplicate();
                        if (factory.contentCommand) return invalid("Restore engine-backed windows from the project before loading its layout.").Error();
                        window = factory.window; break;
                    }
                    if (!window || window->GetId() != 0 || window->GetType() != type) return invalid("No factory for saved window type: " + type).Error();
                }
                layout.items.push_back({{id, window}, decode(item.at("state")), window->DecodeViewState(item.at("view").get<std::string>())});
            }
            if (layout.active && !ids.contains(layout.active)) layout.active = 0;
            else if(layout.active && rebind)layout.active=rebound.at(layout.active);
            return layout;
        } catch (const std::exception &error) { return invalid(std::string("Invalid window layout: ") + error.what()).Error(); }
    }
    Result<void> WindowWorkspace::Load(const std::string &json)
    {
        auto layout = ParseLayout(json);
        if (!layout) return layout.Error();
        return LoadLayout(*layout);
    }
    Result<void> WindowWorkspace::LoadLayout(const WindowLayout &layout)
    {
        try {
            WindowSnapshot staged; staged.locked = layout.locked; staged.active = layout.active; staged.zonePinned=layout.zonePinned; staged.zoneNodes=layout.zoneNodes; staged.activeWorkspace=layout.activeWorkspace;
            std::set<WindowId> ids;
            struct View { Ref<EditorWindow> window; std::any previous, next; };
            std::vector<View> views;
            for (const auto &item : layout.items) {
                const auto id = item.entry.id;
                auto window = std::dynamic_pointer_cast<EditorWindow>(item.entry.panel);
                if (!window || !id || id >= std::numeric_limits<std::int64_t>::max() || !ids.insert(id).second)
                    return invalid("Duplicate or invalid window ID in layout.");
                if (auto current = Find(id); current && current != window) return invalid("Layout ID conflicts with another window.");
                if (!Find(id) && m_Panels.Contains(id)) return invalid("Layout ID conflicts with a legacy panel.");
                auto state = item.state;
                if (!validName(state.shortName) || !validName(state.longName) ||
                    int(state.mode) < 0 || int(state.mode) > 2 || int(state.restoreMode) < 0 || int(state.restoreMode) > 2 || state.restoreMode == WindowMode::Minimized ||
                    !std::isfinite(state.x) || !std::isfinite(state.y) || !std::isfinite(state.width) || !std::isfinite(state.height) ||
                    std::abs(state.x) > 100000 || std::abs(state.y) > 100000 || state.width < 1 || state.height < 1 || state.width > 100000 || state.height > 100000)
                    return invalid("Invalid window state");
                const auto &cap = window->Capabilities();
                if (cap.auxiliary) state = window->m_DefaultState;
                if ((!cap.pinnable && state.pinned) || (!cap.minimizable && state.mode == WindowMode::Minimized) ||
                    (!cap.maximizable && state.mode == WindowMode::Maximized) || (!cap.closable && !state.visible) ||
                    (!cap.dockable && state.dockId)) return invalid("Saved state exceeds window capabilities.");
                staged.items.push_back({{id, window}, state});
                views.push_back({window, window->CaptureViewState(), item.view});
            }
            std::vector<std::pair<Ref<EditorWindow>, bool>> retainedGeometry;
            for (auto &w : Windows()) if (!ids.contains(w->GetId())) {
                staged.items.push_back({{w->GetId(), w}, w->GetState()});
                retainedGeometry.emplace_back(w, w->m_ApplyGeometry);
            }
            for (std::size_t i = 0; i < views.size(); ++i) {
                bool accepted = false;
                try { accepted = views[i].window->RestoreViewState(views[i].next); }
                catch (const std::exception &) { /* Roll back earlier views below as well. */ }
                if (!accepted) {
                    for (std::size_t j = 0; j <= i; ++j) (void)views[j].window->RestoreViewState(views[j].previous);
                    return invalid("Window rejected saved view state.");
                }
            }
            Restore(staged);
            for (auto &[window, applyGeometry] : retainedGeometry) window->m_ApplyGeometry = applyGeometry;
            return {};
        } catch (const std::exception &error) { return invalid(std::string("Invalid window layout: ") + error.what()); }
    }
}
