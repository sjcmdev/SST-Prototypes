#pragma once

#include <array>
#include <map>
#include <optional>
#include <string_view>
#include <functional>
#include <filesystem>
#include "Core/Commands/CommandRegistry.hpp"
#include "Presentation/Panels/PanelRegistry.hpp"
#include "Presentation/Panels/EditorWindow.hpp"

namespace SST
{
    class KeymapResolver;
    struct ImGuiLayout;
    struct WindowSnapshot
    {
        Ref<const ImGuiLayout> arrangement;
        struct Item { Entry entry; WindowState state; };
        std::vector<Item> items;
        bool locked = false;
        WindowId active = 0;
        std::array<bool, 3> zonePinned{true, true, true};
        std::array<std::uint32_t, 4> zoneNodes{};
        std::string activeWorkspace;
    };

    struct WindowLayout
    {
        struct Item { Entry entry; WindowState state; std::any view; };
        std::vector<Item> items;
        bool locked = false;
        std::array<bool,3> zonePinned{true,true,true};
        std::array<std::uint32_t,4> zoneNodes{};
        std::string activeWorkspace;
        WindowId active = 0;
    };

    struct ProjectWindowSession
    {
        WindowLayout windows;
        Ref<const ImGuiLayout> arrangement;
    };

    class WindowWorkspace : public std::enable_shared_from_this<WindowWorkspace>
    {
    public:
        explicit WindowWorkspace(PanelRegistry &panels) : m_Panels(panels) {}
        Result<void> Bind(Ref<CommandRegistry> commands, Ref<KeymapResolver> keymap);
        Result<void> Execute(WindowRequest request);
        Result<void> Apply(const WindowRequest &request, Unique<ICommand> *contentCommand = nullptr);
        [[nodiscard]] WindowSnapshot Capture() const;
        void Restore(const WindowSnapshot &snapshot);
        [[nodiscard]] WindowLayout CaptureLayout() const;
        Result<void> LoadLayout(const WindowLayout &layout);
        [[nodiscard]] std::string SaveLayout(const WindowLayout &layout, bool projectViews = true) const;
        [[nodiscard]] Result<WindowLayout> ParseLayout(const std::string &json, bool rebind = false) const;
        [[nodiscard]] std::string Save() const;
        Result<void> Load(const std::string &json);
        [[nodiscard]] ProjectWindowSession CaptureProjectSession() const;
        Result<void> SaveProjectSession(const std::filesystem::path&, const ProjectWindowSession&) const;
        Result<void> LoadProjectSession(const std::filesystem::path&);
        // Opt-in live sidecar: while bound, every ImGui settings save (changes, exit) also rewrites <project>.windows.json.
        // Empty path unbinds (new/closed project).
        void BindProjectSession(std::filesystem::path project) { m_SessionProject = std::move(project); }
        [[nodiscard]] const std::filesystem::path &BoundProjectSession() const { return m_SessionProject; }
        bool ClearProjectViewSettings();
        [[nodiscard]] std::vector<Ref<EditorWindow>> Windows() const;
        [[nodiscard]] Ref<EditorWindow> Find(WindowId id) const;
        void RegisterFactory(std::string type, std::function<Ref<EditorWindow>()> factory)
        { m_Factories[std::move(type)] = std::move(factory); }
        [[nodiscard]] bool IsLocked() const { return m_Locked; }
        void SetActive(WindowId id) { if (!m_FocusRequested) m_Active = id; }
        [[nodiscard]] std::vector<std::uint32_t> MainGroups() const;
        void RenderMenu();
        void SetDefaultLayout(std::function<void()> reset) { m_DefaultLayout = std::move(reset); }
        // One startup check; saved user layouts change only through explicit Reset layout.
        void RestoreDefaultLayoutIfNeeded(std::string_view typePrefix = {});
        void RenderOverlays();
        void RenderContextMenu(EditorWindow &window);
        void InstallSettingsHandler();
        void RemoveSettingsHandler();
        void FreezeSettings();
        void SetAvailableArea(float x, float y, float width, float height);
        // Opt-in: existing applications retain their current docking until migrated.
        void EnableDockZones() { m_Zones = true; }
        bool HasDockZones() const { return m_Zones; }
        static constexpr std::uint32_t MainDockId = 0x53535401;
        void RenderDockZones();
        void BuildDefaultDockZones();
        std::uint32_t ZoneNode(DockZone zone) const;
        DockZone ZoneOf(const EditorWindow &window) const;
        bool IsZonePinned(DockZone zone) const;
        bool PrepareAutoHide(EditorWindow &window);
        void RegisterBuiltinWorkspace(std::string name, std::vector<WindowId> documents = {}, WindowId focus = 0, WindowAction arrangement = WindowAction::TileGrid, std::array<bool,3> pins = {true,true,true});
        const std::string &ActiveWorkspace() const { return m_ActiveWorkspace; }
        [[nodiscard]] const std::string &LastError() const { return m_Error; }

    private:
        WindowLayout CaptureLayout(bool projectViews) const;
        Result<void> WorkspaceOperation(const WindowRequest &request);
        void ResetWindowStates();
        std::string SettingsPayload() const;
        PanelRegistry &m_Panels;
        std::map<std::string, std::function<Ref<EditorWindow>()>> m_Factories;
        WeakRef<CommandRegistry> m_Commands;
        std::size_t m_CommandObserver = 0;
        bool m_Locked = false;
        double m_LockNoticeUntil = 0;
        double m_GroupNoticeUntil = 0;
        WindowId m_Active = 0;
        float m_X = 0, m_Y = 30, m_Width = 1280, m_Height = 690;
        std::map<std::string, std::pair<WindowLayout, Ref<const ImGuiLayout>>> m_Workspaces;
        struct BuiltinWorkspace { std::vector<WindowId> documents; WindowId focus=0; WindowAction arrangement=WindowAction::TileGrid; std::array<bool,3> pins{true,true,true}; };
        std::map<std::string, BuiltinWorkspace> m_Builtins;
        std::string m_ActiveWorkspace;
        std::string m_DefaultWorkspace;
        bool m_Zones = false;
        bool m_BuildZonesRequested = false;
        std::optional<WindowAction> m_ArrangeRequested;
        std::string m_LoadBuiltinRequested;
        Ref<const ImGuiLayout> m_RestoreArrangement;
        std::vector<WindowRequest> m_LayoutRequests;
        std::uint32_t m_LayoutHook = 0;
        bool m_ApplyingLayout = false;
        Ref<const ImGuiLayout> CaptureArrangement() const;
        void CollapseDockSubtree(std::uint32_t root, const std::vector<Ref<EditorWindow>>& windows);
        std::array<std::uint32_t, 4> m_ZoneNodes{};
        std::array<bool, 3> m_ZonePinned{true, true, true};
        std::array<bool, 3> m_ZoneCollapsed{};
        std::array<float, 3> m_ZoneExtent{260,260,180};
        WindowId m_SlideOut = 0;
        std::map<WindowId, DockZone> m_AutoHidden;
        Result<void> ArrangeDocuments(WindowAction action);
        Result<void> ArrangeDockedWindows(WindowAction action, const std::vector<Ref<EditorWindow>>& windows, std::uint32_t region);
        std::optional<WindowRequest> m_PendingClose;
        WindowId m_RenameId = 0;
        WindowId m_RenameOpenId = 0;
        bool m_FocusRequested = false;
        std::array<char, 256> m_ShortName{}, m_LongName{}, m_WorkspaceName{};
        std::string m_Error, m_PendingSettings;
        std::string m_FrozenSettings;
        bool m_CapturingIni = false;
        std::filesystem::path m_SessionProject;
        bool m_DefaultLayoutChecked = false;
        std::function<void()> m_DefaultLayout;
    };
}
