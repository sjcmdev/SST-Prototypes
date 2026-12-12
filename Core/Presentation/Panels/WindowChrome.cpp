#include "Core/dspch.hpp"
#include "Presentation/Panels/WindowWorkspace.hpp"
#include "Presentation/Panels/HostedEditorWindow.hpp"
#include "Presentation/CommandMenu.hpp"
#include <imgui.h>
#include "IconsFontAwesome6.h"
#include <imgui_internal.h>
#include <nlohmann/json.hpp>
#include <set>
#include "Core/IO/TextFileIO.hpp"

namespace SST
{
    namespace { Result<void> workspaceInvalid(const std::string& message) {
        return StructuredError{ErrorCategory::Validation,Severity::Error,message,{}, {},"WindowWorkspace"};
    } }
    namespace { bool validName(const std::string& name) {
        return !name.empty() && name.size()<256 && name.find('#')==std::string::npos &&
            std::none_of(name.begin(),name.end(),[](unsigned char c){ return c<32; });
    } }
    // Mirrors the native ImGui settings objects, without serializing a workspace switch.
    struct ImGuiLayout {
        struct Window { std::string name; ImGuiWindowSettings settings; };
        struct Table { ImGuiTableSettings settings; std::vector<ImGuiTableColumnSettings> columns; };
        struct Dock {
            ImGuiID id, parent, selected, parentWindow;
            ImGuiDockNodeFlags flags;
            ImGuiAxis split;
            ImVec2ih pos, size, sizeRef;
        };
        std::vector<Window> windows;
        std::vector<Table> tables;
        std::vector<Dock> docks;
        ImGuiConfigFlags flags = 0;
        bool tableHandler = false;
    };
    namespace {
        Ref<ImGuiLayout> CaptureImGuiLayout() {
            auto &g = *GImGui;
            // ImGui normally synchronizes these native objects just before writing INI.
            for (auto *w : g.Windows) if (!(w->Flags & ImGuiWindowFlags_NoSavedSettings)) {
                auto *s = ImGui::FindWindowSettingsByWindow(w);
                if (!s) { s = ImGui::CreateNewWindowSettings(w->Name); w->SettingsOffset = g.SettingsWindows.offset_from_ptr(s); }
                s->Pos = ImVec2ih(ImVec2(w->Pos.x - w->ViewportPos.x, w->Pos.y - w->ViewportPos.y)); s->Size = ImVec2ih(w->SizeFull);
                s->ViewportId = w->ViewportId; s->ViewportPos = ImVec2ih(w->ViewportPos);
                s->DockId = w->DockId; s->ClassId = w->WindowClass.ClassId; s->DockOrder = w->DockOrder;
                s->Collapsed = w->Collapsed; s->IsChild = w->RootWindow != w; s->WantDelete = false;
            }
            auto layout = CreateRef<ImGuiLayout>(); layout->flags = g.IO.ConfigFlags;
            layout->tableHandler = ImGui::FindSettingsHandler("Table") != nullptr;
            for (auto *s = g.SettingsWindows.begin(); s; s = g.SettingsWindows.next_chunk(s))
                if (!s->WantDelete) layout->windows.push_back({s->GetName(), *s});
            for (auto *s = g.SettingsTables.begin(); s; s = g.SettingsTables.next_chunk(s))
                if (s->ID) layout->tables.push_back({*s, {s->GetColumnSettings(), s->GetColumnSettings() + s->ColumnsCount}});
            auto visit = [&](auto &&self, ImGuiDockNode *node) -> void {
                layout->docks.push_back({node->ID, node->ParentNode ? node->ParentNode->ID : 0, node->SelectedTabId,
                    node->IsDockSpace() && node->HostWindow && node->HostWindow->ParentWindow ? node->HostWindow->ParentWindow->ID : 0,
                    node->LocalFlags & ImGuiDockNodeFlags_SavedFlagsMask_, node->IsSplitNode() ? node->SplitAxis : ImGuiAxis_None,
                    ImVec2ih(node->Pos), ImVec2ih(node->Size), ImVec2ih(node->SizeRef)});
                for (auto *child : node->ChildNodes) if (child) self(self, child);
            };
            for (const auto &pair : g.DockContext.Nodes.Data)
                if (auto *node = static_cast<ImGuiDockNode *>(pair.val_p); node && node->IsRootNode()) visit(visit, node);
            return layout;
        }
        void RestoreImGuiLayout(const ImGuiLayout &layout) {
            auto &g = *GImGui;
            ImGui::DockContextClearNodes(&g, 0, true);
            for (const auto &w : layout.windows) {
                auto *s = ImGui::FindWindowSettingsByID(w.settings.ID);
                if (!s) s = ImGui::CreateNewWindowSettings(w.name.c_str());
                *s = w.settings; s->WantApply = true;
            }
            if (layout.tableHandler && !ImGui::FindSettingsHandler("Table")) ImGui::TableSettingsAddSettingsHandler();
            for (const auto &t : layout.tables) {
                auto *s = ImGui::TableSettingsFindByID(t.settings.ID);
                if (s && s->ColumnsCountMax < t.settings.ColumnsCount) { s->ID = 0; s = nullptr; }
                if (!s) s = ImGui::TableSettingsCreate(t.settings.ID, t.settings.ColumnsCount);
                const auto capacity = s->ColumnsCountMax;
                *s = t.settings; s->ColumnsCountMax = capacity; s->WantApply = true;
                std::copy(t.columns.begin(), t.columns.end(), s->GetColumnSettings());
            }
            for (const auto &d : layout.docks) {
                ImGui::DockBuilderAddNode(d.id);
                ImGui::DockBuilderGetNode(d.id)->SetLocalFlags(d.flags);
            }
            for (const auto &d : layout.docks) {
                auto *node = ImGui::DockBuilderGetNode(d.id);
                node->ParentNode = d.parent ? ImGui::DockBuilderGetNode(d.parent) : nullptr;
                if (node->ParentNode) node->ParentNode->ChildNodes[node->ParentNode->ChildNodes[0] ? 1 : 0] = node;
                node->Pos = ImVec2(d.pos.x, d.pos.y); node->Size = ImVec2(d.size.x, d.size.y); node->SizeRef = ImVec2(d.sizeRef.x, d.sizeRef.y);
                node->AuthorityForPos = node->AuthorityForSize = node->AuthorityForViewport = ImGuiDataAuthority_DockNode;
                node->SelectedTabId = d.selected; node->SplitAxis = d.split;
                auto *root = ImGui::DockNodeGetRootNode(node);
                char host[32]; ImFormatString(host, sizeof(host), "##DockNode_%02X", root->ID);
                node->HostWindow = ImGui::FindWindowByName(host);
            }
            if (auto *handler = ImGui::FindSettingsHandler("Window")) handler->ApplyAllFn(&g, handler);
            if (auto *handler = ImGui::FindSettingsHandler("Table")) handler->ApplyAllFn(&g, handler);
            for (const auto &d : layout.docks) if (!d.parent) ImGui::DockBuilderFinish(d.id);
        }
        struct IniContext {
            ImGuiContext *previous = ImGui::GetCurrentContext(), *temporary;
            IniContext(ImGuiConfigFlags flags) {
                temporary = ImGui::CreateContext(previous ? previous->IO.Fonts : nullptr);
                ImGui::SetCurrentContext(temporary); temporary->IO.IniFilename = nullptr; temporary->IO.ConfigFlags = flags;
                temporary->SettingsLoaded = true;
            }
            ~IniContext() { ImGui::DestroyContext(temporary); ImGui::SetCurrentContext(previous); }
        };
        std::string EncodeImGuiLayout(const ImGuiLayout &layout) {
            IniContext context(layout.flags);
            RestoreImGuiLayout(layout);
            std::string ini = ImGui::SaveIniSettingsToMemory();
            // A temporary IO context has no live DockSpace host window.
            for (const auto &dock : layout.docks) if (!dock.parent && dock.parentWindow) {
                char id[32], parent[32];
                ImFormatString(id, sizeof(id), " ID=0x%08X", dock.id);
                ImFormatString(parent, sizeof(parent), " Window=0x%08X", dock.parentWindow);
                if (auto pos = ini.find(id); pos != std::string::npos) ini.insert(pos + std::strlen(id), parent);
            }
            return ini;
        }
        Ref<const ImGuiLayout> DecodeImGuiLayout(const std::string &ini) {
            IniContext context(ImGui::GetIO().ConfigFlags);
            if (!ImGui::FindSettingsHandler("Table")) ImGui::TableSettingsAddSettingsHandler();
            ImGui::LoadIniSettingsFromMemory(ini.c_str(), ini.size());
            auto layout = CaptureImGuiLayout();
            // ImGui consumes this file field when rebuilding nodes but does not retain it on a node.
            for (auto &dock : layout->docks) if (!dock.parent) {
                char id[32]; ImFormatString(id, sizeof(id), " ID=0x%08X Window=", dock.id);
                if (auto pos = ini.find(id); pos != std::string::npos)
                    std::sscanf(ini.c_str() + pos + std::strlen(id), "0x%X", &dock.parentWindow);
            }
            return layout;
        }
    }

    Ref<const ImGuiLayout> WindowWorkspace::CaptureArrangement() const
    {
        return ImGui::GetCurrentContext() ? CaptureImGuiLayout() : nullptr;
    }
    void WindowWorkspace::CollapseDockSubtree(std::uint32_t root, const std::vector<Ref<EditorWindow>>& windows)
    {
        auto layout=CaptureImGuiLayout();
        std::set<ImGuiID> subtree{root};
        bool central=false;
        for (const auto& dock : layout->docks) {
            if (subtree.contains(dock.parent)) subtree.insert(dock.id);
            if (subtree.contains(dock.id) && (dock.flags & ImGuiDockNodeFlags_CentralNode)) central=true;
        }
        std::erase_if(layout->docks,[&](const auto& dock){return dock.id!=root && subtree.contains(dock.id);});
        for (auto& dock : layout->docks) if (dock.id==root) {
            dock.split=ImGuiAxis_None;
            if (central) dock.flags|=ImGuiDockNodeFlags_CentralNode;
        }
        for (auto& window : layout->windows) {
            const bool arranged=std::any_of(windows.begin(),windows.end(),[&](const auto& w){return ImHashStr(w->ImGuiName().c_str())==window.settings.ID;});
            if (arranged || subtree.contains(window.settings.DockId)) window.settings.DockId=root;
        }
        // Reuse typed layout restore: DockBuilder's child removal only accepts a whole root tree.
        RestoreImGuiLayout(*layout);
    }

    ProjectWindowSession WindowWorkspace::CaptureProjectSession() const
    {
        return {CaptureLayout(), ImGui::GetCurrentContext() ? CaptureImGuiLayout() : nullptr};
    }
    Result<void> WindowWorkspace::SaveProjectSession(const std::filesystem::path& project, const ProjectWindowSession& session) const
    {
        try {
            auto file = project; file += L".windows.json";
            const nlohmann::json document = {{"version", 1}, {"windows", SaveLayout(session.windows)},
                {"arrangement", session.arrangement ? EncodeImGuiLayout(*session.arrangement) : std::string{}}};
            std::string error;
            if (!TextFileIO::Save(Path(file), document.dump(2), error)) throw std::runtime_error(error);
            return {};
        } catch (const std::exception& error) {
            return StructuredError{ErrorCategory::IO, Severity::Error, "Cannot save project window session", error.what(),
                "Keep the project and its .windows.json sidecar together, and retry Save.", "WindowWorkspace", "window.session.save"};
        }
    }
    Result<void> WindowWorkspace::LoadProjectSession(const std::filesystem::path& project)
    {
        try {
            auto file = project; file += L".windows.json";
            if (!std::filesystem::exists(file)) return {};
            std::string text, error;
            if (!TextFileIO::Load(Path(file), text, error)) throw std::runtime_error(error);
            const auto document = nlohmann::json::parse(text);
            if (document.at("version") != 1) throw std::runtime_error("Unsupported project window session");
            auto layout = ParseLayout(document.at("windows").get<std::string>(), true);
            if (!layout) return layout.Error();
            const auto ini = document.at("arrangement").get<std::string>();
            auto arrangement = !ini.empty() && ImGui::GetCurrentContext() ? DecodeImGuiLayout(ini) : nullptr;
            for (const auto& window : Windows()) {
                if (window->Capabilities().auxiliary || !window->Capabilities().closable) continue;
                if (std::none_of(layout->items.begin(), layout->items.end(), [&](const auto& item) { return item.entry.id == window->GetId(); })) {
                    auto state = window->GetState(); state.visible = false;
                    layout->items.push_back({{window->GetId(), window}, state, window->CaptureViewState()});
                }
            }
            auto result = LoadLayout(*layout);
            if (result && arrangement) RestoreImGuiLayout(*arrangement);
            return result;
        } catch (const std::exception& error) {
            return StructuredError{ErrorCategory::IO, Severity::Error, "Cannot restore project window session", error.what(),
                "Preserve the sidecar and check the project session file.", "WindowWorkspace", "window.session.load"};
        }
    }

    namespace
    {
        bool chromeButton(ImGuiWindow *window, const char *label, const ImRect &rect, bool enabled, const char *tooltip)
        {
            bool hovered = false, held = false;
            const auto id = window->GetID(label);
            ImGui::PushClipRect(rect.Min, rect.Max, false);
            const bool pressed = ImGui::ItemAdd(rect, id) && enabled && ImGui::ButtonBehavior(rect, id, &hovered, &held);
            auto *draw = window->DrawList;
            draw->AddRectFilled(rect.Min, rect.Max, ImGui::GetColorU32(hovered ?
                (held ? ImGuiCol_ButtonActive : ImGuiCol_ButtonHovered) : ImGuiCol_TitleBgActive));
            const auto size = ImGui::CalcTextSize(label);
            draw->AddText(ImVec2(rect.Min.x + (rect.GetWidth() - size.x) / 2, rect.Min.y + (rect.GetHeight() - size.y) / 2),
                ImGui::GetColorU32(enabled ? ImGuiCol_Text : ImGuiCol_TextDisabled), label);
            ImGui::PopClipRect();
            if (hovered) ImGui::SetTooltip("%s", tooltip);
            return pressed;
        }
    }

    void EditorWindow::Request(WindowRequest request)
    {
        request.id = m_Id;
        if (auto workspace = m_Workspace.lock()) (void)workspace->Execute(std::move(request));
    }
    void EditorWindow::Render()
    {
        auto workspace = m_Workspace.lock();
        if (m_Capabilities.auxiliary && ImGui::GetCurrentContext())
        {
            ImGui::ClearWindowSettings(ImGuiName().c_str());
            ImGui::ClearWindowSettings(GetTitle().c_str());
        }
        if (!IsVisible() || m_State.mode == WindowMode::Minimized) { OnContentSkipped(); return; }
        if(workspace && workspace->HasDockZones() && !m_State.dockId &&
            !ImGui::FindWindowByName(ImGuiName().c_str()) && !ImGui::FindWindowSettingsByID(ImHashStr(ImGuiName().c_str()))) {
            m_State.dockId=workspace->ZoneNode(m_Capabilities.home);m_ApplyGeometry=true;
        }
        const bool autoHidden = workspace && workspace->HasDockZones() && !workspace->IsZonePinned(workspace->ZoneOf(*this));
        if (autoHidden && !workspace->PrepareAutoHide(*this)) { OnContentSkipped(); return; }
        auto *viewport = ImGui::GetMainViewport();
        const bool maximized = m_State.mode == WindowMode::Maximized;
        const bool locked = workspace && workspace->IsLocked();
        ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | WindowFlags();
        if (!(flags & ImGuiWindowFlags_NoScrollbar)) flags |= ImGuiWindowFlags_AlwaysVerticalScrollbar;
        if (m_Capabilities.auxiliary) flags |= ImGuiWindowFlags_NoSavedSettings;
        if (m_State.pinned || locked || maximized) flags |= ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize;
        if (maximized || ((m_State.pinned || locked) && m_State.dockId == 0)) flags |= ImGuiWindowFlags_NoDocking;
        if (!m_Capabilities.dockable) flags |= ImGuiWindowFlags_NoDocking;
        if (autoHidden) flags |= ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings;
        if (IsDirty()) flags |= ImGuiWindowFlags_UnsavedDocument;
        ImGuiWindowClass windowClass;
        if (locked || m_State.pinned)
            windowClass.DockNodeFlagsOverrideSet = int(ImGuiDockNodeFlags_NoDocking) | int(ImGuiDockNodeFlags_NoResize) | int(ImGuiDockNodeFlags_NoUndocking);
        ImGui::SetNextWindowClass(&windowClass);
        if (autoHidden) {}
        else if (maximized)
        {
            ImVec2 position=viewport->WorkPos;
            ImVec2 size{viewport->WorkSize.x,std::max(1.0f,viewport->WorkSize.y-ImGui::GetFrameHeightWithSpacing())};
            auto *central=workspace && workspace->HasDockZones() && m_Capabilities.kind==PanelKind::Document ? ImGui::DockBuilderGetNode(WindowWorkspace::MainDockId) : ImGui::DockBuilderGetCentralNode(m_State.dockId);
            if(!central)for(const auto& entry:GImGui->DockContext.Nodes.Data)
                if(auto *node=static_cast<ImGuiDockNode*>(entry.val_p);node && node->IsDockSpace() && node->CentralNode && node->HostWindow && node->HostWindow->Viewport==viewport) {central=node->CentralNode;break;}
            if(central && central->Size.x>0 && central->Size.y>0) {position=central->Pos;size=central->Size;}
            // Keep the dock node and its split ratios while this view temporarily floats.
            if (auto *native = ImGui::FindWindowByName(ImGuiName().c_str()); native && native->DockNode)
                ImGui::DockContextProcessUndockWindow(GImGui, native, false);
            ImGui::SetNextWindowViewport(viewport->ID);
            ImGui::SetNextWindowDockID(0, ImGuiCond_Always);
            ImGui::SetNextWindowPos(viewport->WorkPos);
            ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x, std::max(1.0f, viewport->WorkSize.y - ImGui::GetFrameHeightWithSpacing())));
        }
        else if (m_ApplyGeometry)
        {
            ImGui::SetNextWindowDockID(m_State.dockId, ImGuiCond_Always);
            if (m_State.dockId == 0)
            {
                ImGui::SetNextWindowPos(ImVec2(m_State.x, m_State.y));
                ImGui::SetNextWindowSize(ImVec2(m_State.width, m_State.height));
            }
        }
        else if (!(GImGui->NextWindowData.HasFlags & ImGuiNextWindowDataFlags_HasSize))
            ImGui::SetNextWindowSize(ImVec2(m_State.width, m_State.height), ImGuiCond_FirstUseEver);
        m_ApplyGeometry = false;
        const auto name = ImGuiName();
        if (!m_Capabilities.auxiliary && !ImGui::FindWindowByName(name.c_str()) && !ImGui::FindWindowSettingsByID(ImHashStr(name.c_str())))
            if (const auto *legacy = ImGui::FindWindowSettingsByID(ImHashStr(GetTitle().c_str())))
            {
                const auto saved = *legacy; // Creating settings may reallocate ImGui's settings storage.
                auto *settings = ImGui::CreateNewWindowSettings(name.c_str());
                const auto id = settings->ID;
                *settings = saved; settings->ID = id; settings->WantApply = true;
            }
        const bool content = ImGui::Begin(name.c_str(), nullptr, flags);
        auto *window = ImGui::GetCurrentWindow();
        if (workspace && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) workspace->SetActive(m_Id);
        if (!autoHidden && !maximized && !m_State.pinned && !m_ApplyGeometry)
        {
            m_State.x = window->Pos.x; m_State.y = window->Pos.y;
            m_State.width = window->SizeFull.x; m_State.height = window->SizeFull.y;
            m_State.dockId = window->DockId;
        }
        const ImRect title = window->DockNode ? window->DC.DockTabItemRect : window->TitleBarRect();
        const bool dockTabHovered = window->DockNode && window->DockNode->HostWindow &&
            GImGui->HoveredWindow == window->DockNode->HostWindow &&
            ImGui::IsWindowContentHoverable(window->DockNode->HostWindow) &&
            (GImGui->ActiveId == 0 || GImGui->ActiveId == window->TabId);
        const bool titleHovered = title.Contains(ImGui::GetMousePos()) &&
            (dockTabHovered || ImGui::GetHoveredID() == window->TabId || ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows));
        if(titleHovered && !m_State.longName.empty())ImGui::SetTooltip("%s",m_State.longName.c_str());
        // Overlapping tabs otherwise require a hover frame before a fast move-and-click.
        if (dockTabHovered && titleHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            if (auto *bar = window->DockNode->TabBar)
                if (auto *tab = ImGui::TabBarFindTabByID(bar, window->TabId)) {
                    ImGui::TabBarQueueFocus(bar, tab);
                    ImGui::FocusWindow(window);
                }
        // Action buttons must not also trigger the title bar's double-click gesture.
        const bool titleGestureHovered = titleHovered && (window->DockNode ||
            ImGui::GetMousePos().x < title.Max.x - 4 * title.GetHeight());
        if (titleGestureHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && m_Capabilities.maximizable)
            Request({WindowAction::Maximize});
        if (window->DockNode && titleHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Middle) && m_Capabilities.closable)
            Request({WindowAction::Close});

        if (workspace)
        {
            const auto lastItem = GImGui->LastItemData;
            const bool skipped = window->SkipItems;
            window->SkipItems = false; // Dock tabs remain actionable when their content is inactive.
            ImGui::SetLastItemData(window->TabId ? window->TabId : window->ID, ImGuiItemFlags_None,
                titleHovered ? ImGuiItemStatusFlags_HoveredRect | ImGuiItemStatusFlags_HoveredWindow : 0, title);
            if (ImGui::BeginPopupContextItem("##sst-window-context"))
            {
                workspace->RenderContextMenu(*this);
                RenderContextMenu();
                ImGui::EndPopup();
            }
            window->SkipItems = skipped;
            GImGui->LastItemData = lastItem;
        }
        if (content)
        {
            if (window->DockNode && window->DockNode->VisibleWindow == window && ImGui::DockNodeBeginAmendTabBar(window->DockNode))
            {
                ImGui::PushID("sst-window-actions");
                auto *tabBar = window->DockNode->TabBar;
                float trailingRight = 0.0f;
                for (const auto &tab : tabBar->Tabs)
                    if (tab.Flags & ImGuiTabItemFlags_Trailing)
                        trailingRight = std::max(trailingRight, tab.Offset + tab.Width);
                // ImGui packs trailing tabs beside the titles; keep window actions at the right edge.
                const float offset = tabBar->BarRect.GetWidth() - trailingRight;
                for (auto &tab : tabBar->Tabs)
                    if (tab.Flags & ImGuiTabItemFlags_Trailing) tab.Offset += offset;
                auto button = [&](const char *icon, const char *tooltip, WindowAction action, bool enabled) {
                    if (!enabled) return;
                    if (ImGui::TabItemButton(icon, ImGuiTabItemFlags_Trailing | ImGuiTabItemFlags_NoTooltip)) Request({action});
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tooltip);
                };
                button(ICON_FA_WINDOW_MINIMIZE, "Minimize", WindowAction::Minimize, m_Capabilities.minimizable);
                button(maximized ? ICON_FA_WINDOW_RESTORE : ICON_FA_WINDOW_MAXIMIZE, maximized ? "Restore" : "Maximize",
                    WindowAction::Maximize, m_Capabilities.maximizable && !locked && !m_State.pinned);
                button(ICON_FA_THUMBTACK, m_State.pinned ? "Unpin" : "Pin", WindowAction::Pin, m_Capabilities.pinnable && !locked);
                button(ICON_FA_XMARK, "Close", WindowAction::Close, m_Capabilities.closable);
                ImGui::PopID();
                ImGui::DockNodeEndAmendTabBar();
            }
            else if (!window->DockNode)
            {
                auto bar = window->TitleBarRect();
                const float size = bar.GetHeight();
                float right = bar.Max.x;
                for (auto [label, action, enabled, tooltip] : {
                    std::tuple{ICON_FA_XMARK, WindowAction::Close, m_Capabilities.closable, "Close"},
                    std::tuple{ICON_FA_THUMBTACK, WindowAction::Pin, m_Capabilities.pinnable && !locked, m_State.pinned ? "Unpin" : "Pin"},
                    std::tuple{maximized ? ICON_FA_WINDOW_RESTORE : ICON_FA_WINDOW_MAXIMIZE, WindowAction::Maximize, m_Capabilities.maximizable && !locked && !m_State.pinned, maximized ? "Restore" : "Maximize"},
                    std::tuple{ICON_FA_WINDOW_MINIMIZE, WindowAction::Minimize, m_Capabilities.minimizable, "Minimize"}})
                {
                    const ImRect rect(ImVec2(right - size, bar.Min.y), ImVec2(right, bar.Max.y));
                    if (chromeButton(window, label, rect, enabled, tooltip)) Request({action});
                    right -= size;
                }
            }
            RenderContent();
        }
        else OnContentSkipped();
        ImGui::End();
        if (maximized) window->DockId = m_State.dockId; // Preserve the native INI reference as well as Core state.
    }

    bool WindowWorkspace::PrepareAutoHide(EditorWindow &window)
    {
        const auto zone=ZoneOf(window);
        m_AutoHidden[window.GetId()]=zone;
        if (m_SlideOut!=window.GetId()) return false;
        auto *main=ImGui::DockBuilderGetNode(MainDockId);
        if (!main) return false;
        auto pos=main->Pos,size=main->Size;
        if(zone==DockZone::Bottom){size.y=std::min(size.y,280.f);pos.y+=main->Size.y-size.y;}
        else {size.x=std::min(size.x,360.f);if(zone==DockZone::Right)pos.x+=main->Size.x-size.x;}
        ImGui::SetNextWindowDockID(0,ImGuiCond_Always);
        ImGui::SetNextWindowPos(pos);ImGui::SetNextWindowSize(size);
        return true;
    }
    void WindowWorkspace::RenderDockZones()
    {
        if(!m_Zones)return;
        if(!m_LoadBuiltinRequested.empty()){WindowRequest r{WindowAction::LoadWorkspace};r.shortName=std::exchange(m_LoadBuiltinRequested,{});(void)WorkspaceOperation(r);}
        if(m_BuildZonesRequested)BuildDefaultDockZones();
        if(m_ArrangeRequested){const auto action=*m_ArrangeRequested;m_ArrangeRequested.reset();(void)ArrangeDocuments(action);}
        if(!ImGui::DockBuilderGetNode(MainDockId))return;
        const auto windows=Windows();
        for(auto &w:windows)w->m_Workspace=weak_from_this();
        for(auto it=m_AutoHidden.begin();it!=m_AutoHidden.end();) {
            if(IsZonePinned(it->second)) {
                if(auto w=Find(it->first)){auto s=w->GetState();s.dockId=ZoneNode(it->second);w->ApplyState(s);}
                it=m_AutoHidden.erase(it);
            } else ++it;
        }
        ImGuiWindowClass hostClass;hostClass.DockNodeFlagsOverrideSet=ImGuiDockNodeFlags_NoTabBar;
        ImGui::SetNextWindowClass(&hostClass);
        ImGui::SetNextWindowDockID(m_ZoneNodes[0],ImGuiCond_Always);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(0,0));
        ImGui::Begin("Main area###sst-main-area",nullptr,ImGuiWindowFlags_NoTitleBar|ImGuiWindowFlags_NoCollapse|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::DockSpace(MainDockId,ImVec2(0,0),ImGuiDockNodeFlags_None);
        ImGui::End();ImGui::PopStyleVar();
        if(m_SlideOut && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId)) {
            auto w=Find(m_SlideOut);auto *native=w?ImGui::FindWindowByName(w->ImGuiName().c_str()):nullptr;
            if(native && !native->Rect().Contains(ImGui::GetMousePos()))m_SlideOut=0;
        }
        for(int i=0;i<3;++i) {
            const auto zone=DockZone(i+1);
            auto *node=ImGui::DockBuilderGetNode(ZoneNode(zone));if(!node)continue;
            const bool collapsed=!m_ZonePinned[i];
            if(collapsed!=m_ZoneCollapsed[i] && node->ParentNode) {
                const auto axis=zone==DockZone::Bottom?ImGuiAxis_Y:ImGuiAxis_X;
                auto *sibling=node->ParentNode->ChildNodes[node->ParentNode->ChildNodes[0]==node?1:0];
                const float total=node->SizeRef[axis]+sibling->SizeRef[axis];
                if(collapsed && node->Size[axis]>45)m_ZoneExtent[i]=node->Size[axis];
                node->SizeRef[axis]=collapsed?ImGui::GetFrameHeight()+8:std::min(m_ZoneExtent[i],total*.6f);
                sibling->SizeRef[axis]=std::max(1.f,total-node->SizeRef[axis]);
                node->WantLockSizeOnce=false;sibling->WantLockSizeOnce=false;m_ZoneCollapsed[i]=collapsed;
            }
            if(collapsed) {
                ImGui::SetNextWindowClass(&hostClass);ImGui::SetNextWindowDockID(node->ID,ImGuiCond_Always);
                const std::string name="##sst-zone-strip-"+std::to_string(i);
                ImGui::Begin(name.c_str(),nullptr,ImGuiWindowFlags_NoTitleBar|ImGuiWindowFlags_NoCollapse|ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
                ImGui::PushID(i);
                if(ImGui::SmallButton(ICON_FA_THUMBTACK)) {WindowRequest r{WindowAction::ToggleZonePin};r.zone=zone;(void)Execute(r);}
                if(ImGui::IsItemHovered())ImGui::SetTooltip("Pin zone");
                for(auto &w:windows)if(w->IsVisible() && ZoneOf(*w)==zone) {
                    m_AutoHidden[w->GetId()]=zone;
                    ImGui::PushID(int(w->GetId()));
                    const std::string label=std::string(ICON_FA_WINDOW_MAXIMIZE " ")+w->GetTitle();
                    if(zone==DockZone::Bottom) {ImGui::SameLine();if(ImGui::SmallButton(label.c_str()))m_SlideOut=w->GetId();}
                    else {
                        const float length=ImGui::CalcTextSize(label.c_str()).x+12;
                        const auto pos=ImGui::GetCursorScreenPos();
                        if(ImGui::InvisibleButton("tab",ImVec2(ImGui::GetTextLineHeight()+6,length)))m_SlideOut=w->GetId();
                        auto *draw=ImGui::GetWindowDrawList();const int start=draw->VtxBuffer.Size;
                        // Generate the complete horizontal text before rotating into the narrow strip.
                        draw->PushClipRect(pos,ImVec2(pos.x+length+20,pos.y+length+20),false);
                        draw->AddText(ImVec2(pos.x+3,pos.y+6),ImGui::GetColorU32(ImGuiCol_Text),label.c_str());
                        for(int v=start;v<draw->VtxBuffer.Size;++v) {auto &p=draw->VtxBuffer[v].pos;const auto dx=p.x-pos.x,dy=p.y-pos.y;p=ImVec2(pos.x+ImGui::GetTextLineHeight()+3-dy,pos.y+dx);}
                        draw->PopClipRect();
                    }
                    ImGui::PopID();
                }
                ImGui::PopID();ImGui::End();
            } else {
                const char *names[]={"Left","Right","Bottom"};
                const ImVec2 pos(node->Pos.x+node->Size.x-25,node->Pos.y);
                ImGui::SetNextWindowPos(pos);ImGui::SetNextWindowSize(ImVec2(25,ImGui::GetFrameHeight()));
                const std::string name="##sst-zone-pin-"+std::to_string(i);
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(0,0));
                ImGui::Begin(name.c_str(),nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoMove);
                ImGui::PushID(i);
                if(ImGui::SmallButton(ICON_FA_THUMBTACK)){WindowRequest r{WindowAction::ToggleZonePin};r.zone=zone;(void)Execute(r);}
                if(ImGui::IsItemHovered())ImGui::SetTooltip("Auto-hide %s zone",names[i]);
                ImGui::PopID();ImGui::End();ImGui::PopStyleVar();
            }
        }
    }

    void WindowWorkspace::RenderContextMenu(EditorWindow &window)
    {
        const auto id = window.GetId();
        const auto state = window.GetState();
        const auto &cap = window.Capabilities();
        auto item = [&](const char *label, WindowAction action, bool enabled = true, bool selected = false) {
            if (ImGui::MenuItem(label, nullptr, selected, enabled)) (void)Execute({action, id});
        };
        ImGui::TextDisabled("%s", state.longName.c_str());
        ImGui::Separator();
        item("Minimize", WindowAction::Minimize, cap.minimizable);
        item(state.mode == WindowMode::Maximized ? "Restore" : "Maximize", WindowAction::Maximize, cap.maximizable && !m_Locked && !state.pinned);
        item("Pin", WindowAction::Pin, cap.pinnable && !m_Locked, state.pinned);
        if (ImGui::MenuItem("Rename...", nullptr, false, cap.renamable))
        {
            m_RenameId = id;
            std::snprintf(m_ShortName.data(), m_ShortName.size(), "%s", state.shortName.c_str());
            std::snprintf(m_LongName.data(), m_LongName.size(), "%s", state.longName.c_str());
        }
        item("Duplicate", WindowAction::Duplicate, cap.duplicable);
        if (m_Zones && ImGui::BeginMenu("Move to", cap.dockable && !m_Locked && !state.pinned)) {
            for (auto [label,zone]:{std::pair{"Main area",DockZone::Main},std::pair{"Left",DockZone::Left},std::pair{"Right",DockZone::Right},std::pair{"Bottom",DockZone::Bottom},std::pair{"Float",DockZone::Float}})
                if(ImGui::MenuItem(label)) {WindowRequest r{WindowAction::MoveTo,id};r.zone=zone;(void)Execute(r);}
            ImGui::EndMenu();
        }
        item("Float", WindowAction::Float, cap.dockable && !m_Locked && !state.pinned);
        if (ImGui::BeginMenu("Dock to...", cap.dockable && !m_Locked && !state.pinned))
        {
            const auto *viewport = ImGui::GetMainViewport();
            if (ImGui::MenuItem("Application")) { WindowRequest r{WindowAction::Dock, id}; r.dockId = viewport->ID; (void)Execute(r); }
            for (auto &target : Windows()) if (target->GetId() != id && target->IsVisible())
            {
                auto *targetWindow = ImGui::FindWindowByName(target->ImGuiName().c_str());
                if (!targetWindow || !targetWindow->DockNode) continue;
                ImGui::PushID(static_cast<int>(target->GetId()));
                if (ImGui::MenuItem(target->GetTitle().c_str()))
                { WindowRequest r{WindowAction::Dock, id}; r.dockId = targetWindow->DockId; (void)Execute(r); }
                ImGui::PopID();
            }
            ImGui::EndMenu();
        }
        item("Show in Project Explorer", WindowAction::Reveal, cap.projectItem);
        ImGui::Separator();
        item("Close", WindowAction::Close, cap.closable);
        item("Close others", WindowAction::CloseOthers);
        item("Close all of this type", WindowAction::CloseType);
    }

    void WindowWorkspace::RenderMenu()
    {
        if (!ImGui::BeginMenu("Window")) return;
        const auto list=[&](std::optional<PanelKind> kind) { for (auto &window : Windows())
        {
            if (window->GetTitle().empty()) continue;
            if (auto hosted = std::dynamic_pointer_cast<HostedEditorWindow>(window); hosted && !hosted->claimed) continue;
            if(kind && window->Capabilities().kind!=*kind)continue;
            ImGui::PushID(static_cast<int>(window->GetId()));
            auto state = window->GetState();
            const auto label = state.shortName + (window->IsDirty() ? " *" : "") +
                (state.mode == WindowMode::Minimized ? " (minimized)" : "");
            if (ImGui::MenuItem(label.c_str(), nullptr, window->IsVisible())) (void)Execute({WindowAction::Activate, window->GetId()});
            ImGui::PopID();
        }
        };
        if(m_Zones) {
            if(ImGui::BeginMenu("Documents")){list(PanelKind::Document);ImGui::EndMenu();}
            if(ImGui::BeginMenu("Tools")){list(PanelKind::Tool);ImGui::EndMenu();}
        } else list(std::nullopt);
        if(auto commands=m_Commands.lock())RenderCommandMenuItems(*commands,"Window/");
        ImGui::Separator();
        const auto focused=Find(m_Active);
        if(m_Zones && focused && ImGui::BeginMenu("Active window")) {RenderContextMenu(*focused);ImGui::EndMenu();}
        if(ImGui::MenuItem("Duplicate",nullptr,false,focused && focused->Capabilities().duplicable)) (void)Execute({WindowAction::Duplicate,m_Active});
        if (ImGui::MenuItem("Cascade")) (void)Execute({WindowAction::Cascade});
        for (auto [label,action]:{std::pair{m_Zones?"Tile Horizontally":"Tile horizontally",WindowAction::TileHorizontal},std::pair{m_Zones?"Tile Vertically":"Tile vertically",WindowAction::TileVertical},std::pair{"Tile Grid",WindowAction::TileGrid},std::pair{"Tabbed",WindowAction::Tabbed},std::pair{"Show minimized",WindowAction::ShowMinimized},std::pair{"Arrange as Grid",WindowAction::ArrangeGrid},std::pair{"Minimize All",WindowAction::MinimizeAll},std::pair{"Restore All",WindowAction::RestoreAll}})
            if((m_Zones || action!=WindowAction::TileGrid) && ImGui::MenuItem(label)) (void)Execute({action});
        if(ImGui::MenuItem("Reset layout"))(void)Execute({WindowAction::ResetLayout});
        if(ImGui::MenuItem("Lock layout",nullptr,m_Locked))(void)Execute({WindowAction::LockLayout});
        if(ImGui::BeginMenu("Workspace")) {
            for(const auto &[name,ids]:m_Builtins)if(ImGui::MenuItem(name.c_str(),nullptr,name==m_ActiveWorkspace)){WindowRequest r{WindowAction::LoadWorkspace};r.shortName=name;(void)Execute(r);}
            for(const auto &[name,data]:m_Workspaces)if(ImGui::MenuItem(name.c_str(),nullptr,name==m_ActiveWorkspace)){WindowRequest r{WindowAction::LoadWorkspace};r.shortName=name;(void)Execute(r);}
            ImGui::Separator();
            ImGui::TextUnformatted("Name");ImGui::SameLine();ImGui::InputText("##workspace-name",m_WorkspaceName.data(),m_WorkspaceName.size());
            if(ImGui::MenuItem("Save as...",nullptr,false,m_WorkspaceName[0]!='\0')){WindowRequest r{WindowAction::SaveWorkspace};r.shortName=m_WorkspaceName.data();(void)Execute(r);}
            if(ImGui::MenuItem("Rename",nullptr,false,m_Workspaces.contains(m_ActiveWorkspace) && m_WorkspaceName[0]!='\0')){WindowRequest r{WindowAction::RenameWorkspace};r.shortName=m_ActiveWorkspace;r.longName=m_WorkspaceName.data();(void)Execute(r);}
            if(ImGui::MenuItem("Delete",nullptr,false,m_Workspaces.contains(m_ActiveWorkspace))){WindowRequest r{WindowAction::DeleteWorkspace};r.shortName=m_ActiveWorkspace;(void)Execute(r);}
            if(ImGui::MenuItem("Reset to default"))(void)Execute({WindowAction::ResetLayout});
            ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }

    void WindowWorkspace::RenderOverlays()
    {
        if(m_Zones && GImGui->OpenPopupStack.empty())for(int i=0;i<3;++i)
            if(auto *pin=ImGui::FindWindowByName(("##sst-zone-pin-"+std::to_string(i)).c_str());pin && pin->Active)ImGui::BringWindowToDisplayFront(pin);
        const auto windows = Windows();
        const auto *viewport = ImGui::GetMainViewport();
        SetAvailableArea(viewport->WorkPos.x, viewport->WorkPos.y, viewport->WorkSize.x,
            viewport->WorkSize.y - ImGui::GetFrameHeightWithSpacing());
        for (auto &window : windows)
        {
            window->m_Workspace = weak_from_this();
            // ImGui can merge an empty dock after Cascade, including settings-only hosted windows.
            if (!m_RestoreArrangement && window->m_State.dockId && !ImGui::DockBuilderGetNode(window->m_State.dockId)) {
                const auto* native=ImGui::FindWindowByName(window->ImGuiName().c_str());
                const auto* settings=ImGui::FindWindowSettingsByID(ImHashStr(window->ImGuiName().c_str()));
                const auto dock=native && ImGui::DockBuilderGetNode(native->DockId)?native->DockId:settings?settings->DockId:0;
                window->m_State.dockId=ImGui::DockBuilderGetNode(dock)?dock:0;
            }
            if (auto *gui = ImGui::FindWindowByName(window->ImGuiName().c_str()))
            {
                if (window->GetState().pinned && window->IsVisible() && !gui->DockNode && GImGui->OpenPopupStack.empty())
                    ImGui::BringWindowToDisplayFront(gui);
                if (window->GetId() == m_Active && m_FocusRequested)
                { ImGui::FocusWindow(gui); if(gui->DockNode && gui->DockNode->TabBar)gui->DockNode->TabBar->NextSelectedTabId=gui->TabId; m_FocusRequested = false; }
            }
        }
        if (ImGui::GetTime() < m_GroupNoticeUntil) {
            ImGui::SetNextWindowPos(viewport->WorkPos);
            ImGui::Begin("Group status###sst-group-status", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking);
            ImGui::TextUnformatted("Main group does not exist.");
            ImGui::End();
        }
        if (m_Locked)
        {
            ImGui::SetNextWindowViewport(viewport->ID);
            ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - 12, viewport->WorkPos.y + 8), ImGuiCond_Always, ImVec2(1, 0));
            ImGui::Begin("Layout lock###sst-layout-lock", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove);
            if (GImGui->OpenPopupStack.empty()) ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
            if (ImGui::SmallButton(ICON_FA_LOCK " Layout locked - Unlock")) (void)Execute({WindowAction::LockLayout});
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Layout is locked: moving, resizing and docking are disabled. Click to unlock.");
            if (ImGui::GetTime() < m_LockNoticeUntil) ImGui::TextUnformatted("Unlock layout to move this window.");
            ImGui::End();
        }
        // shortcut: one-row minimized strip; add scrolling when apps routinely minimize many views.
        if (std::any_of(windows.begin(), windows.end(), [](const auto &w) { return w->IsVisible() && w->GetState().mode == WindowMode::Minimized; }))
        {
            ImGui::SetNextWindowViewport(viewport->ID);
            ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x, viewport->WorkPos.y + viewport->WorkSize.y - ImGui::GetFrameHeightWithSpacing()));
            ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x, ImGui::GetFrameHeightWithSpacing()));
            ImGui::Begin("Minimized windows###sst-minimized", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove);
            for (auto &window : windows) if (window->IsVisible() && window->GetState().mode == WindowMode::Minimized)
            {
                ImGui::PushID(static_cast<int>(window->GetId()));
                if (ImGui::SmallButton(window->GetTitle().c_str())) (void)Execute({WindowAction::Activate, window->GetId()});
                ImGui::PopID(); ImGui::SameLine();
            }
            ImGui::End();
        }
        if (m_RenameId) { ImGui::OpenPopup("Rename window"); m_RenameOpenId = std::exchange(m_RenameId, 0); }
        if (ImGui::BeginPopupModal("Rename window", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::TextUnformatted("Short name"); ImGui::SameLine(); ImGui::InputText("##short-name", m_ShortName.data(), m_ShortName.size());
            ImGui::TextUnformatted("Long name"); ImGui::SameLine(); ImGui::InputText("##long-name", m_LongName.data(), m_LongName.size());
            if (ImGui::Button("Apply"))
            {
                WindowRequest r{WindowAction::Rename, m_RenameOpenId}; r.shortName = m_ShortName.data(); r.longName = m_LongName.data();
                if (Execute(r)) ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine(); if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
            if (!m_Error.empty()) ImGui::TextWrapped("%s", m_Error.c_str());
            ImGui::EndPopup();
        }
        if (m_PendingClose) ImGui::OpenPopup("Unsaved window data");
        if (ImGui::BeginPopupModal("Unsaved window data", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::TextUnformatted("These windows contain unsaved data. Close them?");
            for (auto &window : windows) if (window->IsDirty()) ImGui::BulletText("%s", window->GetTitle().c_str());
            ImGui::TextUnformatted("Closing hides the view. Save document data through the application.");
            if (ImGui::Button("Close windows") && m_PendingClose)
            { auto r = *m_PendingClose; m_PendingClose.reset(); r.confirmed = true; (void)Execute(r); ImGui::CloseCurrentPopup(); }
            ImGui::SameLine(); if (ImGui::Button("Cancel")) { m_PendingClose.reset(); m_Error.clear(); ImGui::CloseCurrentPopup(); }
            ImGui::EndPopup();
        }
    }

    Result<void> WindowWorkspace::WorkspaceOperation(const WindowRequest &request)
    {
        if (!validName(request.shortName)) return workspaceInvalid("Invalid workspace name.");
        if (request.action == WindowAction::RenameWorkspace || request.action == WindowAction::DeleteWorkspace)
        {
            auto it = m_Workspaces.find(request.shortName);
            if (it == m_Workspaces.end()) return workspaceInvalid("Select a saved workspace.");
            if (request.action == WindowAction::RenameWorkspace) {
                if (!validName(request.longName) || m_Workspaces.contains(request.longName) || m_Builtins.contains(request.longName)) return workspaceInvalid("Workspace name is already used or invalid.");
                m_Workspaces.emplace(request.longName, std::move(it->second));
            }
            m_Workspaces.erase(it);
            if (m_ActiveWorkspace == request.shortName) m_ActiveWorkspace = request.action == WindowAction::RenameWorkspace ? request.longName : std::string{};
            return {};
        }
        if (!ImGui::GetCurrentContext()) return workspaceInvalid("Workspace operations require ImGui.");
        if (request.action == WindowAction::SaveWorkspace) {
            if (m_Builtins.contains(request.shortName)) return workspaceInvalid("Use a new name for a built-in workspace.");
            m_ActiveWorkspace = request.shortName;
            m_Workspaces[request.shortName] = {CaptureLayout(), CaptureImGuiLayout()}; return {};
        }
        if (const auto it = m_Workspaces.find(request.shortName); it != m_Workspaces.end()) {
            auto result = LoadLayout(it->second.first);
            if (!result) return result;
            RestoreImGuiLayout(*it->second.second);
            m_ActiveWorkspace = request.shortName; return {};
        }
        if (const auto it = m_Builtins.find(request.shortName); it != m_Builtins.end()) {
            if (!GImGui->WithinFrameScope) {m_LoadBuiltinRequested=request.shortName;return {};}
            ResetWindowStates(); BuildDefaultDockZones();
            m_ActiveWorkspace = request.shortName;
            m_ZonePinned=it->second.pins;
            if(it->second.focus)(void)Apply({WindowAction::Activate,it->second.focus});
            if (!it->second.documents.empty()) {
                for (auto &w : Windows()) if (w->Capabilities().kind == PanelKind::Document) w->SetVisible(std::find(it->second.documents.begin(),it->second.documents.end(),w->GetId()) != it->second.documents.end());
                return ArrangeDocuments(it->second.arrangement);
            }
            if (m_Zones) return ArrangeDocuments(it->second.arrangement);
            return {};
        }
        return workspaceInvalid("Workspace does not exist.");
    }
    std::string WindowWorkspace::SettingsPayload() const
    {
        if (!m_FrozenSettings.empty()) return m_FrozenSettings;
        nlohmann::json named = nlohmann::json::object();
        for (const auto &[name, saved] : m_Workspaces) named[name] = {SaveLayout(saved.first, false), EncodeImGuiLayout(*saved.second)};
        return nlohmann::json{{"state", Save()}, {"workspaces", std::move(named)}}.dump();
    }
    void WindowWorkspace::FreezeSettings() { m_FrozenSettings = SettingsPayload(); }
    void WindowWorkspace::InstallSettingsHandler()
    {
        if (!ImGui::GetCurrentContext() || ImGui::FindSettingsHandler("SSTWindows")) return;
        ImGuiSettingsHandler handler;
        handler.TypeName = "SSTWindows"; handler.TypeHash = ImHashStr(handler.TypeName); handler.UserData = this;
        handler.ClearAllFn = [](ImGuiContext *, ImGuiSettingsHandler *h) {
            auto &workspace = *static_cast<WindowWorkspace *>(h->UserData);
            workspace.ResetWindowStates();
        };
        handler.ReadOpenFn = [](ImGuiContext *, ImGuiSettingsHandler *h, const char *name) -> void * {
            return std::strcmp(name, "Workspace") == 0 ? h->UserData : nullptr;
        };
        handler.ReadLineFn = [](ImGuiContext *, ImGuiSettingsHandler *, void *entry, const char *line) {
            if (std::strncmp(line, "Data=", 5) == 0) static_cast<WindowWorkspace *>(entry)->m_PendingSettings = line + 5;
        };
        handler.ApplyAllFn = [](ImGuiContext *, ImGuiSettingsHandler *h) {
            auto &workspace = *static_cast<WindowWorkspace *>(h->UserData);
            if (workspace.m_PendingSettings.empty()) return;
            try
            {
                const auto data = nlohmann::json::parse(std::exchange(workspace.m_PendingSettings, {}));
                decltype(workspace.m_Workspaces) named;
                for (const auto &[name, saved] : data.at("workspaces").items()) {
                    auto layout = workspace.ParseLayout(saved.at(0).get<std::string>());
                    if (!layout) throw std::runtime_error(layout.Error().userMessage);
                    named[name] = {std::move(*layout), DecodeImGuiLayout(saved.at(1).get<std::string>())};
                }
                const auto result = workspace.Load(data.at("state").get<std::string>());
                if (result) workspace.m_Workspaces = std::move(named);
                else workspace.m_Error = result.Error().userMessage;
            }
            catch (const std::exception &e) { workspace.m_Error = e.what(); }
        };
        handler.WriteAllFn = [](ImGuiContext *, ImGuiSettingsHandler *h, ImGuiTextBuffer *out) {
            auto &workspace = *static_cast<WindowWorkspace *>(h->UserData);
            if (workspace.m_CapturingIni) return;
            out->appendf("[SSTWindows][Workspace]\nData=%s\n\n", workspace.SettingsPayload().c_str());
            // OWN1210_50: the project arrangement used to be written only by File > Save, so reopening a project brought back
            // the layout of its last save. The capture uses a temporary context, so it cannot re-enter this handler.
            if (!workspace.m_SessionProject.empty() && std::filesystem::exists(workspace.m_SessionProject))
                if (const auto saved = workspace.SaveProjectSession(workspace.m_SessionProject, workspace.CaptureProjectSession()); !saved)
                    workspace.m_Error = saved.Error().userMessage;
        };
        ImGui::AddSettingsHandler(&handler);
        ImGuiContextHook hook{};
        hook.Type=ImGuiContextHookType_NewFramePre;hook.UserData=this;
        hook.Callback=[](ImGuiContext*, ImGuiContextHook* hook) {
            auto& workspace=*static_cast<WindowWorkspace*>(hook->UserData);
            if (auto layout=std::exchange(workspace.m_RestoreArrangement,{})) RestoreImGuiLayout(*layout);
            const auto requests=std::exchange(workspace.m_LayoutRequests,{});
            workspace.m_ApplyingLayout=true;
            for (const auto& request : requests) (void)workspace.Execute(request);
            workspace.m_ApplyingLayout=false;
        };
        m_LayoutHook=ImGui::AddContextHook(GImGui,&hook);
        // Core Input owns window switching; avoid a second ImGui Ctrl+Tab handler.
        GImGui->ConfigNavWindowingKeyNext = GImGui->ConfigNavWindowingKeyPrev = 0;
        // A startup layout may have arrived before this handler existed: apply only its [SSTWindows] entry. Reloading the whole ini
        // here (first EditorLayer frame) ran Docking's ReadInit, which clears every dock node after DockSpaceOverViewport had
        // already bound the dockspace this frame: every app restarted with a collapsed dock tree (OWN1210_50).
        const std::string ini = GImGui->SettingsIniData.c_str();
        if (const auto section = ini.find("[SSTWindows][Workspace]"); section != std::string::npos)
            if (const auto data = ini.find("Data=", section); data != std::string::npos) {
                const auto end = ini.find_first_of("\r\n", data);
                m_PendingSettings = ini.substr(data + 5, end == std::string::npos ? std::string::npos : end - data - 5);
                if (auto *installed = ImGui::FindSettingsHandler("SSTWindows")) installed->ApplyAllFn(GImGui, installed);
            }
    }
    void WindowWorkspace::RestoreDefaultLayoutIfNeeded(std::string_view typePrefix)
    {
        if (m_DefaultLayoutChecked || !m_DefaultLayout || !ImGui::GetCurrentContext()) return;
        bool found = false, hasLayout = false;
        for (const auto& window : Windows()) {
            if (window->Capabilities().auxiliary || !window->GetType().starts_with(typePrefix)) continue;
            found = true;
            const auto* saved = ImGui::FindWindowSettingsByID(ImHashStr(window->ImGuiName().c_str()));
            hasLayout |= saved && !saved->WantDelete;
        }
        if (!found) return; // Hosts may register their windows after the first frame.
        m_DefaultLayoutChecked = true;
        // Floating, hidden and maximized windows are valid saved user layouts.
        if (!hasLayout) (void)Execute({WindowAction::ResetLayout});
    }
    void WindowWorkspace::RemoveSettingsHandler()
    {
        if (ImGui::GetCurrentContext()) {
            if (m_LayoutHook) ImGui::RemoveContextHook(GImGui,m_LayoutHook);
            ImGui::RemoveSettingsHandler("SSTWindows");
        }
        m_LayoutHook=0;
    }
}
