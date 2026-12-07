# SST editor windows

`Panels/EditorWindow.hpp` is the base for new application windows. The native OS window remains `SST::Window`; `IPanel` supports gradual migration. `EditorLayer::RegisterPanel<T>()` owns windows and assigns monotonic IDs. Renaming preserves `###sst-window-ID`. Keep built-in registration order stable; recreate project-owned windows with saved IDs through `EditorLayer::RegisterWindow(window, savedId)` after registering built-in app windows, before restoring layout.

## Write a window

```cpp
class Results final : public SST::EditorWindow {
public:
    Results() : EditorWindow("app.results", "Results", true, {.duplicable = true}) {}
    SST::WindowDuplicate Duplicate() const override {
        return {SST::CreateRef<Results>(*this), {}};
    }
protected:
    void RenderContent() override { /* widgets; no window Begin/End */ }
};
// application.GetEditorLayer().RegisterPanel<Results>();
```

Auxiliary windows declare `{.auxiliary = true}`. They start hidden and are excluded from persisted workspaces. Optional `openCommand` / `closeCommand` IDs follow successful Core command execution (for example, preview / confirm import); failed confirmation keeps the window open. Hosted dialogs use `ImGuiWindowFlags_NoSavedSettings` for the same persistence policy. Other hosted views retain normal layout persistence.

The base supplies Begin/End, title buttons, dock-tab actions and context menu. Declare capabilities in the constructor. Override `RenderContextMenu()` to append app items, `RevealInProject()` to select the backing object, and `IsDirty()` to read document state. Closing hides the view and preserves data; dirty close/bulk close requires confirmation. Document saving belongs to the application.

Window and dock-tab labels start with the window icon, before the short title. Minimize, maximize/restore, pin and close stay at the right edge of the title/tab bar. The icon is display text; `###sst-window-ID` remains the stable ImGui identity. Dock actions share the dock node's ID scope so switching active tabs preserves their IDs.

## Commands and factories

Use `editor.GetWindows()->Execute(WindowRequest{WindowAction::Minimize, id})`. Chrome routes through Core Commands (`window.action`) and the shared UndoStack. Core Input registers `window.next` / `window.previous` on Ctrl+Tab / Ctrl+Shift+Tab; user keymaps can override them. `GetState()` exposes short/long names, mode/restore mode, visibility, pin, geometry and dock ID (0 = floating). `ApplyState()` is for initialization/restoration.

`Duplicate()` returns a new, unregistered view (ID 0). The base copy constructor resets identity/runtime binding. For engine-owned data, also return an **undoable `contentCommand`**: it executes before view registration and shares one Undo/Redo record with view removal/restoration. It may bind the new view to its new engine object. Execute/Undo/Redo must be transactional on failure; Redo restores the same object ID. `IPanel::Clone()` is disabled to prevent bypassing engine Undo.

## Persistence

`Save()` / `Load(json)` work without ImGui and belong in project IO; PrototypeTemplate demonstrates UI-thread capture before a background save and restoration after successful open. Applications own document content. `CaptureLayout()` / `LoadLayout()` retain typed window and view snapshots for workspace switching. `CaptureViewState()` / `RestoreViewState()` exchange owned C++ view objects (`std::any` supports heterogeneous window types); validate before mutation and accept your own captured state for rollback. `EncodeViewState()` / `DecodeViewState()` are used only by layout file IO. Named workspaces retain native ImGui window, table and docking settings; INI conversion occurs at the settings handler.

On Windows, each executable keeps its layout at `%LOCALAPPDATA%/Semiconductor Studio/<executable-stem>/imgui.ini`; an existing portable layout is copied on first use. Screenshot runs retain their portable layout path, so existing sandboxed captures do not modify the user profile. Core saves changed settings periodically and on shutdown. `app.layout.reset` is shared by Window > Reset layout and `sst_application.execute` (JSON); it also works on a headless workspace. It clears docking and restores the registered window defaults, including visibility and pin/maximize state.

The `SSTWindows` settings handler adds state and named workspaces to the existing layout INI, using Core IO/config persistence. INI owns the dock tree; headless JSON owns window state. Named workspaces contain layout/view options, not document snapshots. Invalid/conflicting IDs, types and state are rejected. View-only copies can be recreated by the factory; project IO must restore engine-backed copies first. Windows missing from an older workspace are retained. Editor detach freezes state for ImGuiLayer's final save.

## Migration and limits

PlotLab and JFM application panels use the shared chrome. Static panels implement `RenderContent`; `HostedWindows` adapts dynamic windows whose contents must stay in their owner's current document/undo scope. Call `BeginFrame`, synchronous `Render` callbacks, then `EndFrame` to unregister removed views. Hosted entries participate in WindowWorkspace commands and persistence, while their registry render is empty to avoid drawing twice. No callback or document reference is retained by the registry. `OnContentSkipped` lets static panels finish pending undo groups or release input contexts when hidden/minimized.

Existing identities remain unchanged for hosted views; duplicated owners receive separate IDs. Static panels with plain legacy names import their INI geometry and dock ID into `###sst-window-ID` on first render. The hosted factory restores workspace entries before owners reattach their content. JFM's standalone `solver-to-integrate/gui.cpp` is outside the application build and retains its own windows.

No ImGui patch. Pin freezes floating geometry and preserves docking; maximize uses the main viewport and retains the docking reference for restore. Arrangement skips pinned/minimized/closed views. The minimized strip has one row. Short names label titles; long names appear in context menus. Proposal removal points are listed in WindowChromeLab/REPORT.md.

## Dock zones (opt-in)
Call `editor.GetWindows()->EnableDockZones()` before the first frame; other apps keep their current layout.
Register an `EditorWindow` with `WindowCapabilities{.kind=PanelKind::Document,.home=DockZone::Main}` (tools use Left/Right/Bottom).
The existing `editor.RegisterWindow(window)` API captures visibility defaults; new windows and Reset use their home.
`RegisterBuiltinWorkspace("Simulation")` uses defaults; pass document IDs for an analysis workspace (shown and tiled as a grid).
Main uses stable `WindowWorkspace::MainDockId`; native floating/viewports and cross-zone dragging remain enabled.
`WindowRequest{WindowAction::MoveTo,id}` plus `.zone` moves a window; Tile/Tabbed affect visible Main documents only.
Side-zone pins control auto-hide; the edge tabs activate overlays, outside clicks dismiss them, and pin restores docking.
Commands, typed undo snapshots and Core INI settings own the state; named workspaces persist per app, project INI wins on open.

Main groups are occupied leaf dock nodes, ordered by row (top to bottom), then left to right within a row.
Ctrl+1 through Ctrl+9 focus the selected tab in that group; missing groups show a short status hint.
Ctrl+E, Ctrl+N / Ctrl+E, Ctrl+P cycle tabs inside the active Main group and wrap; Ctrl+Tab remains global.
These commands appear in Window, Command Palette and Keybindings. Side zones and floating windows are excluded.

## Plot layout and floating-window arrangement

Window > Cascade, Tile horizontally, Tile vertically, Arrange as Grid, Minimize All and Restore All use the existing Core command/undo workspace. Tile horizontally/vertically arrange visible panels docked in the main window; floating windows and floating dockspaces retain their geometry. Cascade, Arrange as Grid, Minimize All and Restore All continue to operate on floating/undocked windows. Pinned and hidden windows retain their state. Arrangements also leave minimized windows in the minimized strip. Floating singleton dock nodes are classified by ImGui's actual DockIsActive state. Named commands are window.cascade, window.tile_horizontal, window.tile_vertical, window.grid, window.minimize_all and window.restore_all.

UI-Library's shared plot editor selects a data frame and draws eight yellow diamond handles. Drag the border to move, a diamond to resize, Shift to preserve aspect, Ctrl to snap to 2% of the page, and Esc to cancel. Preview stays local until release, which dispatches one typed PlotEdit through Core history. PlotLab applies the same gesture to Layer.frame on the graph page, including insets. PlotLab captures editor geometry and series metadata, then draws objects in a transparent child overlay after its layers; inset legends can use the whole graph canvas. Source arrays stay in their renderer. The 3D renderer supplies a typed PlotEditorSurface to the same editor; it shares the frame/legend gestures and suppresses camera input while they are active. Domain hosts use PlotSpec.manualFrame. Set PlotEditorState.layoutEditable=false for a fixed dashboard. ScapsLab's current simulation dashboards retain their fixed plots; its floating windows use the shared Window menu.

ConfigurePlotLayout connects the graph's persisted layoutLocked flag and the existing Core workspace lock to the shared controls. The effective lock is their union; a graph icon cannot unlock the application workspace. The same lock button renders the Core "Layout locked - Unlock" indicator. Number buttons select a layer, their context menu targets that layer, and drag/drop changes the persisted layer order. Legend dragging snaps its box to data-frame corners and edge centres; double-click opens the existing legend editor. Legend position uses top-left data-frame fractions (Y down), so negative values and values above one place it outside the axes. Project files and existing graph-template/default files preserve manual frame, legend position and graph lock. Publication export uses the existing measured LegendLayout and relative anchor.

Python sst_application.execute accepts command_id window.cascade, window.tile_horizontal, window.tile_vertical, window.grid, window.minimize_all and window.restore_all through the existing nanobind edge and Core command registry. The same main-thread requirement and structured errors as app.layout.reset apply; headless hosts can bind a workspace without a native window.

Python PlotSession.edit(layer_id, request) and PlotLab's plot_edit use the same Core command path. Added actions: frame / layer_frame with frame=[left,bottom,width,height] in page fractions, select_layer with target_layer_id, reorder_layer with source_layer_id and target_layer_id, and layout_lock with locked. Legend edits accept legend.relative_position=[x_fraction,y_fraction], or null to restore a preset. A GUI legend drag also captures data_frame=[left,bottom,width,height] fractions to preserve the existing axes geometry. Invalid, non-finite, out-of-page frames and stale/cross-graph layer IDs are rejected atomically.
