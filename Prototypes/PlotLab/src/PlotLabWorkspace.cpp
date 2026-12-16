#include "Vendor/ImGuiNotify/win32Example/fonts/IconsFontAwesome6.h"
#include "PlotLabWorkspace.hpp"
#include "WorksheetPython.hpp"
#include "PlotWorkflowPanel.hpp"
#include "sst/plotlab/host/PlotEditing.hpp"
#include "sst/plotlab/host/GraphExportUi.hpp"
#include "Core/App/Application.hpp"
#include "Core/ScientificRuntime/Python/PythonBridgeBuildConfig.hpp"
#include "Core/Presentation/EditorLayer.hpp"
#include "Core/IO/TextFileIO.hpp"
#include "Core/IO/RecentFiles.hpp"
#include "Core/Input/KeyBinding.hpp"
#include "Core/JobSystem/JobContext.hpp"
#include "Core/Platform/NativeFileDialog.hpp"
#include <algorithm>
#include <charconv>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <imgui.h>
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <limits>
#include <numeric>
#include <random>
#include <imgui_internal.h>
#include <implot.h>
#include <implot_internal.h>
#include <misc/cpp/imgui_stdlib.h>
#include <sst/ui/Plot/ImPlotRenderer.hpp>
#include <sst/ui/Plot/PlotTools.hpp>
#include <sst/ui/Plot/UiStyle.hpp>
#include <sst/ui/Plot/AxisGeometry.hpp>
#include <sst/ui/Plot/SceneRenderer.hpp>
#include <sst/ui/Theme/ScientificPlotPreset.hpp>

namespace SST::Prototypes::PlotLab
{
    namespace {
    std::vector<const pl::LinkSet*> LinkSetsContaining(const pl::Project& p,pl::Id sheet,pl::Id column) {
        std::vector<const pl::LinkSet*> sets;
        for(const auto& set:std::get<pl::Worksheet>(p.object(sheet).data).linkSets)
            if(std::find(set.members.begin(),set.members.end(),column)!=set.members.end()) sets.push_back(&set);
        return sets;
    }
    }
    namespace {
    GraphExportSource WorkspaceExportSource(const Ref<Session>& session,pl::Id graph) {
        const auto weak=WeakRef<Session>(session);
        auto source=EngineGraphExportSource(session->document->project,graph,[weak,graph](std::array<double,2> size){
            const auto current=weak.lock();if(!current)throw std::invalid_argument("Graph is closed");
            return current->document->SnapshotGraph(graph,size);
        });
        source.all=[weak]{
            const auto current=weak.lock();if(!current)throw std::invalid_argument("Project is closed");
            std::vector<GraphExportSource> graphs;
            for(const auto& [id,o]:current->document->project->objects())if(std::holds_alternative<pl::Graph>(o->data))graphs.push_back(WorkspaceExportSource(current,id));
            return graphs;
        };
        source.clearView=[weak]{
            const auto current=weak.lock();if(!current)throw std::invalid_argument("Project is closed");
            ClearPlotViewSettings(*current->document->project);current->views.clear();current->plotEditors.clear();
        };
        return source;
    }
    }
    namespace
    {
        // Owner 12-10: a worksheet column starts ~15 % wider than its content (name, long name, units, first rows).
        // ponytail: samples the first 64 rows; a wider value further down is clipped until the column is resized.
        float AutoColumnWidth(const pl::Project& p, pl::Id id, float minimum) {
            const auto& object = p.object(id); const auto& column = std::get<pl::Column>(object.data);
            float width = std::max({ImGui::CalcTextSize(object.name.c_str()).x, ImGui::CalcTextSize(column.longName.c_str()).x, ImGui::CalcTextSize(column.units.c_str()).x});
            std::visit([&](const auto& values) {
                for (std::size_t r = 0; r < std::min<std::size_t>(values.size(), 64); ++r) {
                    if constexpr (std::is_same_v<std::decay_t<decltype(values)>, std::vector<double>>) width = std::max(width, ImGui::CalcTextSize(pl::formatValue(values[r], column.display).c_str()).x);
                    else width = std::max(width, ImGui::CalcTextSize(values[r].c_str()).x);
                }
            }, column.values());
            return std::max(minimum, width * 1.15f + 2 * ImGui::GetStyle().CellPadding.x);
        }
        struct MenuCommand { const char* action; const char* name; const char* category; const char* shortcut = ""; };
        const std::vector<MenuCommand> menuCommands = [] {
        std::vector<MenuCommand> commands = {
            {"new", "New Project", "File", "Ctrl+N"}, {"open", "Open...", "File", "Ctrl+O"},
            {"save", "Save", "File", "Ctrl+S"}, {"save_as", "Save As...", "File", "Ctrl+Shift+S"},
            {"copy_page", "Copy Page", "File"}, {"import", "Import...", "File"}, {"reimport", "Re-import...", "File", "Ctrl+Alt+4"}, {"save_analysis_template", "Save Analysis Template...", "File"}, {"export", "Export...", "File"},
            {"export_data", "Export worksheet data...", "File"}, {"image_map", "Import calibrated image...", "File"},
            {"undo", "Undo", "Edit", "Ctrl+Z"}, {"redo", "Redo", "Edit", "Ctrl+Y"},
            {"copy_format", "Copy Format", "Edit", "Ctrl+Shift+C"}, {"paste_format", "Paste Format (all)", "Edit", "Ctrl+Shift+V"},
            {"cut", "Cut", "Edit", "Ctrl+X"}, {"copy", "Copy", "Edit", "Ctrl+C"}, {"paste", "Paste", "Edit", "Ctrl+V"}, {"paste_special", "Paste Special...", "Column"}, {"clear", "Delete", "Edit", "Delete"},
            {"explorer", "Project Explorer", "View"}, {"folder_contents", "Folder Contents", "View"}, {"object_manager", "Object Manager", "View"}, {"plot_toolbar", "2D Graphs Toolbar", "View"}, {"tools_toolbar", "Tools", "View"},
            {"python_console", "Python Console", "View"}, {"python_script", "Python Script", "View"}, {"python_history", "History as Python", "View"},
            {"duplicate_window", "Duplicate Window", "Edit", "Ctrl+Backslash, Ctrl+D"}, {"add_layer", "Right-Y (linked X)", "Graph/New Layer (Axes)"}, {"add_layer_top_x", "Top-X (linked Y)", "Graph/New Layer (Axes)"},
            {"add_layer_top_x_right_y", "Top-X Right-Y", "Graph/New Layer (Axes)"}, {"add_layer_offset_left_y", "Offset Left-Y (linked X)", "Graph/New Layer (Axes)"},
            {"add_layer_offset_right_y", "Offset Right-Y (linked X)", "Graph/New Layer (Axes)"}, {"add_layer_bottom_x_right_y", "Bottom-X Right-Y", "Graph/New Layer (Axes)"},
            {"toggle_top_axis", "Show/Hide Top Axis", "Graph"}, {"toggle_right_axis", "Show/Hide Right Axis", "Graph"}, {"map", "Heatmap / 3D gallery...", "Plot"}, {"templates", "Graph templates / batch...", "Graph"},
            {"map_settings", "Map / contour settings...", "Graph"}, {"delete_graph", "Delete Graph...", "Graph"},
            {"layers", "Layers / inset...", "Graph"}, {"add_inset", "Add Inset Graph", "Graph"}, {"merge_graph", "Merge Graph...", "Graph"}, {"uncertainty", "Series / errors...", "Graph"},
            {"reader", "Data Reader", "Graph", "Ctrl+Shift+D"}, {"reader_end", "Pointer / End Data Reader", "Graph", "Esc"}, {"add_range", "Region selector (X range)", "Graph"}, {"gadget_fit", "Fit", "Analysis/Gadgets"},
            {"analysis", "Fit model / scientific analysis...", "Analysis"},
            {"global_fit", "Global fit (shared / local)...", "Analysis"},
            {"extrapolate", "Extrapolate (explicit range)...", "Analysis"},
            {"multi_peak", "Multi-peak fit...", "Analysis"},
            {"batch_processing", "Batch Processing...", "Analysis"},
            {"set_none", "None", "Column/Set As..."}, {"set_x", "X", "Column/Set As..."}, {"set_y", "Y", "Column/Set As..."}, {"set_z", "Z", "Column/Set As..."},
            {"set_yerr", "yErr", "Column/Set As..."}, {"set_xerr", "xErr", "Column/Set As..."}, {"set_label", "Label", "Column/Set As..."}, {"set_disregard", "Disregard", "Column/Set As..."},
            {"values", "Set Column Values...", "Column", "Ctrl+Q"}, {"properties", "Properties...", "Column", "F4"},
            {"add_columns", "Add New Column", "Column", "Ctrl+D"}, {"add_columns_dialog", "Add New Columns...", "Column", "Ctrl+Alt+D"}, {"add_rows", "Add New Rows", "Worksheet"}, {"mask", "Mask", "Column"}, {"unmask", "Unmask", "Column"},
            {"sort_column", "Sort...", "Column"}, {"fit_column_width", "Fit Column Width", "Column"}, {"fill_sequence", "Row Numbers", "Column/Fill"}, {"fill_random", "Uniform Random", "Column/Fill"},
            {"add_sheet", "Add Sheet", "Worksheet"}, {"sort_sheet", "Sort Worksheet...", "Worksheet"}, {"statistics", "Statistics...", "Worksheet"},
            {"contents", "Layer Contents...", "Graph"}, {"details", "Plot Details...", "Graph", "F2"}, {"axes", "Axes...", "Graph"},
            {"fit_layer_to_page", "Fit Layer to Page", "Graph"}, {"fit_page_to_layer", "Fit Page to Layers", "Graph"},
            {"legend", "Legend...", "Graph"}, {"rescale", "Rescale", "Graph", "Ctrl+R"},
            {"tool_zoom", "Zoom In (rectangle)", "Graph"}, {"zoom_out", "Zoom Out", "Graph", "Ctrl+Minus"}, {"tool_pan", "Pan (Scroll)", "Graph"}, {"tool_screen", "Screen Reader", "Graph"},
            {"tool_text", "Text Tool", "Graph"}, {"tool_line", "Line Tool", "Graph"}, {"tool_arrow", "Arrow Tool", "Graph"}, {"tool_rect", "Rectangle Tool", "Graph"}, {"tool_select", "Regional Data Selector", "Graph"},
            {"new_folder", "New Folder", "Project"}, {"new_book", "New Workbook", "Project"}, {"new_graph", "New Graph...", "Project"},
            {"new_note", "New Note", "Project"}, {"enter_subproject", "Enter subproject", "Project"}, {"leave_subproject", "Show whole project", "Project"},
            {"tags", "Tags...", "Project"}, {"variables", "Variables...", "Project"}, {"rename", "Rename", "Project", "F2"}, {"delete_object", "Delete...", "Project"}, {"activate", "Show / Activate", "Project", "Enter"},
            {"help", "PlotLab Help", "Help"}, {"about", "About PlotLab", "Help"}
        };
        auto at=std::find_if(commands.begin(),commands.end(),[](const auto& command){return std::string_view(command.action)=="map";});
        for(const auto& type:plot::PlotTypeCommands)at=commands.insert(at,{type.action,plot::SeriesNames[static_cast<unsigned>(type.kind)],"Plot"})+1;
        return commands;
        }();
        class MenuAction final : public ICommand {
            WeakRef<Session> state; CommandID id; Path path;
        public:
            MenuAction(WeakRef<Session> state, CommandID id, Path path) : state(std::move(state)), id(std::move(id)), path(std::move(path)) {}
            Result<void> Execute(CommandContext& context) override {
                if (context.GetContextId().value == "core.keybinding" && ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput) return {};
                if (auto session = state.lock()) { session->uiRequests.emplace_back(id, path); return {}; }
                return StructuredError{ErrorCategory::Validation, Severity::Error, "Project session closed", {}, {}, "PlotLab", "plotlab.session.closed"};
            }
            std::string Description() const override { return "PlotLab menu action"; }
        };
        std::string Title(const char *prefix, const pl::Object &object, pl::Id project)
        {
            return std::string(prefix) + object.name + "###" + prefix + std::to_string(project) + ":" +
                   std::to_string(object.id);
        }
        bool Exists(const pl::Project &p, pl::Id id, std::size_t type)
        {
            auto it = p.objects().find(id);
            return it != p.objects().end() && it->second->data.index() == type;
        }
        bool ColumnPicker(const char *title, const pl::Project &p, pl::Id sheet, pl::Id &selected,
                          bool optional = false, const char* emptyLabel = "None")
        {
            bool changed = false;
            const auto label =
                Exists(p, selected, 3) ? p.object(selected).name + "(" + pl::roleTag(std::get<pl::Column>(p.object(selected).data).role) + ")" : emptyLabel;
            if (sst::ui::widgets::BeginCombo(title, label.c_str()))
            {
                if (optional && ImGui::Selectable(emptyLabel, !selected))
                {
                    selected = 0;
                    changed = true;
                }
                if (Exists(p, sheet, 2))
                    for (auto id : p.children(sheet))
                    {
                        const auto &c = std::get<pl::Column>(p.object(id).data);
                        if (c.values().index() != 0)
                            continue;
                        auto name = p.object(id).name + " [" + std::to_string(id) + "]";
                        if (ImGui::Selectable(name.c_str(), selected == id))
                        {
                            selected = id;
                            changed = true;
                        }
                    }
                sst::ui::widgets::EndCombo();
            }
            return changed;
        }
        // Origin inset position: top-right corner inside the active layer's data frame, at most 40 % of it.
        std::array<double,4> InsetFrame(const pl::Project& p,pl::Id graph) {
            const auto active=pl::activeLayer(p,graph);const auto& parent=std::get<pl::Layer>(p.object(active).data);
            auto data=plot::PlotFrame(parent.spec.legend);const auto plots=p.children(active);
            if(parent.spec.colorScale && std::any_of(plots.begin(),plots.end(),[&](auto key){const auto kind=p.series(key).kind;return plot::IsGrid(kind) || plot::Is3D(kind);}))data[2]=std::min(data[2],.66f);
            const double width=std::min(.4,double(data[2])*.9),height=std::min(.4,double(data[3])*.9);
            const auto& f=parent.frame;
            return {f[0]+f[2]*(data[0]+data[2]-width-.02),f[1]+f[3]*(data[1]+data[3]-height-.02),f[2]*width,f[3]*height};
        }
        // LAP-39: Ctrl+R rescales the active layer with the layers linked to it (an overlay sharing its X, or the layer it shares from):
        // a curve moved to the overlay was out of reach of Rescale while the base layer stayed active.
        // ponytail: one Rescale undo step per layer; one step for the family if the owner wants it.
        void RescaleLinked(Session& state,const pl::Project& p,pl::Id graph) {
            const auto active=pl::activeLayer(p,graph);const auto& base=std::get<pl::Layer>(p.object(active).data);
            for(auto layer:p.children(graph)) {
                const auto& l=std::get<pl::Layer>(p.object(layer).data);
                if(layer!=active && l.sharedX!=active && l.sharedY!=active && layer!=base.sharedX && layer!=base.sharedY)continue;
                plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Rescale;state.plotEditors[layer].pending.push_back(std::move(edit));
            }
        }
    } // namespace
    bool Session::Save(bool saveAs)
    {
        auto destination = document->path;
        if (saveAs || destination.empty())
        {
            auto result = SaveFileDialog({"PlotLab project", "plotlab"}, "project.plotlab");
            if (!result)
                return false;
            destination = result->Native();
        }
        document->Save(destination);
        TouchRecent(recentFiles, destination);
        status = "Saved.";
        return true;
    }
    void Session::Show(pl::Id id)
    {
        const auto &o = document->project->object(id);
        if(!pl::windowInSubproject(*document->project,id))throw std::invalid_argument("folder.scope: return to the whole project to open this object");
        if (std::holds_alternative<pl::Worksheet>(o.data))
            sheets.insert(id);
        if (std::holds_alternative<pl::Graph>(o.data))
            graphs.insert(id);
        if(std::holds_alternative<pl::Note>(o.data))notes.insert(id);
        if (std::holds_alternative<pl::Workbook>(o.data)) {
            const auto children = document->project->children(id);
            if (!children.empty()) sheets.insert(children.front());
        }
        selected = id;
        if(std::holds_alternative<pl::Worksheet>(o.data))document->activeSheet=id;
        activate = id;
    }
    void Session::RefreshWindows()
    {
        std::map<pl::Id,plot::ReaderState> readers;
        for(const auto& [id,view]:views)readers.emplace(id,view.reader);
        sheets.clear();
        graphs.clear();
        notes.clear();
        views.clear();
        selected = document->project->root();
        for (const auto &[id, o] : document->project->objects())
            if (o->data.index() == 2 || o->data.index() == 4 || o->data.index()==8) {
                if(!pl::windowInSubproject(*document->project,id))continue;
                bool open = !document->projectSessionRestored;
                if (auto owner = document->windows.lock(); !open && owner) {
                    const auto book = o->data.index() == 2 ? o->parent : id;
                    const auto name = Title(o->data.index() == 2 ? "Workbook: " : o->data.index()==8?"Note: ":"Graph: ", document->project->object(book), document->project->id());
                    const auto type = HostedEditorWindow(name).GetType();
                    for (const auto& window : owner->Windows()) if (window->GetType() == type && window->IsVisible()) open = true;
                }
                if (open) Show(id);
                if (o->data.index() == 4) {
                    const auto layers = document->project->children(id); if (layers.empty()) continue;
                    const auto& layer = std::get<pl::Layer>(document->project->object(layers.front()).data);
                    for(auto layerId:layers){views[layerId]=std::get<pl::Layer>(document->project->object(layerId).data).view;views[layerId].fitted=views[layerId].viewport.has_value();if(readers.contains(layerId))views[layerId].reader=readers.at(layerId);}
                }
            }
    }
    void Session::EnterSubproject(pl::Id id) {
        document->EnterSubproject(id);
        selected=pl::enteredFolder(*document->project);
        for(const auto& [key,o]:document->project->objects())
            if((o->data.index()==2 || o->data.index()==4 || o->data.index()==8) && pl::windowInSubproject(*document->project,key))Show(key);
        selected=pl::enteredFolder(*document->project);
    }
    void Session::File(FileAction action, Path path)
    {
        if (openJob) throw std::runtime_error("A file is already opening.");
        pendingPath = std::move(path);
        pending = action;
        if (!document->Dirty())
            CompleteFile();
    }
    void Session::CompleteFile()
    {
        const auto action = pending;
        if (action == FileAction::Open)
        {
            auto source = pendingPath.Empty() ? OpenFileDialog({"PlotLab project / data", "plotlab,csv,tsv,txt,dat"}) : std::optional<Path>{pendingPath};
            if (!source)
            {
                pending = FileAction::None;
                return;
            }
            auto extension=source->Native().extension().string();std::transform(extension.begin(),extension.end(),extension.begin(),[](unsigned char c){return char(std::tolower(c));});
            if(extension!=".plotlab") {
                if(!importPanel)importPanel=CreateRef<ImportPanel>(*this);
                importProject=document->project;importPanel->Open({source->Native()});pending=FileAction::None;return;
            }
            openingBase = document->project;
            openingRevision = document->project->revision();
            opening = CreateRef<OpenJob>(*source);
            openJob = jobs->Submit(opening);
            if (!openJob) { opening.reset(); throw std::runtime_error("Could not submit open job."); }
            status = "Opening " + source->Utf8();
        }
        else if (action == FileAction::New)
        {
            document->New();
            RefreshWindows();
        }
        else if (action == FileAction::Close)
        {
            allowClose = true;
            Application::EmitEvent(WindowCloseEvent{});
        }
        pending = FileAction::None;
    }
    void WorkspaceLayer::OnEvent(Event& event) {
        EventDispatcher dispatcher(event);
        dispatcher.Dispatch<FilesDroppedEvent>([&](const auto& drop){
            if(drop.paths.empty())return false;
            if(!state->importPanel)state->importPanel=CreateRef<ImportPanel>(*state);
            state->importProject=state->document->project;
            std::vector<std::filesystem::path> paths;for(const auto& path:drop.paths)paths.push_back(path.Native());
            state->importPanel->Open(std::move(paths));return true;
        });
    }
    void WorkspaceLayer::OnUpdate(float)
    {
        if (!runtimeChecked) {
            runtimeChecked = true;
            if (!Application::Get().GetCapabilityService().IsAvailable(PythonBridgeCapabilityId))
#if DS_PYTHON_CAPI_AVAILABLE
                state->status="Python is unavailable: formulas and scripts need Python. Saving and autosave remain available.";
#else
                state->status="Built without embedded Python (DS_PYTHON_CAPI_AVAILABLE=0): run scripts\\Windows\\Setup.bat, regenerate, rebuild. Formulas and scripts need Python; saving and autosave remain available.";
#endif
        }
        state->document->project->pollRecompute();
        state->document->PollDataOperation();
        const auto dataStatus=state->document->DataStatus();
        if(dataStatus.error)state->status=dataStatus.message;
        if (state->openJob) {
            const auto job = state->jobs->GetJob(state->openJob);
            if (job && job->status != JobStatus::Queued && job->status != JobStatus::Running) {
                try {
                    if (job->status != JobStatus::Completed) throw std::runtime_error(job->errorMessage);
                    if (state->opening->project) {
                        if (state->document->project != state->openingBase || state->document->project->revision() != state->openingRevision)
                            throw std::runtime_error("Project changed while opening; save edits and retry.");
                        state->document->Open(std::move(state->opening->project), state->opening->path.Native(),std::move(state->opening->sidecars));
                    } else {
                        auto &doc = *state->document;
                        doc.Execute(pl::importTable(*doc.project, doc.project->root(),
                            Path(state->opening->path.Native().stem()).Utf8(), *state->opening->table));
                    }
                    state->RefreshWindows(); state->status = "Ready.";
                    TouchRecent(state->recentFiles, state->opening->path.Native());
                } catch (const std::exception &e) { state->status = e.what(); }
                state->opening.reset(); state->openingBase.reset(); state->openJob = 0;
            }
        }
        if (state->exporting)
        {
            auto job = state->jobs->GetJob(state->exporting);
            if (job && job->status != JobStatus::Queued && job->status != JobStatus::Running)
            {
                state->status = job->status == JobStatus::Completed ? "Export saved." : job->errorMessage;
                state->exporting = 0;
            }
        }
        if (smoke)
        {
            ++frames;
            if (frames == 3)
            {
                if (state->views.size() != 3 || std::any_of(state->views.begin(), state->views.end(),
                    [](const auto &entry) { return !entry.second.viewport; }))
                    throw std::runtime_error("Smoke: graph font preview did not render");
                auto &doc = *state->document;
                for (const auto &[id, o] : doc.project->objects())
                    if (o->data.index() == 3)
                    {
                        doc.Execute(doc.project->setCells(id, 0, std::vector<double>{1.5}));
                        break;
                    }
                Application::EmitEvent(WindowCloseEvent{});
            }
            if (frames == 4)
            {
                if (state->pending != FileAction::Close)
                    throw std::runtime_error("Smoke: unsaved close guard did not defer closing");
                state->pending = FileAction::None;
                auto result = state->document->undo->Undo();
                if (!result || state->document->Dirty())
                    throw std::runtime_error("Smoke: undo did not restore clean state");
            }
            if (frames == 8)
                Application::EmitEvent(WindowCloseEvent{});
        }
    }
    void WorkspacePanel::Tree(pl::Id id)
    {
        auto &p = *state->document->project;
        const auto &o = p.object(id);
        const auto type = o.data.index();
        if (type != 0)
            return;
        auto flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_DefaultOpen;
        if (state->selected == id)
            flags |= ImGuiTreeNodeFlags_Selected;
        const auto label = std::string(ICON_FA_FOLDER) + " " + o.name + "##" + std::to_string(id);
        const bool open = ImGui::TreeNodeEx(label.c_str(), flags);
        AcceptFolderDrop(id);
        if (ImGui::IsItemClicked())
            {state->Show(id);contentsFolder=id;contentsView=0;contentsSelection.clear();}
        if (ImGui::IsItemFocused() && ImGui::IsKeyPressed(ImGuiKey_Enter)) {state->Show(id);contentsFolder=id;contentsView=0;contentsSelection.clear();}
        if (ImGui::IsItemFocused() && ImGui::IsKeyPressed(ImGuiKey_F2) && id!=p.root()) { state->selected = id; RunAction("rename"); }
        if (ImGui::BeginPopupContextItem()) {
            state->selected = id;
            for (const auto& item : menuCommands) if (std::string_view(item.category) == "Project") {
                const auto meta = state->document->commands->GetMeta(CommandID{"plotlab.ui." + std::string(item.action)});
                if (meta && ImGui::MenuItem(meta->name.c_str(), meta->description.c_str(), false, ActionEnabled(item.action)))
                    Attempt([&] { const auto result = state->document->commands->Execute(meta->id); if (!result) throw std::runtime_error(result.Error().technicalDetails); });
            }
            ImGui::Separator(); // LAP-47
            if (ImGui::MenuItem("Copy", "Ctrl+C", false, id != p.root())) Attempt([&] { CopyWindows({id}); });
            if (ImGui::MenuItem("Paste", "Ctrl+V", false, !windowClipboard.empty())) Attempt([&] { PasteWindows(id); });
            if (ImGui::MenuItem("Duplicate", "Ctrl+D", false, id != p.root())) Attempt([&] { DuplicateWindows({id}); });
            ImGui::EndPopup();
        }
        if (open)
        {
            for (auto child : p.children(id))
                if(std::holds_alternative<pl::Folder>(p.object(child).data))Tree(child);
            // OWN1210_45: windows are listed under their folder too, with Folder Contents' selection, open and menu.
            pl::Id open=0;
            for (const auto& item : pl::folderContents(p, id)) if (item.kind != pl::FolderItemKind::Folder) {
                ImGui::PushID(("tree-item:" + std::to_string(item.id)).c_str());
                auto leaf = ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth;
                if (contentsSelection.contains(item.id)) leaf |= ImGuiTreeNodeFlags_Selected;
                ImGui::TreeNodeEx((std::string(FolderItemIcon(item.kind)) + " " + item.name).c_str(), leaf);
                if (ImGui::IsItemClicked(ImGuiMouseButton_Left) || ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                    if (contentsFolder != id) { contentsFolder = id; contentsView = 0; contentsSelection.clear(); }
                    if (!ImGui::IsItemClicked(ImGuiMouseButton_Right) || !contentsSelection.contains(item.id))
                        SelectContentsItem(item.id, ImGui::GetIO().KeyShift && ImGui::IsItemClicked(ImGuiMouseButton_Left), ImGui::GetIO().KeyCtrl);
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) open = item.id;
                }
                if (ImGui::IsItemFocused() && ImGui::IsKeyPressed(ImGuiKey_Enter)) open = item.id;
                if (ImGui::BeginDragDropSource()) {
                    if (!contentsSelection.contains(item.id)) SelectContentsItem(item.id, false, false);
                    std::vector<pl::Id> ids{p.id()}; ids.insert(ids.end(), contentsSelection.begin(), contentsSelection.end());
                    ImGui::SetDragDropPayload("SST_FOLDER_ITEMS", ids.data(), ids.size() * sizeof(pl::Id));
                    ImGui::Text("Move %zu objects", contentsSelection.size()); ImGui::EndDragDropSource();
                }
                if (ImGui::BeginPopupContextItem("Actions")) { ContentsMenu(); ImGui::EndPopup(); }
                ImGui::PopID();
            }
            if (open) Attempt([&] { OpenContentsItem(open); });
            ImGui::TreePop();
        }
    }
    void WorkspacePanel::BeginImport()
    {
        auto selected=OpenFilesDialog({"Delimited data", "csv,tsv,txt,dat"});
        if(selected.empty())return;
        std::vector<std::filesystem::path> paths;for(const auto& path:selected)paths.push_back(path.Native());
        if(!state->importPanel)state->importPanel=CreateRef<ImportPanel>(*state);
        state->importPanel->Open(std::move(paths));
    }
    void WorkspacePanel::EditColumn(pl::Id id)
    {
        const auto& o=state->document->project->object(id);
        const auto& col=std::get<pl::Column>(o.data);
        metadata = o.id;
        metadataColumns={id};formatOnly=false;
        const auto& view=sheetViews[state->document->project->object(id).parent];
        if(view.columns.contains(id))metadataColumns.assign(view.columns.begin(),view.columns.end());
        name = o.name;
        units = col.units;
        comments = col.comments;
        displayMode = static_cast<int>(col.display.mode);
        displayDigits = static_cast<int>(col.display.digits);
        longName = col.longName;
        role = static_cast<int>(col.role);
        formula = col.formula ? col.formula->expression : "";
        rowFrom=col.formula?static_cast<int>(col.formula->rowFrom):1;
        rowTo=col.formula?static_cast<int>(col.formula->rowTo):0;
        beforeScript=col.formula?col.formula->beforeScript:"";
        excludeFiltered=col.formula && col.formula->excludeFiltered;
        recalculate=col.formula?static_cast<int>(col.formula->recalculate):1;
        formulaMode=col.formula && col.formula->language==pl::FormulaLanguage::Python?1:0;
        if(previewJob)state->document->CancelPython(previewJob);
        if(formulaCode.completionJob)state->document->CancelPython(formulaCode.completionJob);
        previewJob=0;lastPreviewSource.clear();previewDue=ImGui::GetTime()+.25;formulaCode={};formulaPreview={};
    }
    void WorkspacePanel::SyncProject()
    {
        if (viewProject.lock() == state->document->project) return;
        const bool replaced = projectSeen; projectSeen = true;
        viewProject = state->document->project;
        contentsFolder=contentsView=contentsAnchor=cachedFolder=cachedView=cachedScope=0;contentsRevision=0;
        contentsRows.clear();contentsSelection.clear();moveDialog=viewDialog=contentsFocused=false;noteGestures.clear();
        rename = remove = metadata = exportGraph = operationsSheet = contextColumn = copySource = copyDestination = 0;
        metadataColumns.clear();removeColumns.clear();copyColumns.clear();
        pasteSpecialOpen=false;columnPaste={};pastePreview.clear();pasteError.clear();
        targetGraph = sheetChoice = xChoice = errorChoice = 0;
        graphDialog = false;
        pendingColumnPlot.reset();
        if(state->importProject.lock()!=state->document->project) {
            state->workflowPanel.reset();
            state->importPanel.reset();state->importProject=state->document->project;
            if(state->document->importUi.open)state->importPanel=CreateRef<ImportPanel>(*state);
        }
        sheetViews.clear(); activeSheets.clear(); renderedSheets.clear(); maskPreviews.clear(); graphFonts.clear();legendFonts.clear(); graphSources.clear();rangeGestures.clear();viewGestures.clear();
        availableColumns.clear(); plottedSeries.clear();
        nestedKeys.clear(); operationColumns.clear(); joinSheet = 0;
        pythonRun=previewJob=parameterJob=0;scriptId=0;scriptWindow=false;lastPreviewSource.clear();formulaCode={};scriptCode={};consoleCode={};
        headerDrafts.clear();headerCodes.clear();
        if (replaced) {
            state->plotEditors.clear(); state->RefreshWindows();
            if (GImGui->OpenPopupStack.Size) ImGui::ClosePopupToLevel(0, true);
        }
    }
    void WorkspacePanel::Render()
    {
        plot::CompactStyle compact;
        SyncProject();
        ProcessCommands();
        SyncProject();
        PrepareLayout();
        contentsFocused=explorerFocused=false;
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImGui::GetStyleColorVec4(ImGuiCol_TableHeaderBg));
        windows.BeginFrame();
        const auto frameProject = state->document->project;
        auto &p = *frameProject;
        if(previewColumn && Exists(p,previewColumn,3)) {
            EditColumn(previewColumn); previewColumn=0; previewLibrary=true; valuesDialog=true;
        }
        if (previewData && !state->sheets.empty()) { operationsSheet = *state->sheets.begin(); previewData = false; }
        if (!p.objects().contains(state->selected) || !pl::windowInSubproject(p,state->selected))
            state->selected = pl::enteredFolder(p);
        ImGui::SetNextWindowPos({ImGui::GetMainViewport()->WorkPos.x + 10, ImGui::GetMainViewport()->WorkPos.y + 10},
                                ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize({330, 640}, ImGuiCond_FirstUseEver);
        bool explorerOpen = IsVisible();
        windows.Render(GetTitle(), explorerOpen, 0, [&] {
            ImGui::TextUnformatted(state->document->Dirty() ? "Unsaved changes" : "Saved / new project");
            ImGui::TextWrapped("%s",
                               state->document->path.empty() ? "Untitled" : Path(state->document->path.filename()).Utf8().c_str());
            if(!state->document->path.empty() && ImGui::IsItemHovered())ImGui::SetTooltip("%s",Path(state->document->path).Utf8().c_str());
            ImGui::Separator();
            PythonTrustBanner();
            const auto scope=pl::enteredFolder(p);
            if(scope!=p.root()) {
                ImGui::TextWrapped("Subproject: %s",p.object(scope).name.c_str());
                if(ImGui::Button("Show whole project"))Attempt([&]{state->EnterSubproject(0);contentsFolder=p.root();contentsView=0;});
            }
            ImGui::BeginChild("FolderTree",{0,0},ImGuiChildFlags_Borders);
            Tree(pl::enteredFolder(p));
            ImGui::EndChild();
            explorerFocused=ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput;
            if (ImGui::BeginPopupContextWindow("Explorer actions", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
                for (const auto& item : menuCommands) if (std::string_view(item.category) == "Project" && std::string_view(item.action).starts_with("new_"))
                    if (ImGui::MenuItem(item.name, item.shortcut)) Attempt([&] { RunAction(item.action); });
                if (ImGui::MenuItem("Paste", "Ctrl+V", false, !windowClipboard.empty())) Attempt([&] { PasteWindows(Exists(p,contentsFolder,0)?contentsFolder:pl::enteredFolder(p)); });
                ImGui::EndPopup();
            }
        }, false, explorerDock, layoutRebuilt);
        SetVisible(explorerOpen);
        ImGui::SetNextWindowSize({330, 360}, ImGuiCond_FirstUseEver);
        windows.Render("Folder Contents", contentsPanelOpen, 0, [&] {
            FolderContents();
            ImGui::Separator();
            ImGui::TextWrapped("%s", state->status.c_str());
            if (state->exporting)
                ImGui::TextUnformatted("Export in progress (see Core Progress Monitor)");
        }, false, contentsPanelDock, layoutRebuilt, PanelKind::Tool, DockZone::Left);
        if (state->document->project != frameProject) {
            windows.EndFrame(); ImGui::PopStyleColor(); ImGui::PopStyleVar(); return;
        }
        std::set<pl::Id> books;
        for (auto sheet : state->sheets) if (Exists(p, sheet, 2) && pl::windowInSubproject(p,sheet)) books.insert(p.object(sheet).parent);
        for (auto book : books) {
            auto& active = activeSheets[book];
            if (!Exists(p, active, 2) || p.object(active).parent != book) active = p.children(book).front();
            if (Exists(p, state->selected, 2) && p.object(state->selected).parent == book) active = state->selected;
            Worksheet(active);
        }
        for (auto it = state->graphs.begin(); it != state->graphs.end();)
        {
            const auto id = *it++;
            if (Exists(p, id, 4) && pl::windowInSubproject(p,id))
                Graph(id);
        }
        NoteWindows();
        ObjectManager();
        Dialogs();
        FolderDialogs();
        if(tagPanel)tagPanel->Render();
        if(variablesPanel)variablesPanel->Render();
        if(!state->workflowPanel)state->workflowPanel=CreateRef<PlotWorkflowPanel>(*state);
        state->workflowPanel->Render();
        PythonWindows(true);
        windows.EndFrame();
        if (state->activate) { Activate(state->activate); state->activate = 0; }
        auto& editor = Application::Get().GetEditorLayer();
        for (const auto& window : editor.GetWindows()->Windows())
            if (auto hosted = std::dynamic_pointer_cast<HostedEditorWindow>(window); hosted && !hosted->claimed &&
                (hosted->GetType().starts_with("hosted.###Worksheet: ") || hosted->GetType().starts_with("hosted.###Workbook: ") || hosted->GetType().starts_with("hosted.###Graph: ") || hosted->GetType().starts_with("hosted.###Note: ")))
                editor.UnregisterWindow(hosted->GetId());
        ImGui::PopStyleColor(); ImGui::PopStyleVar();
    }
    void WorkspacePanel::PrepareLayout() {
        layoutRebuilt = false;
        if (!(ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_DockingEnable)) return;
        const auto* viewport = ImGui::GetMainViewport();
        auto* node = ImGui::DockBuilderGetNode(viewport->ID);
        if (layoutReady) return;
        layoutReady = true;
        auto workspace=state->document->windows.lock();
        if(workspace && workspace->HasDockZones()) {
            explorerDock=contentsPanelDock=toolsDock=workspace->ZoneNode(DockZone::Left);contentDock=WindowWorkspace::MainDockId;
            objectDock=workspace->ZoneNode(DockZone::Right);plotToolbarDock=workspace->ZoneNode(DockZone::Bottom);return;
        }
        // A stale imgui.ini can hold a split dockspace without a central node: rebuild instead of dereferencing null.
        auto* central = node && node->IsSplitNode() ? ImGui::DockBuilderGetCentralNode(viewport->ID) : nullptr;
        bool savedLayout=state->document->projectSessionRestored;
        if(workspace)for(const auto& window:workspace->Windows())if(window->GetType().starts_with("hosted."))
            savedLayout|=ImGui::FindWindowSettingsByID(ImHashStr(window->ImGuiName().c_str()))!=nullptr;
        if (!resetLayoutRequested && ((node && (central || !node->Windows.empty())) || savedLayout)) {
            explorerDock = node?(node->IsSplitNode()?node->ChildNodes[0]->ID:node->ID):0;
            contentDock = central?central->ID:node?node->ID:0;
            objectDock=plotToolbarDock=0;contentsPanelDock=toolsDock=explorerDock;
            if(workspace)for(const auto& window:workspace->Windows()) {if(window->GetType()=="hosted.Object Manager")objectDock=window->GetState().dockId;if(window->GetType()=="hosted.2D Graphs Toolbar")plotToolbarDock=window->GetState().dockId;if(window->GetType()=="hosted.Folder Contents"&&window->GetState().dockId)contentsPanelDock=window->GetState().dockId;if(window->GetType()=="hosted.Tools"&&window->GetState().dockId)toolsDock=window->GetState().dockId;} 
            return;
        }
        SetVisible(true);
        ImGui::DockBuilderRemoveNode(viewport->ID);
        ImGui::DockBuilderAddNode(viewport->ID, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodePos(viewport->ID, viewport->WorkPos);
        ImGui::DockBuilderSetNodeSize(viewport->ID, viewport->WorkSize);
        ImGui::DockBuilderSplitNode(viewport->ID, ImGuiDir_Left, .22f, &explorerDock, &contentDock);
        ImGui::DockBuilderSplitNode(explorerDock, ImGuiDir_Down, .55f, &contentsPanelDock, &explorerDock);
        ImGuiID main=contentDock; // OWN-28: the Tools / plot-type palettes are overlay strips on the graph, not layout columns.
        ImGui::DockBuilderSplitNode(main,ImGuiDir_Right,.26f,&objectDock,&contentDock);
        objectManagerOpen=plotToolbarOpen=contentsPanelOpen=toolsToolbarOpen=true;
        ImGui::DockBuilderFinish(viewport->ID);
        layoutRebuilt = true;
        resetLayoutRequested = false;
    }
    void WorkspacePanel::RegisterCommands(Ref<KeymapResolver> keymap) {
        auto registry = state->document->commands;
        for (const auto& item : menuCommands) {
            const CommandID id{"plotlab.ui." + std::string(item.action)};
            if (!registry->HasCommand(id)) {
                const auto result = registry->Register({id, item.name, item.category, item.shortcut}, [owner = WeakRef<Session>(state), id](CommandContext& context) {
                    const auto* path = context.TryGet<Path>("path");
                    return CreateUnique<MenuAction>(owner, id, path ? *path : Path{});
                });
                if (!result) throw std::runtime_error(result.Error().technicalDetails);
            }
            if (keymap && !keymapRegistered && *item.shortcut && std::string_view(item.shortcut) != "F2" && std::string_view(item.category) != "Project") {
                const auto chord = ParseKeyChord(item.shortcut);
                const auto bindings = keymap->GetAllBindings();
                // Re-import and Duplicate (Origin chord, also Core window.duplicate) sit on the Project layer above the Core defaults.
                const bool reimport=std::string_view(item.action)=="reimport" || std::string_view(item.action)=="duplicate_window";
                if (chord && (reimport || std::none_of(bindings.begin(), bindings.end(), [&](const auto& b) { return b.chord == *chord; }))) {
                    const std::string_view action=item.action;   // file and history commands also fire from a text field
                    const auto result = keymap->RegisterBinding({id.value, *chord, id,{},reimport?KeymapLayer::Project:KeymapLayer::Global,true,
                        action=="save" || action=="save_as"}); // kbvs2: Ctrl+Z/Y in a text field undo the field text
                    if (!result) throw std::runtime_error(result.Error().technicalDetails);
                }
            }
        }
        keymapRegistered |= keymap != nullptr;
    }
    pl::Id WorkspacePanel::CurrentSheet() const {
        const auto& p = *state->document->project;
        if (Exists(p, state->selected, 2)) return state->selected;
        if (Exists(p, state->selected, 3)) return p.object(state->selected).parent;
        if (Exists(p, state->selected, 1)) {
            const auto book = state->selected;
            if (auto it = activeSheets.find(book); it != activeSheets.end() && Exists(p, it->second, 2)) return it->second;
            const auto sheets = p.children(book); if (!sheets.empty()) return sheets.front();
        }
        return 0;
    }
    bool WorkspacePanel::ActionEnabled(const std::string& action) const {
        const auto& p = *state->document->project;
        const bool itemAction=action=="copy" || action=="paste" || action=="add_columns" || action=="duplicate_window";
        if((contentsFocused || explorerFocused) && (itemAction || action=="cut")) // LAP-47: explorer items win when the list has focus
            return action=="paste"?!windowClipboard.empty():action!="cut" && !ItemSelection().empty();
        if(action=="duplicate_window")return ActiveWindow()!=0;
        if(contentsFocused && action=="clear")return !contentsSelection.empty();
        if(action.starts_with("set_"))return !p.selectedColumns().empty();
        if(action=="reader" || action=="add_range" || action=="gadget_fit")return Exists(p,state->selected,4);
        if(action=="reader_end")return true;
        if(action.starts_with("tool_") || action=="zoom_out")return Exists(p,state->selected,4);
        if(action=="clear" && !contentsFocused && Exists(p,state->selected,4)) {
            const auto editor=state->plotEditors.find(pl::activeLayer(p,state->selected));
            // LAP-38 / LAP-46: Delete also removes the curve or the axis selected on the graph.
            if(editor!=state->plotEditors.end() && (editor->second.shapeSelected || editor->second.selectedAxis || !editor->second.graphSelection.empty()))return true;
        }
        // OWN1210-44: graph objects first; with no object selected the graph window itself is copied / duplicated (kbvs2).
        if(Exists(p,state->selected,4) && itemAction)return action!="paste" || shapeClipboard.has_value() || !windowClipboard.empty();
        if(Exists(p,state->selected,8) && itemAction)return action!="paste" || !windowClipboard.empty();
        if(action=="paste" && !CurrentSheet())return !windowClipboard.empty();
        if(action=="enter_subproject")return Exists(p,state->selected,0);
        if(action=="leave_subproject")return pl::enteredFolder(p)!=p.root();
        for(const auto& type:plot::PlotTypeCommands)if(action==type.action)return PlotTypeDisabledReason(type.kind)==nullptr;
        if(action.starts_with("add_layer") || action.starts_with("toggle_") || action=="add_inset" || action=="merge_graph" || action=="fit_layer_to_page" || action=="fit_page_to_layer")return Exists(p,state->selected,4) && !std::get<pl::Graph>(p.object(state->selected).data).layoutLocked;
        if (action == "undo") return state->document->undo->GetUndoDepth() > 0;
        if (action == "redo") return state->document->undo->GetRedoDepth() > 0;
        if (action == "analysis" || action == "global_fit" || action == "extrapolate" || action == "multi_peak") return CurrentSheet()!=0 || (Exists(p,state->selected,4) && !p.children(pl::activeLayer(p,state->selected)).empty());
        if(action=="export_data")return CurrentSheet()!=0;
        if (action == "map_settings") return Exists(p,state->selected,4);
        if(action=="copy_format" || action=="paste_format")return Exists(p,state->selected,4);
        if (action == "copy_page" || action == "export" || action == "contents" || action == "details" || action == "axes" || action == "legend" || action == "rescale" || action == "layers" || action == "uncertainty") return Exists(p, state->selected, 4);
        if (action == "rename" || action == "delete_object") return p.objects().contains(state->selected) && state->selected != p.root();
        if (action == "delete_graph") return Exists(p, state->selected, 4);
        for (const auto& item : menuCommands) if (action == item.action) {
            const std::string_view category = item.category;
            if (category == "Plot" || category == "Worksheet" || category.starts_with("Column") || action == "cut" || action == "copy" || action == "paste" || action == "clear") return CurrentSheet() != 0;
        }
        return true;
    }
    void WorkspacePanel::RenderExamples() {
        std::error_code error;
        const auto root=state->examplesRoot;
        std::vector<std::filesystem::path> files;
        for (std::filesystem::directory_iterator it(root,error), end; !error && it!=end; it.increment(error))
            if (it->is_regular_file() && it->path().extension()==".plotlab") files.push_back(it->path());
        std::sort(files.begin(),files.end());
        for(const auto& file:files) if(ImGui::MenuItem(Path(file.stem()).Utf8().c_str())) Attempt([&]{state->File(FileAction::Open,Path(file));});
        if(files.empty()) ImGui::TextDisabled("No installed examples found.");
    }
    const char* WorkspacePanel::PlotTypeDisabledReason(plot::SeriesKind kind) const {
        const auto& p=*state->document->project;
        if(const auto sheet=CurrentSheet()) {
            const auto view=sheetViews.find(sheet);
            if(view==sheetViews.end() || view->second.columns.empty())return "Select numeric worksheet columns first.";
            bool hasY=false,hasError=false;
            for(auto id:view->second.columns) {
                if(!Exists(p,id,3))return "Select columns from the active worksheet first.";
                const auto& column=std::get<pl::Column>(p.object(id).data);if(column.values().index()!=0)continue;
                hasError|=column.role==pl::Role::YError;
                hasY|=column.role!=pl::Role::X && column.role!=pl::Role::YError && column.role!=pl::Role::XError && column.role!=pl::Role::Label && column.role!=pl::Role::Disregard;
            }
            if(!hasY)return "Select a numeric Y column (or an undesignated numeric column) first.";
            if(kind==plot::SeriesKind::ErrorBand && !hasError)return "Select a Y error column with the Y data for an error band.";
            if(plot::IsChart(kind) && kind!=plot::SeriesKind::ErrorBand && hasError)return "Use line, scatter, column or error band with uncertainty columns.";
            return nullptr;
        }
        if(!Exists(p,state->selected,4))return "Activate a worksheet or graph first.";
        const auto layer=pl::activeLayer(p,state->selected);const auto editor=state->plotEditors.find(layer);
        if(editor==state->plotEditors.end() || editor->second.selected.empty())return "Select a curve in the graph or Object Manager first.";
        for(const auto& key:editor->second.selected) {
            const auto id=std::stoull(key);
            if(!Exists(p,id,6) || p.object(id).parent!=layer)return "Select a curve in the active layer first.";
            const auto& curve=std::get<pl::Plot>(p.object(id).data);
            if(plot::IsChart(kind) && kind!=plot::SeriesKind::ErrorBand && (curve.xError || curve.yError || curve.xErrorPlus || curve.yErrorPlus))return "This curve has uncertainty; choose line, scatter, column or error band.";
            if(kind==plot::SeriesKind::ErrorBand && !curve.yError)return "Error band requires a Y error column.";
        }
        return nullptr;
    }
    struct AxesButton { const char* action; const char* id; const char* sides; bool offset; const char* tooltip; };
    constexpr AxesButton kAxesButtons[]{
        {"add_layer","add-layer","R",false,"Add Right-Y Layer (linked X)"},
        {"add_layer_top_x","add-layer-top-x","T",false,"Add Top-X Layer (linked Y)"},
        {"add_layer_top_x_right_y","add-layer-top-x-right-y","TR",false,"Add Top-X Right-Y Layer (independent scales, linked dimension)"},
        {"add_layer_offset_left_y","add-layer-offset-left-y","L",true,"Add Offset Left-Y Layer (linked X)"},
        {"add_layer_offset_right_y","add-layer-offset-right-y","R",true,"Add Offset Right-Y Layer (linked X)"},
        {"add_layer_bottom_x_right_y","add-layer-bottom-x-right-y","BR",true,"Add Bottom-X Right-Y Layer (independent scales, offset X)"},
        {"toggle_top_axis","toggle-top-axis","T",false,"Show / Hide Top Axis of the active layer"},
        {"toggle_right_axis","toggle-right-axis","R",false,"Show / Hide Right Axis of the active layer"},
    };
    static pl::LayerAxes LayerAxesForAction(std::string_view action) {
        if(action=="add_layer_top_x")return pl::LayerAxes::TopX;
        if(action=="add_layer_top_x_right_y")return pl::LayerAxes::TopXRightY;
        if(action=="add_layer_offset_left_y")return pl::LayerAxes::OffsetLeftY;
        if(action=="add_layer_offset_right_y")return pl::LayerAxes::OffsetRightY;
        if(action=="add_layer_bottom_x_right_y")return pl::LayerAxes::BottomXRightY;
        return pl::LayerAxes::RightY;
    }
    // OWN-28: the Tools palette and the plot-type palette are slim overlay strips drawn on the graph (Origin style), not dock windows:
    // no title bar, no layout column. Every button still runs the same `plotlab.ui.*` command as the menu item and its shortcut.
    void WorkspacePanel::PlotTypeStrip(pl::Id owner,ImVec2 origin,ImVec2 size) {
        if(!plotToolbarOpen)return;
        const auto saved=ImGui::GetCursorScreenPos();
        const float bottom=std::min(origin.y+size.y,ImGui::GetCurrentWindow()->ClipRect.Max.y); // A window partly outside the screen keeps its strip on screen.
        ImGui::SetCursorScreenPos({origin.x+4,bottom-plotStripHeight-4});
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(3,3));ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding,4);
        auto background=ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);background.w=.88f;ImGui::PushStyleColor(ImGuiCol_ChildBg,background);
        if(ImGui::BeginChild("##plot-types-overlay",{std::max(40.f,size.x-8),0},ImGuiChildFlags_AutoResizeY|ImGuiChildFlags_Borders|ImGuiChildFlags_AlwaysUseWindowPadding,
            ImGuiWindowFlags_HorizontalScrollbar|ImGuiWindowFlags_NoSavedSettings)) {
            plotStripRect={ImGui::GetWindowPos(),{ImGui::GetWindowPos().x+ImGui::GetWindowSize().x,ImGui::GetWindowPos().y+ImGui::GetWindowSize().y}};
            plotStripHeight=ImGui::GetWindowSize().y;
            if(ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::IsMouseClicked(0))state->selected=owner;
            bool first=true;
            for(const auto& type:plot::PlotTypeCommands) {
                if(!first)ImGui::SameLine(0.0f,2.0f*ImGui::GetStyle().ItemSpacing.x);first=false;
                if(plot::PlotTypeButton(type,PlotTypeDisabledReason(type.kind)))Attempt([&] {
                    const auto result=state->document->commands->Execute(CommandID{"plotlab.ui."+std::string(type.action)});
                    if(!result)throw std::runtime_error(result.Error().technicalDetails);
                });
            }
            ImGui::SameLine();ImGui::SeparatorEx(ImGuiSeparatorFlags_Vertical);ImGui::SameLine();
            // OWN1211-60: Origin Graph > New Layer (Axes) and Show/Hide top/right axis. Glyph: grey = existing axes, accent = what the button adds.
            const bool enabled=ActionEnabled("add_layer");
            for(const auto& b:kAxesButtons) {
                const bool toggle=b.action[0]=='t',on=enabled;ImGui::SameLine(0,2);ImGui::BeginDisabled(!on);
                const float side=ImGui::GetFrameHeight();
                if(ImGui::Button((std::string("##")+b.id).c_str(),{side,side}))Attempt([&]{RunAction(b.action);});
                const auto min=ImGui::GetItemRectMin(),max=ImGui::GetItemRectMax();auto* draw=ImGui::GetWindowDrawList();
                const ImU32 grey=ImGui::GetColorU32(ImGuiCol_TextDisabled),accent=ImGui::GetColorU32(on?ImGuiCol_PlotLinesHovered:ImGuiCol_TextDisabled);
                const float pad=side*.26f,l=min.x+pad,r=max.x-pad,t=min.y+pad,bo=max.y-pad,gap=side*.12f;
                draw->AddLine({l,bo},{r,bo},grey);draw->AddLine({l,t},{l,bo},grey); // parent layer: left Y + bottom X
                const auto axis=[&](char s,bool offset){const float o=offset?gap:0;
                    ImVec2 a,c,n;if(s=='L'){a={l-o,t};c={l-o,bo};n={-1,0};}else if(s=='R'){a={r+o,t};c={r+o,bo};n={1,0};}else if(s=='T'){a={l,t};c={r,t};n={0,-1};}else{a={l,bo+o};c={r,bo+o};n={0,1};}
                    draw->AddLine(a,c,accent,2);for(float f:{.25f,.5f,.75f}){const ImVec2 q{a.x+(c.x-a.x)*f,a.y+(c.y-a.y)*f};draw->AddLine(q,{q.x+n.x*gap*.9f,q.y+n.y*gap*.9f},accent);}};
                for(const char* s=b.sides;*s;++s)axis(*s,b.offset);
                if(toggle){const ImVec2 c{(l+r)/2,(t+bo)/2};draw->AddLine({c.x-gap,c.y},{c.x+gap,c.y},accent);}
                ImGui::EndDisabled();
                if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("%s",on?b.tooltip:"New Layer (Axes) - activate an unlocked graph first.");
            }
            // OWN1210-49: insert a graph into a graph (Origin Add Inset Graph / Merge Graph).
            ImGui::SameLine();ImGui::BeginDisabled(!enabled);
            if(ImGui::Button(ICON_FA_WINDOW_RESTORE "##add-inset"))Attempt([&]{RunAction("add_inset");});
            ImGui::EndDisabled();
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("%s",enabled?"Add Inset Graph (empty layer, top right; drop columns into it)":"Add Inset Graph - activate an unlocked graph first.");
            ImGui::SameLine();ImGui::BeginDisabled(!enabled);
            if(ImGui::Button(ICON_FA_FILE_IMPORT "##merge-graph"))Attempt([&]{RunAction("merge_graph");});
            ImGui::EndDisabled();
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("%s",enabled?"Merge Graph: insert another graph of the project into this one as an inset":"Merge Graph - activate an unlocked graph first.");
            ImGui::SameLine();const bool maps=ActionEnabled("map");ImGui::BeginDisabled(!maps);
            if(ImGui::Button(ICON_FA_CUBE "##gallery"))Attempt([&]{RunAction("map");});ImGui::EndDisabled();
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("%s",maps?"Heatmap / 3D gallery":"Heatmap / 3D gallery - activate a worksheet to select measured X, Y and Z columns.");
        }
        ImGui::EndChild();ImGui::PopStyleColor();ImGui::PopStyleVar(2);
        ImGui::SetCursorScreenPos(saved);
    }
    void WorkspacePanel::ToolsStrip(pl::Id graph,ImVec2 origin) {
        if(!toolsToolbarOpen)return;
        const auto saved=ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos({origin.x+4,origin.y+4});
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(2,2));ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,ImVec2(2,2));ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding,4);
        auto background=ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);background.w=.88f;ImGui::PushStyleColor(ImGuiCol_ChildBg,background);
        if(ImGui::BeginChild("##tools-overlay",{0,0},ImGuiChildFlags_AutoResizeX|ImGuiChildFlags_AutoResizeY|ImGuiChildFlags_Borders|ImGuiChildFlags_AlwaysUseWindowPadding,
            ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse|ImGuiWindowFlags_NoSavedSettings)) {
            toolsStripRect={ImGui::GetWindowPos(),{ImGui::GetWindowPos().x+ImGui::GetWindowSize().x,ImGui::GetWindowPos().y+ImGui::GetWindowSize().y}};
            if(ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::IsMouseClicked(0))state->selected=graph;
            // OWN-14: one button per existing command; the active tool is the shared Data Reader state of the active layer.
            auto& p=*state->document->project;bool reader=false;plot::PlotTool active=plot::PlotTool::Pointer;
            if(Exists(p,graph,4)) {
                const auto layer=state->document->ReaderLayer(graph)?state->document->ReaderLayer(graph):pl::activeLayer(p,graph);
                const auto view=state->views.find(layer);
                const auto& state_=view!=state->views.end()?view->second.reader:std::get<pl::Layer>(p.object(layer).data).view.reader;
                reader=state_.enabled;active=state_.tool;
            }
            struct Tool {const char* action;const char* icon;const char* tip;bool active;};
            const Tool tools[]={
                {"reader_end",ICON_FA_ARROW_POINTER,"Pointer",!reader && active==plot::PlotTool::Pointer},
                {"tool_screen",ICON_FA_LOCATION_CROSSHAIRS,"Screen Reader",active==plot::PlotTool::ScreenReader},
                {"reader",ICON_FA_CROSSHAIRS,"Data Reader",reader},
                {"add_range",ICON_FA_ARROWS_LEFT_RIGHT,"Region selector (X range)",false},
                {"tool_zoom",ICON_FA_MAGNIFYING_GLASS_PLUS,"Zoom In (drag a rectangle)",active==plot::PlotTool::Zoom},
                {"zoom_out",ICON_FA_MAGNIFYING_GLASS_MINUS,"Zoom Out",false},
                {"tool_pan",ICON_FA_HAND,"Pan (Scroll)",active==plot::PlotTool::Pan},
                {"rescale",ICON_FA_EXPAND,"Rescale",false},
                {"tool_text",ICON_FA_FONT,"Text",active==plot::PlotTool::Text},
                {"tool_line",ICON_FA_SLASH,"Line",active==plot::PlotTool::Line},
                {"tool_arrow",ICON_FA_ARROW_RIGHT_LONG,"Arrow",active==plot::PlotTool::Arrow},
                {"tool_rect",ICON_FA_VECTOR_SQUARE,"Rectangle",active==plot::PlotTool::Rectangle},
                {"tool_select",ICON_FA_OBJECT_GROUP,"Regional Data Selector (drag a rectangle; Esc or right-click clears)",active==plot::PlotTool::DataSelector}};
            const ImVec2 size{ImGui::GetFrameHeight()*1.3f,ImGui::GetFrameHeight()*1.3f};
            for(const auto& tool:tools) {
                ImGui::PushID(tool.action);const bool enabled=Exists(p,graph,4) || std::string_view(tool.action)=="reader_end";
                ImGui::BeginDisabled(!enabled);
                // OWN1210-14: the active tool (Data Reader included) gets an accent frame, not only a slightly darker fill.
                if(tool.active){ImGui::PushStyleColor(ImGuiCol_Button,ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));ImGui::PushStyleColor(ImGuiCol_Border,ImGui::GetStyleColorVec4(ImGuiCol_CheckMark));ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,2);}
                if(ImGui::Button(tool.icon,size))Attempt([&]{
                    state->selected=graph;
                    const auto result=state->document->commands->Execute(CommandID{"plotlab.ui."+std::string(tool.action)});
                    if(!result)throw std::runtime_error(result.Error().technicalDetails);
                });
                if(tool.active){ImGui::PopStyleVar();ImGui::PopStyleColor(2);}
                ImGui::EndDisabled();
                if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    const char* shortcut="";for(const auto& item:menuCommands)if(std::string_view(item.action)==tool.action)shortcut=item.shortcut;
                    ImGui::SetTooltip("%s%s%s%s%s",tool.tip,*shortcut?" (":"",shortcut,*shortcut?")":"",enabled?"":" - activate a graph first.");
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild();ImGui::PopStyleColor();ImGui::PopStyleVar(3);
        ImGui::SetCursorScreenPos(saved);
    }
    void WorkspacePanel::ObjectManager() {
        auto& doc=*state->document;auto& p=*doc.project;
        if(removeLayer){if(Exists(p,removeLayer,5))Attempt([&]{doc.RemoveLayer(removeLayer);});removeLayer=0;} // OWN1210-10: pending Remove Layer, before anything reads the layer
        if(Exists(p,state->selected,4))objectGraph=state->selected;
        if(!Exists(p,objectGraph,4) || !pl::windowInSubproject(p,objectGraph))objectGraph=0;
        ImGui::SetNextWindowPos({ImGui::GetMainViewport()->WorkPos.x+ImGui::GetMainViewport()->WorkSize.x-290,ImGui::GetMainViewport()->WorkPos.y},ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize({285,430},ImGuiCond_FirstUseEver);
        windows.Render("Object Manager",objectManagerOpen,0,[&] {
            if(!objectGraph){ImGui::TextDisabled("Activate a graph to manage its layers and curves.");return;}
            const auto layer=pl::activeLayer(p,objectGraph);auto& editor=state->plotEditors[layer];
            editor.layer=layer;editor.layerId=layer;editor.context=pl::describePlotDetails(p,layer);
            if(!editor.details && !editor.selected.empty() && editor.objectGroup.empty()) {editor.detailsLevel=2;editor.detailsNode=std::stoull(editor.selected.front());}
            editor.removeLayer=[this](std::uint64_t id){removeLayer=id;}; // applied by the graph window next frame
            plot::RenderPlotObjectTree(editor,true);editor.removeLayer={};
            for(const auto& range:std::get<pl::Layer>(p.object(layer).data).ranges){ImGui::PushID(static_cast<int>(range.id));
                const bool current=doc.Workflow().rangeLayer==layer && doc.Workflow().rangeId==range.id;
                if(ImGui::Selectable(range.name.c_str(),current)){doc.Workflow().rangeLayer=layer;doc.Workflow().rangeId=range.id;
                    if(!editor.details)editor.detailsLevel=-1;editor.selected.clear(); // the range is now the Object Manager selection (Del target)
                    if(range.linearFit && !range.curves.empty())Attempt([&]{doc.Workflow().RunRange(layer,range.id);});}
                // OWN1210-43: right-click Delete and Del on the selected range / gadget, undoable.
                bool remove=current && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive() && editor.detailsLevel<0 && ImGui::IsKeyPressed(ImGuiKey_Delete,false);
                if(ImGui::BeginPopupContextItem("range-actions")){if(ImGui::MenuItem("Delete","Del"))remove=true;ImGui::EndPopup();}
                if(remove){const auto rangeId=range.id;ImGui::PopID();Attempt([&]{doc.Execute(pl::removeGraphRange(p,layer,rangeId));});break;}
                ImGui::PopID();}
            if(editor.layer!=layer && Exists(p,editor.layer,5)) {
                auto& target=state->plotEditors[editor.layer];
                target.selected=editor.selected;target.layer=editor.layer;target.detailsLevel=editor.detailsLevel;target.detailsNode=editor.detailsNode;
                target.objectGroup=editor.objectGroup;target.details=editor.details;target.detailsTargetExplicit=editor.detailsTargetExplicit;
                target.frameGesture.selected=editor.frameGesture.selected;editor.frameGesture.selected=false;
                editor.selected.clear();editor.details=false;
            }
            ApplyPlotEdits(objectGraph,layer);
            if(ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))state->selected=objectGraph;
            if(!editor.error.empty())ImGui::TextWrapped("%s",editor.error.c_str());
        },false,objectDock,layoutRebuilt,PanelKind::Tool,DockZone::Right);
    }
    void WorkspacePanel::RenderToolbar() {
        auto* viewport=ImGui::GetMainViewport();
        // OWN-26: Origin "Standard toolbar" - one slim flat strip of icon buttons on the main frame (not a dock window), available before any document is open.
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(4,2));ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,ImVec2(2,2));
        ImGui::PushStyleColor(ImGuiCol_Button,ImVec4(0,0,0,0));
        const bool toolbarVisible=ImGui::BeginViewportSideBar("##plotlab-app-toolbar",viewport,ImGuiDir_Up,ImGui::GetFrameHeight()+4,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse|ImGuiWindowFlags_NoDocking);
        if(toolbarVisible) {
            const auto button=[&](const char* icon,const char* label,const char* action) {
                ImGui::PushID(action);const bool enabled=ActionEnabled(action);
                ImGui::BeginDisabled(!enabled);
                if(ImGui::Button(icon)) Attempt([&]{const auto result=state->document->commands->Execute(CommandID{"plotlab.ui."+std::string(action)});if(!result)throw std::runtime_error(result.Error().technicalDetails);});
                ImGui::EndDisabled();
                if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s%s",label,enabled?"":" - activate a graph first.");
                ImGui::PopID();ImGui::SameLine();
            };
            button(ICON_FA_FILE,"New Project (Ctrl+N)","new");
            button(ICON_FA_TABLE,"New Workbook","new_book");
            button(ICON_FA_CHART_LINE,"New Graph","new_graph");
            button(ICON_FA_FILE_IMPORT,"Import","import");
            button(ICON_FA_FOLDER_OPEN,"Open (Ctrl+O)","open");
            button(ICON_FA_FLOPPY_DISK,"Save (Ctrl+S)","save");
            if(ImGui::Button(ICON_FA_BOOK_OPEN "##examples")) ImGui::OpenPopup("Examples");
            if(ImGui::IsItemHovered())ImGui::SetTooltip("Examples");
            if(ImGui::BeginPopup("Examples")){RenderExamples();ImGui::EndPopup();}
            ImGui::SameLine();button(ICON_FA_COPY,"Copy Page","copy_page");
            button(ICON_FA_FILE_EXPORT,"Export","export");
        }
        const float bottom=ImGui::GetWindowPos().y+ImGui::GetWindowSize().y;
        ImGui::End();ImGui::PopStyleColor();ImGui::PopStyleVar(2);
        const float reserved=std::max(0.f,bottom-viewport->WorkPos.y);
        viewport->WorkPos.y+=reserved;viewport->WorkSize.y=std::max(1.f,viewport->WorkSize.y-reserved);
        if(auto* dock=ImGui::DockBuilderGetNode(viewport->ID);dock && dock->Pos.y<bottom) {
            ImGui::DockBuilderSetNodePos(viewport->ID,viewport->WorkPos);
            ImGui::DockBuilderSetNodeSize(viewport->ID,viewport->WorkSize);
        }
    }
    void WorkspacePanel::RenderMenus(bool helpOnly) {
        const auto registry = state->document->commands;
        const auto drawItems = [&](const char* category) {
            for (const auto& item : menuCommands) {
                const auto meta = registry->GetMeta(CommandID{"plotlab.ui." + std::string(item.action)});
                if (!meta || meta->category != category || std::string_view(item.action)=="copy_page") continue;
                const bool enabled = ActionEnabled(item.action);
                const bool checked=std::string_view(item.action)=="object_manager"?objectManagerOpen:std::string_view(item.action)=="plot_toolbar"?plotToolbarOpen:std::string_view(item.action)=="folder_contents"?contentsPanelOpen:std::string_view(item.action)=="tools_toolbar"?toolsToolbarOpen:std::string_view(item.action)=="explorer"?IsVisible():false;
                if (ImGui::MenuItem(meta->name.c_str(), meta->description.c_str(), checked, enabled)) Attempt([&] {
                    const auto result = registry->Execute(meta->id); if (!result) throw std::runtime_error(result.Error().technicalDetails);
                });
                if (!enabled && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Activate a worksheet or graph and select the data for this action.");
            }
        };
        if (helpOnly) { if (ImGui::BeginMenu("Help")) { drawItems("Help"); ImGui::EndMenu(); } return; }
        for (const char* menu : {"File", "Edit", "View", "Plot", "Column", "Worksheet", "Graph", "Analysis"}) if (ImGui::BeginMenu(menu)) {
            if (std::string_view(menu) == "Column" && ImGui::BeginMenu("Set As...", !state->document->project->selectedColumns().empty())) { drawItems("Column/Set As..."); ImGui::EndMenu(); }
            if (std::string_view(menu) == "Analysis" && ImGui::BeginMenu("Gadgets")) { drawItems("Analysis/Gadgets"); ImGui::EndMenu(); } // Owner 12-10 #40
            drawItems(menu);
            if(std::string_view(menu)=="Edit" && ImGui::BeginMenu("Paste Format")) {
                auto& p=*state->document->project;const bool graph=Exists(p,state->selected,4);
                const char* scopes[]={"All","Series styles","Axes","Legend","Text"};
                for(int scope=0;scope<5;++scope)if(ImGui::BeginMenu(scopes[scope],graph)) {
                    for(int target=0;target<3;++target) {
                        const char* targets[]={"Selected series","All series in active plot","All plots in project"};
                        if(ImGui::MenuItem(targets[target]))Attempt([&] {
                            const auto layer=pl::activeLayer(p,state->selected);auto& editor=state->plotEditors[layer];
                            plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Format;edit.format=plot::GetFormatClipboard();edit.formatScope=static_cast<plot::FormatScope>(scope);
                            if(target==0)for(const auto& key:editor.selected)edit.formatTargets.push_back(std::stoull(key));
                            else if(target==1)edit.formatTargets={layer};
                            else for(const auto& [id,o]:p.objects())if(std::holds_alternative<pl::Graph>(o->data))edit.formatTargets.push_back(id);
                            const auto result=ExecutePlotEdit(*state->document->commands,state->document->project,layer,edit);
                            if(!result)throw std::runtime_error(result.Error().technicalDetails);
                        });
                    }
                    ImGui::EndMenu();
                }
                ImGui::EndMenu();
            }
            if (std::string_view(menu) == "Column" && ImGui::BeginMenu("Fill", CurrentSheet() != 0)) { drawItems("Column/Fill"); ImGui::EndMenu(); }
            if (std::string_view(menu) == "File" && ImGui::BeginMenu("Examples")) { RenderExamples(); ImGui::EndMenu(); }
            if (std::string_view(menu) == "File" && ImGui::BeginMenu("Recent", !state->recentFiles.empty())) {
                for (const auto& file : state->recentFiles) {
                    const auto label = Path(file.filename()).Utf8() + "##" + Path(file).Utf8();
                    if (ImGui::MenuItem(label.c_str())) Attempt([&] {
                        CommandContext context; context.Set("path", Path(file));
                        const auto result = registry->Execute(CommandID{"plotlab.ui.open"}, std::move(context));
                        if (!result) throw std::runtime_error(result.Error().technicalDetails);
                    });
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", Path(file).Utf8().c_str());
                }
                ImGui::EndMenu();
            }
            ImGui::EndMenu();
        }
    }
    void WorkspacePanel::ProcessCommands() {
        auto requests = std::move(state->uiRequests); state->uiRequests.clear();
        for (const auto& [id, path] : requests) Attempt([&] { RunAction(id.value.substr(std::string_view("plotlab.ui.").size()), path); });
    }
    void WorkspacePanel::RunAction(const std::string& action, const Path& path) {
        auto& doc = *state->document; auto& p = *doc.project;
        if (!ActionEnabled(action)) throw std::invalid_argument("Activate a worksheet or graph first.");
        if(action=="clear" && contentsFocused){remove=*contentsSelection.begin();removeColumns={contentsSelection.begin(),contentsSelection.end()};return;}
        const auto sheet = CurrentSheet();
        const auto graph = Exists(p, state->selected, 4) ? state->selected : 0;
        if(action=="clear" && graph) { // OWN-14: Delete removes the selected graphic object of the active layer.
            const auto layer=pl::activeLayer(p,graph);auto& editor=state->plotEditors[layer];
            if(editor.shapeSelected){plot::RemoveSelectedShape(std::get<pl::Layer>(p.object(layer).data).spec,editor);return;}
            // LAP-46 (Origin): Delete on a selected axis hides it; an axes-only layer (New Layer (Axes), no curves) is removed with it.
            if(editor.selectedAxis) {
                const auto side=*editor.selectedAxis;editor.selectedAxis.reset();
                if(p.children(layer).empty() && p.children(graph).size()>1){doc.RemoveLayer(layer);return;}
                const auto& spec=std::get<pl::Layer>(p.object(layer).data).spec;
                const auto& axis=side==plot::AxisSide::Bottom?std::optional{spec.x}:side==plot::AxisSide::Left?std::optional{spec.y}:side==plot::AxisSide::Top?spec.top:spec.right;
                if(!axis)return;
                plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Axis;edit.side=side;edit.axes={{layer,side}};edit.axis=*axis;edit.axis->visible=false;
                editor.pending.push_back(std::move(edit));return;
            }
            // LAP-38 (Origin): Delete removes the curve selected on the graph from its layer (undoable, the worksheet data stays).
            if(!editor.graphSelection.empty()) {
                plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Remove;edit.sourceLayer=layer;edit.series={editor.graphSelection};
                editor.graphSelection.clear();editor.selectedPoint.reset();editor.pending.push_back(std::move(edit));return;
            }
        }
        // kbvs2: the most specific selection wins - explorer items, graph object, cells, then the window itself.
        if((contentsFocused || explorerFocused) && (action=="copy" || action=="paste" || action=="add_columns" || action=="duplicate_window")) {
            if(action=="copy")CopyWindows(ItemSelection());
            else if(action=="paste")PasteWindows(Exists(p,contentsFolder,0)?contentsFolder:pl::enteredFolder(p));
            else DuplicateWindows(ItemSelection());
            return;
        }
        if(action=="duplicate_window"){DuplicateWindows({ActiveWindow()});return;}
        if(const auto window=ActiveWindow();window && !graph && !sheet && (action=="copy" || action=="paste" || action=="add_columns")) { // a note
            if(action=="copy")CopyWindows({window});else if(action=="paste")PasteWindows(p.object(window).parent);else DuplicateWindows({window});
            return;
        }
        if(!graph && !sheet && action=="paste"){PasteWindows(Exists(p,state->selected,0)?state->selected:pl::enteredFolder(p));return;}
        if(graph && (action=="copy" || action=="paste" || action=="add_columns")) { // OWN1210-44: Ctrl+C / Ctrl+V / Ctrl+D of graph objects
            const auto layer=pl::activeLayer(p,graph);auto& editor=state->plotEditors[layer];const auto& source=std::get<pl::Layer>(p.object(layer).data);
            const bool selected=editor.shapeSelected && *editor.shapeSelected<source.spec.annotations.size();
            if(action=="copy"){if(selected){shapeClipboard=source.spec.annotations[*editor.shapeSelected];windowClipboard.clear();}else CopyWindows({graph});return;}
            if(action=="add_columns" && !selected){DuplicateWindows({graph});return;}
            if(action=="paste" && !shapeClipboard){PasteWindows(p.object(graph).parent);return;}
            auto note=action=="paste"?shapeClipboard:selected?std::optional{source.spec.annotations[*editor.shapeSelected]}:std::nullopt;
            if(!note)return;
            // A copy lands a little down-right of the original (3 % of the frame). ponytail: linear step in data units, so on log axes it is uneven.
            double dx=.03,dy=-.03;
            if(!note->plotRelative && !(note->pageRelative && note->kind!=plot::Annotation::Kind::Text)) {
                const auto view=state->views.find(layer);
                const auto viewport=view!=state->views.end() && view->second.viewport?view->second.viewport:source.view.viewport;
                if(viewport){dx*=viewport->maxX-viewport->minX;dy*=viewport->maxY-viewport->minY;}else dx=dy=0;
            }
            note->x+=dx;note->y+=dy;note->x2+=dx;note->y2+=dy;
            if(action=="paste")shapeClipboard=note; // the next paste cascades
            plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Annotation;edit.annotationAppend=true;edit.annotation=*note;editor.pending.push_back(std::move(edit));
            editor.shapeSelected=source.spec.annotations.size(); // the new object is appended last and becomes the selection
            return;
        }
        if(action.starts_with("tool_")) {
            static const std::pair<const char*,plot::PlotTool> tools[]={{"tool_zoom",plot::PlotTool::Zoom},{"tool_pan",plot::PlotTool::Pan},{"tool_screen",plot::PlotTool::ScreenReader},
                {"tool_text",plot::PlotTool::Text},{"tool_line",plot::PlotTool::Line},{"tool_arrow",plot::PlotTool::Arrow},{"tool_rect",plot::PlotTool::Rectangle},{"tool_select",plot::PlotTool::DataSelector}};
            for(const auto& [name,tool]:tools)if(action==name)doc.SetTool(doc.ReaderLayer(graph)?doc.ReaderLayer(graph):pl::activeLayer(p,graph),tool);
            return;
        }
        if(action=="zoom_out") {
            const auto layer=pl::activeLayer(p,graph);const auto view=state->views.find(layer);
            const auto& spec=std::get<pl::Layer>(p.object(layer).data).spec;
            const auto viewport=view!=state->views.end()&&view->second.viewport?view->second.viewport:std::get<pl::Layer>(p.object(layer).data).view.viewport;
            if(viewport)if(const auto bounds=plot::ZoomedBounds(*viewport,spec.x,spec.y,2)){plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Rescale;edit.bounds=*bounds;state->plotEditors[layer].pending.push_back(std::move(edit));}
            return;
        }
        const auto type=std::find_if(std::begin(plot::PlotTypeCommands),std::end(plot::PlotTypeCommands),[&](const auto& type){return action==type.action;});
        if(type!=std::end(plot::PlotTypeCommands)) {
            if(sheet)PlotSelection(sheet,type->kind);
            else {const auto layer=pl::activeLayer(p,graph);auto& editor=state->plotEditors[layer];plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Kind;edit.series=editor.selected;edit.seriesKind=type->kind;doc.EditPlot(layer,edit);}
        }
        else if(action=="reader") {
            const auto layer=doc.ReaderLayer(graph)?doc.ReaderLayer(graph):pl::activeLayer(p,graph);
            auto& view=state->views.try_emplace(layer,std::get<pl::Layer>(p.object(layer).data).view).first->second;
            doc.ReaderMode(layer,!view.reader.enabled,view.reader.cursor,view.reader.linkedX);
        }
        else if(action=="reader_end") {
            if(!ImGui::GetIO().WantTextInput && !ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId))doc.EndReader();
        }
        else if(action=="variables"){if(!variablesPanel)variablesPanel=CreateRef<VariablesPanel>(doc);variablesPanel->Open();}
        else if(action=="tags"){if(!tagPanel)tagPanel=CreateRef<TagPanel>(doc);tagPanel->Open(state->selected?state->selected:p.root());}
        else if(action=="enter_subproject" || action=="leave_subproject"){state->EnterSubproject(action=="enter_subproject"?state->selected:0);contentsFolder=pl::enteredFolder(p);contentsView=0;}
        else if(action=="object_manager")objectManagerOpen=!objectManagerOpen;
        else if(action=="plot_toolbar")plotToolbarOpen=!plotToolbarOpen;
        else if(action=="folder_contents")contentsPanelOpen=!contentsPanelOpen;
        else if(action=="tools_toolbar")toolsToolbarOpen=!toolsToolbarOpen;
        else if(action=="add_range") {const auto layer=pl::activeLayer(p,graph);AddRange(layer,false);}
        else if(action=="gadget_fit") {const auto layer=pl::activeLayer(p,graph);AddGadget(layer);}
        else if(action.starts_with("add_layer"))doc.AddLayer(graph,doc.NextName(5,"Layer",graph),&state->views,LayerAxesForAction(action));
        else if(action=="toggle_top_axis" || action=="toggle_right_axis")doc.ToggleOppositeAxis(pl::activeLayer(p,graph),action=="toggle_top_axis");
        else if(action=="add_inset") {pl::Layer inset;inset.active=true;inset.frame=InsetFrame(p,graph);inset.spec.autoFit=plot::AutoFit::Once;doc.Execute(pl::createLayer(p,graph,doc.NextName(5,"Inset",graph),std::move(inset)));}
        else if(action=="merge_graph")mergePopupGraph=graph;
        else if(action=="fit_layer_to_page") { // LAP-37 (Origin Graph menu): the active layer takes the whole page
            const auto layer=pl::activeLayer(p,graph);auto l=std::get<pl::Layer>(p.object(layer).data);l.frame={0,0,1,1};doc.Execute(pl::editLayer(p,layer,std::move(l)));
        }
        else if(action=="fit_page_to_layer") { // LAP-37: the page shrinks to the bounding box of its layers; the layers keep their size in mm
            double x0=1,y0=1,x1=0,y1=0;
            for(auto layer:p.children(graph)){const auto& f=std::get<pl::Layer>(p.object(layer).data).frame;x0=std::min(x0,f[0]);y0=std::min(y0,f[1]);x1=std::max(x1,f[0]+f[2]);y1=std::max(y1,f[1]+f[3]);}
            if(x1<=x0 || y1<=y0)return;
            std::vector<pl::Object> changes;auto page=p.object(graph);auto& g=std::get<pl::Graph>(page.data);g.widthMm*=x1-x0;g.heightMm*=y1-y0;changes.push_back(std::move(page));
            for(auto layer:p.children(graph)){auto object=p.object(layer);auto& f=std::get<pl::Layer>(object.data).frame;f={(f[0]-x0)/(x1-x0),(f[1]-y0)/(y1-y0),f[2]/(x1-x0),f[3]/(y1-y0)};changes.push_back(std::move(object));}
            doc.Execute(p.change("Fit page to layers",std::move(changes)));
        }
        else if(action=="copy_page") { OpenGraphExport(WorkspaceExportSource(state,graph),true); }
        else if (action == "new") state->File(FileAction::New);
        else if (action == "open") state->File(FileAction::Open, path);
        else if (action == "save" || action == "save_as") state->Save(action == "save_as");
        else if (action == "import") BeginImport();
        else if(action=="save_analysis_template") { // plreimp4: the active imported sheet's chain to a reusable file
            if(!sheet)throw std::invalid_argument("Activate an imported worksheet first.");
            if(auto file=SaveFileDialog({"Analysis template","plotanalysis"},"analysis.plotanalysis"))
                pl::saveAnalysisTemplateFile(CaptureSheetTemplate(doc,sheet,Path(file->Native().stem()).Utf8()),file->Native());
        }
        else if(action=="reimport"){if(!state->importPanel)state->importPanel=CreateRef<ImportPanel>(*state);state->importProject=doc.project;state->importPanel->OpenLinked(sheet);}
        else if(action=="layers")layerPopupGraph=graph;
        else if(action=="uncertainty")errorPopupGraph=graph;
        else if (action == "map" || action == "map_settings" || action == "analysis" || action == "global_fit" || action == "extrapolate" || action == "multi_peak" || action == "templates" || action == "export_data" || action == "image_map" || action == "batch_processing") {
            if(!state->workflowPanel)state->workflowPanel=CreateRef<PlotWorkflowPanel>(*state);
            if(action=="map")state->workflowPanel->OpenMap(sheet);
            else if(action=="map_settings")state->workflowPanel->EditMap(graph);
            else if(action=="analysis") {state->workflowPanel->OpenAnalysis(sheet,graph);if(sheet && sheetViews[sheet].column){auto recipe=doc.Workflow().panel.Recipe();recipe.yColumn=sheetViews[sheet].column;doc.Workflow().panel.SetRecipe(std::move(recipe));}}
            else if(action=="global_fit" || action=="extrapolate" || action=="multi_peak") {
                state->workflowPanel->OpenAnalysis(sheet,graph);auto& panel=doc.Workflow().panel;auto recipe=panel.Recipe();
                const auto operation=action=="multi_peak"?pl::ScientificOperation::MultiPeakFit:action=="extrapolate"?pl::ScientificOperation::Extrapolate:pl::isAnalysisFit(recipe.settings.operation)?recipe.settings.operation:pl::ScientificOperation::ExponentialFit;
                if(recipe.settings.operation!=operation){recipe.settings={};recipe.settings.operation=operation;recipe.globalInputs.clear();}
                panel.SetRecipe(std::move(recipe));if(action=="global_fit")panel.OpenGlobal();
            }
            else if(action=="templates")state->workflowPanel->OpenTemplates();
            else if(action=="batch_processing")state->workflowPanel->OpenBatchAnalysis();
            else if(action=="export_data")state->workflowPanel->OpenData(sheet);
            else state->workflowPanel->OpenImage();
        }
        else if (action == "undo" || action == "redo") {
            const auto result = action == "undo" ? doc.undo->Undo() : doc.undo->Redo();
            if (!result) throw std::runtime_error(result.Error().technicalDetails);
        } else if (action == "explorer") SetVisible(!IsVisible());
        else if (action == "python_console") consoleWindow=!consoleWindow;
        else if (action == "python_script") OpenScript();
        else if (action == "python_history") historyWindow=!historyWindow;
        else if (action == "cut") ColumnAction(sheet,{sst::ui::worksheet::ColumnAction::Cut});
        else if(action=="copy_format" || action=="paste_format") {
            auto& editor=state->plotEditors[pl::activeLayer(p,graph)];
            if(action=="copy_format")plot::CopyPlotFormat(editor);else plot::PastePlotFormat(editor);
        }
        else if (action == "copy") { // kbvs2: no cells selected = copy the workbook window
            if(sheetViews[sheet].columns.empty())CopyWindows({p.object(sheet).parent});else {CopySelection(sheet);windowClipboard.clear();}
        }
        else if (action == "paste") {
            if(sheetViews[sheet].columns.empty() && !windowClipboard.empty())PasteWindows(p.object(p.object(sheet).parent).parent);
            else PasteSelection(sheet, ImGui::GetClipboardText());
        }
        else if (action == "paste_special") BeginPasteSpecial();
        else if (action == "clear") {
            const auto& selection = sheetViews[sheet];
            if (selection.row && p.selection().worksheet != sheet) throw std::invalid_argument("Selection belongs to another worksheet.");
            doc.ClearCells(sheet, {selection.columns.begin(), selection.columns.end()}, selection.row ? p.selection().rows : std::vector<pl::Id>{});
        }
        else if (action.starts_with("set_")) {
            const auto designation = action == "set_none" ? pl::Role::None : action == "set_x" ? pl::Role::X : action == "set_y" ? pl::Role::Y : action == "set_z" ? pl::Role::Z : action == "set_yerr" ? pl::Role::YError : action == "set_xerr" ? pl::Role::XError : action == "set_label" ? pl::Role::Label : pl::Role::Disregard;
            SetSelectedRole(designation);
        } else if (action == "values" || action == "properties") {
            auto& selected = sheetViews[sheet]; if (!Exists(p, selected.column, 3)) throw std::invalid_argument("Select a column first.");
            EditColumn(selected.column); valuesDialog = action == "values";
        } else if (action == "add_columns") AddColumnNow(sheet); // kbvs2 (Origin): Ctrl+D adds one column at the end, no dialog
        else if (action == "add_columns_dialog" || action == "add_rows") BeginInsert(sheet,action=="add_rows");
        else if (action == "mask" || action == "unmask") MaskSelection(sheet, action == "mask");
        else if (action == "fill_sequence" || action == "fill_random") FillSelection(sheet, action == "fill_random");
        else if (action == "fit_column_width") { const auto& selected = p.selectedColumns(); FitColumnWidths(sheet, {selected.begin(), selected.end()}); }
        else if (action == "sort_column" || action == "sort_sheet" || action == "statistics") {
            operationsSheet = sheet; dataAction = action == "statistics" ? 13 : 0; columnOnly = action == "sort_column"; confirmBreak = false;
        } else if (action == "add_sheet") NewWorksheet(p.object(sheet).parent);
        else if (action == "new_folder") state->selected = doc.Create(Exists(p, state->selected, 0) ? state->selected : contentsFolder?contentsFolder:pl::enteredFolder(p), 0, doc.NextName(0,"Folder"));
        else if (action == "new_book") NewWorkbook(Exists(p, state->selected, 0) ? state->selected : contentsFolder?contentsFolder:pl::enteredFolder(p));
        else if (action == "new_note") state->Show(doc.Create(Exists(p,state->selected,0)?state->selected:contentsFolder?contentsFolder:pl::enteredFolder(p),8,doc.NextName(8,"Note")));
        else if (action == "new_graph" || action == "contents") BeginGraphDialog(action == "new_graph" ? 0 : graph, sheet);
        else if (action == "rename") { rename = state->selected; name = p.object(rename).name; }
        else if (action == "delete_object") remove = state->selected;
        else if (action == "delete_graph") remove = graph;  // OWN-12: same confirm + undoable DeleteObjects path as delete_object
        else if (action == "activate") state->Show(state->selected);
        else if (action == "help") helpDialog = true;
        else if (action == "about") Application::Get().GetEditorLayer().ShowAbout();
        else if (graph) {
            auto& editor = state->plotEditors[pl::activeLayer(*state->document->project,graph)];
            if (action == "details") { const auto plots = p.children(p.children(graph).front()); if (editor.selected.empty() && !plots.empty()) editor.Select(std::to_string(plots.front()), false); editor.details = true; }
            else if (action == "axes") editor.axisDialog = plot::AxisSide::Bottom;
            else if (action == "legend") editor.legendDialog = true;
            else if (action == "export") { exportGraph = graph; const auto& g = std::get<pl::Graph>(p.object(graph).data); width = g.widthMm; height = g.heightMm; }
            else if (action == "rescale") RescaleLinked(*state,p,graph);
        }
    }
    void WorkspacePanel::Activate(pl::Id id) {
        const auto& p = *state->document->project;
        if (Exists(p, id, 2)) { activeSheets[p.object(id).parent] = id; id = p.object(id).parent; }
        if (!p.objects().contains(id)) return;
        const char* prefix = Exists(p, id, 1) ? "Workbook: " : Exists(p, id, 4) ? "Graph: " : Exists(p,id,8)?"Note: ":nullptr;
        if (prefix) windows.Activate(Title(prefix, p.object(id), p.id()));
    }
    void WorkspacePanel::DataOperations(pl::Id sheet) {
        namespace widgets=sst::ui::widgets;
        if(!ImGui::CollapsingHeader("Sort, filter and data operations",ImGuiTreeNodeFlags_DefaultOpen)) return;
        auto& doc=*state->document;auto& p=*doc.project;auto columns=p.children(sheet);if(columns.empty()) return;
        ImGui::PushID("data_operations");
        static const char* actions[]={"Sort","Filter","Mask","Find and replace","Transpose","Stack","Unstack","Split","Join","Extract","Reduce rows","Normalize","Interpolate","Linked statistics","Frequency count"};
        widgets::Combo("Operation",&dataAction,actions,IM_ARRAYSIZE(actions));
        dataColumn=std::clamp(dataColumn,0,static_cast<int>(columns.size()-1));
        dataSecondColumn=std::clamp(dataSecondColumn,0,static_cast<int>(columns.size()-1));
        if(widgets::BeginCombo("Column",p.object(columns[dataColumn]).name.c_str())) {for(int i=0;i<static_cast<int>(columns.size());++i) {ImGui::PushID(std::to_string(columns[i]).c_str());if(ImGui::Selectable(p.object(columns[i]).name.c_str(),i==dataColumn)) dataColumn=i;ImGui::PopID();}widgets::EndCombo();}
        if(dataAction==0) {
            // Range line: states what the click moves before it happens (union of every set holding the key).
            if(const auto sets=LinkSetsContaining(p,sheet,columns[dataColumn]);sets.empty()) ImGui::TextWrapped("Range: this column alone. Column only sorting breaks row correspondence.");
            else {
                std::set<pl::Id> union_;std::string names;
                for(const auto* set:sets) {for(auto id:set->members) if(union_.insert(id).second && p.objects().contains(id)) names+=(names.empty()?"":", ")+p.object(id).name;}
                ImGui::TextWrapped("Range: %d linked set%s, %d columns move together (%s). Latest sort wins.",static_cast<int>(sets.size()),sets.size()==1?"":"s",static_cast<int>(union_.size()),names.c_str());
            }
            widgets::Checkbox("Descending",&descending); widgets::Checkbox("Column only",&columnOnly);
            if(columnOnly) {ImGui::TextWrapped("Warning: sorting one column breaks row correspondence.");widgets::Checkbox("Confirm breaking row correspondence",&confirmBreak);}
            if(!columnOnly) {
            if(widgets::BeginCombo("Next sort key",p.object(columns[dataSecondColumn]).name.c_str())) {for(int i=0;i<static_cast<int>(columns.size());++i) {ImGui::PushID(std::to_string(columns[i]).c_str());if(ImGui::Selectable(p.object(columns[i]).name.c_str(),i==dataSecondColumn)) dataSecondColumn=i;ImGui::PopID();}widgets::EndCombo();}
            if(ImGui::SmallButton("Add nested key")) nestedKeys.emplace_back(columns[dataSecondColumn],descending);
            ImGui::SameLine();if(ImGui::SmallButton("Clear nested keys")) nestedKeys.clear();
            for(const auto& [key,desc]:nestedKeys) if(p.objects().contains(key)) ImGui::Text("Then %s (%s)",p.object(key).name.c_str(),desc?"descending":"ascending");
        }
        }
        if(dataAction==1 || dataAction==9) {
            widgets::Combo("Condition",&filterKind,"Range\0Equality\0Contains\0Top-N\0");
            if(filterKind==0) {widgets::Double("Minimum (column units)",&filterMinimum);widgets::Double("Maximum (column units)",&filterMaximum);}
            else if(filterKind==3) widgets::Int("Top-N rows",&topN,1,1,1000000);
            else if(filterKind==1 && std::get<pl::Column>(p.object(columns[dataColumn]).data).values().index()==0) widgets::Double("Equal value (column units)",&filterMinimum);
            else widgets::Text("Match text",&filterText);
            ImGui::TextWrapped("Filters hide rows in worksheets and graphs. Source values are preserved. Formula exclusion is an explicit formula option.");
        }
        if(dataAction==2) {widgets::Int("First row (zero-based)",&maskFirst,1,0,1000000);widgets::Int("End row (exclusive)",&maskEnd,1,0,1000000);widgets::Checkbox("Whole rows",&maskRows);
            if(widgets::BeginLabelledRow("Mask colour")) {ImGui::ColorEdit4("##colour",&maskTint.x);widgets::EndLabelledRow();}}
        if(dataAction==3) {
            if(std::get<pl::Column>(p.object(columns[dataColumn]).data).values().index()==0) {widgets::Double("Find value (column units)",&filterMinimum);widgets::Double("Replace value (column units)",&replaceNumber);}
            else {widgets::Text("Find text",&filterText);widgets::Text("Replace text",&replacement);}
        }
        if(dataAction==4 || dataAction==5 || dataAction==9 || dataAction==10 || dataAction==11 || dataAction==13 || dataAction==14) {
            std::erase_if(operationColumns,[&](auto id){return std::find(columns.begin(),columns.end(),id)==columns.end();});
            if(widgets::BeginCombo("Columns to process",operationColumns.empty()?"All columns":"Selected columns")) {
                if(ImGui::Selectable("Use all columns",operationColumns.empty())) operationColumns.clear();
                for(auto id:columns) {ImGui::PushID(std::to_string(id).c_str());bool selected=operationColumns.contains(id);if(widgets::Checkbox(p.object(id).name.c_str(),&selected)) {if(selected) operationColumns.insert(id);else operationColumns.erase(id);}ImGui::PopID();}widgets::EndCombo();
            }
        }
        if(dataAction>=4 && dataAction!=11) widgets::Text("Output worksheet name",&operationName);
        if(dataAction==6 || dataAction==11 || dataAction==12) {
            if(widgets::BeginCombo(dataAction==6?"Group column":"X column",p.object(columns[dataSecondColumn]).name.c_str())) {for(int i=0;i<static_cast<int>(columns.size());++i) {ImGui::PushID(std::to_string(columns[i]).c_str());if(ImGui::Selectable(p.object(columns[i]).name.c_str(),i==dataSecondColumn)) dataSecondColumn=i;ImGui::PopID();}widgets::EndCombo();}
        }
        if(dataAction==7) widgets::Int("Split before row (zero-based)",&maskEnd,1,1,1000000);
        if(dataAction==8 && widgets::BeginCombo("Append worksheet",joinSheet && p.objects().contains(joinSheet)?p.object(joinSheet).name.c_str():"Choose worksheet")) {for(const auto& [key,o]:p.objects()) if(std::holds_alternative<pl::Worksheet>(o->data) && key!=sheet) {ImGui::PushID(std::to_string(key).c_str());if(ImGui::Selectable(o->name.c_str(),key==joinSheet)) joinSheet=key;ImGui::PopID();}widgets::EndCombo();}
        if(dataAction==12) widgets::Text("New X values (comma-separated)",&filterText);
        if(dataAction==10) {operationMode=std::clamp(operationMode,0,1);widgets::Combo("Reduction",&operationMode,"Every n-th row\0Group average\0");widgets::Int("Every n rows",&everyN,1,1,1000000);}
        if(dataAction==11) {operationMode=std::clamp(operationMode,0,3);widgets::Combo("Normalization",&operationMode,"Max\0Range\0Area\0Value at X\0");if(operationMode==3) widgets::Double("Normalize at X (X units)",&normalizationX);}
        if(dataAction==14) {widgets::Checkbox("Exclude filtered rows",&excludeFiltered);ImGui::TextWrapped("Count distinct finite values or nonempty text. Masks are excluded; a result worksheet is created per column.");}
        if(dataAction==13) {operationMode=std::clamp(operationMode,0,1);widgets::Combo("Statistics axis",&operationMode,"Column\0Row\0");widgets::Checkbox("Exclude filtered rows",&excludeFiltered);ImGui::TextWrapped("Linked count, sum, mean, min, max and sample standard deviation (N-1). Masks and nonfinite/missing values are excluded; count reports the usable N. Row statistics combine selected numeric columns; choose matching units.");}
        auto submit=[&](bool clear) {
            if(dataAction==0 && columnOnly && !LinkSetsContaining(p,sheet,columns[dataColumn]).empty()) {
                // A linked column is never sorted alone: its set is sorted by key instead.
                pl::LinkSetRequest r;r.action=pl::LinkSetAction::Sort;r.worksheet=sheet;r.key=columns[dataColumn];r.descending=descending;
                doc.WorksheetCommand(std::move(r));return;
            }
            pl::DataRequest request;request.action=static_cast<pl::DataAction>(dataAction);request.worksheet=sheet;request.column=columns[dataColumn];request.name=operationName;
            if(!operationColumns.empty())request.columns=std::vector<pl::Id>(operationColumns.begin(),operationColumns.end());
            if(dataAction==0){request.keys={{columns[dataColumn],descending}};request.keys.insert(request.keys.end(),nestedKeys.begin(),nestedKeys.end());request.columnOnly=columnOnly;request.confirmBreakRows=confirmBreak;}
            if(dataAction==1 || dataAction==9){
                pl::Filter filter;filter.column=columns[dataColumn];filter.kind=static_cast<pl::FilterKind>(filterKind);filter.minimum=filterMinimum;filter.maximum=filterMaximum;if(topN<0)throw std::invalid_argument("Expected nonnegative count");filter.count=topN;
                filter.value=std::get<pl::Column>(p.object(filter.column).data).values().index()==0?pl::CellValue{filterMinimum}:pl::CellValue{filterText};
                if(!clear){request.filters=std::get<pl::Worksheet>(p.object(sheet).data).filters;std::erase_if(request.filters,[&](const auto& f){return f.column==filter.column;});request.filters.push_back(std::move(filter));}
            }
            if(dataAction==2){if(maskFirst<0 || maskEnd<0)throw std::invalid_argument("Expected nonnegative row index");request.rowFrom=maskFirst;request.rowTo=maskEnd;request.masked=!clear;request.color=ImGui::ColorConvertFloat4ToU32(maskTint);if(maskRows)request.column=0;}
            if(dataAction==3){const bool numeric=std::get<pl::Column>(p.object(columns[dataColumn]).data).values().index()==0;request.find=numeric?pl::CellValue{filterMinimum}:pl::CellValue{filterText};request.replacement=numeric?pl::CellValue{replaceNumber}:pl::CellValue{replacement};request.columns=std::vector<pl::Id>{columns[dataColumn]};}
            if(dataAction==6){request.keyColumn=columns[dataSecondColumn];request.valueColumn=columns[dataColumn];}
            if(dataAction==7){if(maskEnd<0)throw std::invalid_argument("Expected nonnegative row index");request.atRow=maskEnd;}
            if(dataAction==8)request.otherWorksheet=joinSheet;
            if(dataAction==11 || dataAction==12)request.xColumn=columns[dataSecondColumn];
            if(dataAction==11){request.xValue=normalizationX;request.normalization=static_cast<pl::Normalization>(std::clamp(operationMode,0,3));}
            if(dataAction==12)request.newX=ParseNumericList(filterText);
            if(dataAction==10){if(everyN<0)throw std::invalid_argument("Expected nonnegative stride");request.everyN=everyN;request.reduction=operationMode==1?pl::Reduction::GroupAverage:pl::Reduction::EveryNth;}
            if(dataAction==14)request.excludeFiltered=excludeFiltered;
            if(dataAction==13){request.axis=operationMode==1?pl::StatisticsAxis::Row:pl::StatisticsAxis::Column;request.excludeFiltered=excludeFiltered;}
            auto response=doc.WorksheetCommand(std::move(request),dataAction!=0 && dataAction!=1 && dataAction!=9);
            if(response.error)throw std::runtime_error(response.message);
            for(auto id:response.worksheets)state->Show(id);
        };
        if(ImGui::Button("Apply operation")) Attempt([&]{submit(false);});
        if(dataAction==1 || dataAction==2) {ImGui::SameLine();if(ImGui::Button(dataAction==1?"Clear all filters":"Unmask range")) Attempt([&]{submit(true);});}
        ImGui::PopID();
    }
    void WorkspacePanel::SelectColumn(pl::Id sheet, pl::Id column, bool extend, bool toggle)
    {
        auto& p=*state->document->project;
        auto& v = sheetViews[sheet];
        v.columns.clear();for(auto id:p.selectedColumns())if(p.object(id).parent==sheet)v.columns.insert(id);
        auto columns = p.children(sheet);
        std::erase_if(columns,[&](auto id){return std::get<pl::Column>(state->document->project->object(id).data).hidden;});
        auto first = std::find(columns.begin(), columns.end(), v.anchorColumn);
        auto last = std::find(columns.begin(), columns.end(), column);
        if (last == columns.end()) return;
        if (extend && first != columns.end()) {
            v.columns.clear();
            if (first > last) std::swap(first, last);
            v.columns.insert(first, last + 1);
        } else {
            if (!toggle) v.columns.clear();
            if (toggle && v.columns.contains(column)) v.columns.erase(column);
            else v.columns.insert(column);
            v.anchorColumn = column;
        }
        v.column = column;
        if(metadata && valuesDialog) {
            if(metadata!=column)EditColumn(column);
            if(ImGui::GetCurrentContext())if(auto* dialog=ImGui::FindWindowByName("Set Values"))ImGui::BringWindowToDisplayFront(dialog);
        }
        v.row = v.anchorRow = 0;
        std::vector<pl::Id> selected;
        if(extend || toggle)for(auto id:p.selectedColumns())if(p.object(id).parent!=sheet)selected.push_back(id);
        selected.insert(selected.end(),v.columns.begin(),v.columns.end());p.selectColumns(std::move(selected));
        p.select({sheet, 0, sheet, 0, {}});
    }
    void WorkspacePanel::SelectCell(pl::Id sheet, pl::Id column, pl::Id row, bool extend)
    {
        auto& p = *state->document->project;
        auto& v = sheetViews[sheet];
        const auto& rows = std::get<pl::Worksheet>(p.object(sheet).data).rows;
        if (!extend || !v.anchorRow) { v.anchorRow = row; v.anchorColumn = column; }
        auto first = std::find(rows.begin(), rows.end(), v.anchorRow);
        auto last = std::find(rows.begin(), rows.end(), row);
        if (first == rows.end() || last == rows.end()) return;
        auto anchor = v.anchorRow;
        SelectColumn(sheet, column, extend, false);
        v.anchorRow = anchor; v.row = row;
        if (first > last) std::swap(first, last);
        pl::Selection selection{sheet, 0, sheet};
        for (auto it = first; it <= last; ++it)
            if (p.rowVisible(sheet, static_cast<std::size_t>(it - rows.begin()))) selection.rows.push_back(*it);
        p.select(std::move(selection));
    }
    void WorkspacePanel::MaskSelection(pl::Id sheet, bool masked)
    {
        auto& doc = *state->document; auto& p = *doc.project;
        const auto& v = sheetViews[sheet];
        if (v.columns.empty()) throw std::invalid_argument("Select cells or columns first.");
        const auto& rows = std::get<pl::Worksheet>(p.object(sheet).data).rows;
        const auto& selected = p.selection();
        const auto selectedRow = [&](auto row) { return !v.row || (selected.worksheet == sheet && std::find(selected.rows.begin(), selected.rows.end(), row) != selected.rows.end()); };
        std::map<pl::Id, pl::Object> changes;
        const auto columnMasks = [&](pl::Id column) -> auto& {
            if (!changes.contains(column)) changes.emplace(column, p.object(column));
            return std::get<pl::Column>(changes.at(column).data).masks;
        };
        // Masks are keyed by record identity: a column's link set rows, or the worksheet rows when unlinked.
        const auto& sheetData = std::get<pl::Worksheet>(p.object(sheet).data);
        if (!masked) {
            // Sheet-level entries under the selected columns move to the other columns, keyed by their identities.
            for (auto column : v.columns) {
                const auto& ids = pl::recordIdentities(sheetData, column);
                for (std::size_t r = 0; r < rows.size(); ++r) if (selectedRow(rows[r])) if (const auto it = sheetData.masks.find(ids[r]); it != sheetData.masks.end()) {
                    if (!changes.contains(sheet)) changes.emplace(sheet, p.object(sheet));
                    std::get<pl::Worksheet>(changes.at(sheet).data).masks.erase(ids[r]);
                    for (auto other : p.children(sheet)) if (!v.columns.contains(other)) columnMasks(other).try_emplace(pl::recordIdentities(sheetData, other)[r], it->second);
                }
            }
        }
        std::vector<pl::Object> updates;
        for (auto column : v.columns) {
            auto& masks = columnMasks(column);
            const auto& ids = pl::recordIdentities(sheetData, column);
            for (std::size_t r = 0; r < rows.size(); ++r) if (selectedRow(rows[r])) {
                if (masked) masks[ids[r]] = IM_COL32(255, 65, 65, 180);
                else masks.erase(ids[r]);
            }
        }
        for (auto& [column, o] : changes) updates.push_back(std::move(o));
        if (!updates.empty()) {
            doc.Execute(p.change(masked ? "Mask selection" : "Unmask selection", std::move(updates)));
            std::string indices="[";for(std::size_t r=0;r<rows.size();++r)if(selectedRow(rows[r])){if(indices.size()>1)indices+=",";indices+=std::to_string(r);}indices+="]";
            for(auto column:v.columns)doc.RecordPython("project.by_id("+std::to_string(column)+").mask["+indices+"] = "+(masked?"True":"False"));
        }
    }
    void WorkspacePanel::FillSelection(pl::Id sheet, bool random)
    {
        pl::ColumnBatch request;request.worksheet=sheet;request.columns={sheetViews[sheet].columns.begin(),sheetViews[sheet].columns.end()};
        request.action=random?pl::ColumnBatchAction::Uniform:pl::ColumnBatchAction::Rows;request.seed=std::random_device{}();
        state->document->WorksheetCommand(std::move(request));
    }
    void WorkspacePanel::CopySelection(pl::Id sheet)
    {
        const auto& p = *state->document->project; const auto& v = sheetViews[sheet];
        const auto& selected=p.selectedColumns();
        state->document->columnClipboard=p.copyColumns(selected.empty()?std::vector<pl::Id>(v.columns.begin(),v.columns.end()):selected);
        const auto& rows = std::get<pl::Worksheet>(p.object(sheet).data).rows;
        std::string text;
        bool firstRow = true;
        for (std::size_t r = 0; r < rows.size(); ++r) {
            if (!p.rowVisible(sheet, r) || (v.row && std::find(p.selection().rows.begin(), p.selection().rows.end(), rows[r]) == p.selection().rows.end())) continue;
            if (!firstRow) text += '\n'; firstRow = false;
            bool first = true;
            for (auto column : p.children(sheet)) if (v.columns.contains(column)) {
                if (!first) text += '\t'; first = false;
                const auto& values = std::get<pl::Column>(p.object(column).data).values();
                if (const auto* numbers = std::get_if<std::vector<double>>(&values)) {
                    if (!std::isnan((*numbers)[r])) text += pl::fullPrecision((*numbers)[r]);
                } else text += std::get<std::vector<std::string>>(values)[r];
            }
        }
        ImGui::SetClipboardText(text.c_str());
    }
    void WorkspacePanel::PasteSelection(pl::Id sheet, const char* clipboard)
    {
        if (!clipboard || !*clipboard) return;
        auto& doc = *state->document; auto& p = *doc.project; const auto& v = sheetViews[sheet];
        auto columns = p.children(sheet);
        auto start = std::find_if(columns.begin(),columns.end(),[&](auto id){return v.columns.contains(id);});
        const auto columnFrom = start == columns.end() ? 0 : static_cast<std::size_t>(start - columns.begin());
        const auto& rowIds = std::get<pl::Worksheet>(p.object(sheet).data).rows;
        auto row = v.row?std::find_if(rowIds.begin(),rowIds.end(),[&](auto id){return std::find(p.selection().rows.begin(),p.selection().rows.end(),id)!=p.selection().rows.end();}):rowIds.end();
        const auto rowFromIndex = row == rowIds.end() ? 0 : static_cast<std::size_t>(row - rowIds.begin());
        // TSV is an external clipboard edge. Plain paste deliberately does not detect headers.
        std::vector<std::vector<std::string>> cells;
        std::string_view text(clipboard);
        while (!text.empty()) {
            auto end = text.find('\n'); auto line = text.substr(0, end);
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            std::vector<std::string> fields;
            for (;;) {
                auto tab = line.find('\t'); fields.emplace_back(line.substr(0, tab));
                if (tab == std::string_view::npos) break;
                line.remove_prefix(tab + 1);
            }
            cells.push_back(std::move(fields));
            if (end == std::string_view::npos) break;
            text.remove_prefix(end + 1);
        }
        std::size_t fieldCount = 0; for (const auto& line : cells) fieldCount = std::max(fieldCount, line.size());
        std::vector<pl::Id> targets;
        if(v.columns.size()>1)for(auto id:columns)if(v.columns.contains(id))targets.push_back(id);
        if(!targets.empty() && fieldCount!=1 && fieldCount!=targets.size())throw std::invalid_argument("Clipboard width must match the selected columns, or contain one column to repeat.");
        auto group = doc.undo->ScopedGroup("Paste TSV");
        try {
            if(targets.empty()) {
                while (columns.size() < columnFrom + fieldCount) columns.push_back(doc.AddColumn(sheet));
                targets.assign(columns.begin()+columnFrom,columns.begin()+columnFrom+fieldCount);
            }
            doc.GrowRows(sheet,rowFromIndex+cells.size());
            for (std::size_t c = 0; c < targets.size(); ++c) {
                const auto id = targets[c];const auto field=fieldCount==1?0:c;
                pl::Values values;
                if (std::get<pl::Column>(p.object(id).data).values().index() == 0) {
                    std::vector<double> numeric; numeric.reserve(cells.size());
                    for (const auto& line : cells) numeric.push_back(ParseNumericCell(field < line.size() ? line[field] : ""));
                    values = std::move(numeric);
                } else {
                    std::vector<std::string> strings; strings.reserve(cells.size());
                    for (const auto& line : cells) strings.push_back(field < line.size() ? line[field] : "");
                    values = std::move(strings);
                }
                doc.Execute(p.setCells(id, rowFromIndex, std::move(values)));
            }
            const auto result = group.Commit(); if (!result) throw std::runtime_error(result.Error().technicalDetails);
        } catch (...) { (void)group.Cancel(); throw; }
    }
    void WorkspacePanel::HeaderMenu(pl::Id sheet)
    {
        auto& doc = *state->document; auto& p = *doc.project;
        const auto snapshot = p.objects().at(sheet); const auto& s = std::get<pl::Worksheet>(snapshot->data);
        for (const auto* header : pl::headerNames) {
            bool visible = std::find(s.hiddenHeaders.begin(), s.hiddenHeaders.end(), header) == s.hiddenHeaders.end();
            if (ImGui::MenuItem(header, nullptr, visible)) Attempt([&] {
                auto o = p.object(sheet); auto& hidden = std::get<pl::Worksheet>(o.data).hiddenHeaders;
                std::erase(hidden, header); if (visible) hidden.push_back(header);
                doc.Execute(p.change("Header rows", {std::move(o)}));
            });
        }
        for (const auto& row : s.parameters) {
            ImGui::PushID(std::to_string(row.id).c_str());
            if (ImGui::MenuItem(row.name.c_str(), nullptr, row.visible)) Attempt([&] {
                auto o = p.object(sheet); for (auto& r : std::get<pl::Worksheet>(o.data).parameters) if (r.id == row.id) r.visible = !r.visible;
                doc.Execute(p.change("Parameter visibility", {std::move(o)}));
            });
            ImGui::SameLine();
            if (ImGui::SmallButton("Remove")) Attempt([&] {
                auto o = p.object(sheet); auto& parameters = std::get<pl::Worksheet>(o.data).parameters;
                std::erase_if(parameters, [&](const auto& r) { return r.id == row.id; });
                std::vector<pl::Object> updates;
                for (auto column : p.children(sheet)) if (std::get<pl::Column>(p.object(column).data).parameters.contains(row.id)) {
                    auto update = p.object(column); std::get<pl::Column>(update.data).parameters.erase(row.id); updates.push_back(std::move(update));
                }
                updates.push_back(std::move(o)); doc.Execute(p.change("Remove parameter", std::move(updates)));
            });
            ImGui::PopID();
        }
        sst::ui::widgets::Text("Parameter name", &parameterName);
        if (ImGui::Button("Add parameter")) Attempt([&] {
            if (parameterName.empty()) throw std::invalid_argument("Enter a parameter name");
            auto o = p.object(sheet); auto& parameters = std::get<pl::Worksheet>(o.data).parameters;
            if (std::any_of(parameters.begin(), parameters.end(), [&](const auto& r) { return r.name == parameterName; })) throw std::invalid_argument("Parameter name already exists");
            parameters.push_back({p.reserveId(), parameterName, true});
            doc.Execute(p.change("Add parameter", {std::move(o)})); parameterName.clear();
        });
    }
    void WorkspacePanel::ChangeDecimals(pl::Id sheet,int delta) {
        auto& doc=*state->document;auto& p=*doc.project;auto group=doc.undo->ScopedGroup("Decimal places");
        try {
            for(auto id:sheetViews[sheet].columns) {
                const auto& column=std::get<pl::Column>(p.object(id).data);if(column.values().index()!=0)continue;
                const auto format=column.display;int digits=static_cast<int>(format.digits);
                auto mode=format.mode==pl::DisplayMode::Scientific || format.mode==pl::DisplayMode::Engineering?format.mode:pl::DisplayMode::Decimal;
                if(format.mode==pl::DisplayMode::General || format.mode==pl::DisplayMode::Significant) {
                    const auto& values=std::get<std::vector<double>>(column.values());std::size_t row=0;
                    if(p.selection().worksheet==sheet && !p.selection().rows.empty()){const auto& rows=std::get<pl::Worksheet>(p.object(sheet).data).rows;row=std::find(rows.begin(),rows.end(),p.selection().rows.front())-rows.begin();}
                    const auto text=row<values.size()?pl::formatValue(values[row],format):std::string{};const auto point=text.find('.'),exponent=text.find_first_of("eE");
                    int power=0;if(exponent!=std::string::npos) {const auto start=exponent+1+(text[exponent+1]=='+');std::from_chars(text.data()+start,text.data()+text.size(),power);}
                    digits=point==std::string::npos?0:static_cast<int>((exponent==std::string::npos?text.size():exponent)-point-1);digits=std::max(0,digits-power);
                }
                pl::ColumnSettings settings;settings.column=id;settings.display=pl::DisplayFormat{mode,static_cast<unsigned>(std::clamp(digits+delta,0,15))};doc.WorksheetCommand(settings);
            }
            const auto result=group.Commit();if(!result)throw std::runtime_error(result.Error().technicalDetails);
        } catch(...) {(void)group.Cancel();throw;}
    }
    void WorkspacePanel::SetSelectedRole(pl::Role role) {
        state->document->WorksheetCommand(pl::SetColumnRoles{state->document->project->selectedColumns(),role});
    }
    void WorkspacePanel::ColumnDragSource(pl::Id column) {
        if(ImGui::BeginDragDropSource()) {
            auto& p=*state->document->project;
            const auto& selected=p.selectedColumns();
            if(column && std::find(selected.begin(),selected.end(),column)==selected.end())SelectColumn(p.object(column).parent,column,false,false);
            std::vector<pl::Id> payload{p.id()};payload.insert(payload.end(),p.selectedColumns().begin(),p.selectedColumns().end());
            ImGui::SetDragDropPayload("SST_PLOT_COLUMNS",payload.data(),payload.size()*sizeof(pl::Id),ImGuiCond_Once);
            ImGui::Text("Plot %zu selected columns / drop on layer, New layer or New graph",p.selectedColumns().size());
            ImGui::EndDragDropSource();
        }
    }
    // OWN1211_67: one undo step for the whole action. Selected columns (any sheet), or every visible column of the sheet when none is selected.
    void WorkspacePanel::FitColumnWidths(pl::Id sheet,std::vector<pl::Id> columns) {
        auto& doc=*state->document;auto& p=*doc.project;
        if(columns.empty())for(auto id:p.children(sheet))if(!std::get<pl::Column>(p.object(id).data).hidden)columns.push_back(id);
        if(columns.empty())throw std::invalid_argument("Select a column first.");
        const float zoom=sheetViews[sheet].zoom;
        const auto measure=[](const std::string& text){return static_cast<double>(ImGui::CalcTextSize(text.c_str()).x);};
        const double padding=2.0*ImGui::GetStyle().CellPadding.x;
        pl::ColumnWidths edit;
        for(auto id:columns) {
            if(!std::holds_alternative<pl::Column>(p.object(id).data))continue;
            const double px=std::max(4.0*ImGui::GetFontSize(),pl::fitColumnWidth(p,id,measure,padding));
            edit.columns.push_back(id);edit.widthsPx.push_back(px/zoom); // stored unzoomed; the table multiplies by its zoom
        }
        if(!edit.columns.empty())doc.WorksheetCommand(edit);
    }
    void WorkspacePanel::AcceptColumnDrop(const ImGuiPayload& payload,pl::ColumnDropTarget target,pl::Id graph,pl::Id layer) {
        if(payload.DataSize<static_cast<int>(2*sizeof(pl::Id)) || payload.DataSize%sizeof(pl::Id))throw std::invalid_argument("Invalid column drag payload");
        const auto* ids=static_cast<const pl::Id*>(payload.Data);
        pl::ColumnDrop request{ids[0],{ids+1,ids+payload.DataSize/sizeof(pl::Id)},target,graph,layer};
        auto& doc=*state->document;const auto pairing=pl::resolveColumnDrop(*doc.project,request);
        if(!pairing.valid()) {
            const auto fatal=std::find_if(pairing.issues.begin(),pairing.issues.end(),[](const auto& issue){return issue.candidates.empty();});
            if(fatal!=pairing.issues.end())throw std::invalid_argument(fatal->message);
            pendingColumnPlot=PendingColumnPlot{doc.project->object(request.columns.front()).parent,graph,layer,request.columns,
                plot::SeriesKind::LineScatter,{},pairing.issues,request};
            return;
        }
        // OWN1211_66: the drop and its axis fix are one undo step. Data outside manual axes: autofit layers drop the manual ranges here,
        // manual layers get the non-modal Rescale notice.
        auto& p=*doc.project;auto group=doc.undo->ScopedGroup("Drop selected columns");
        try {
            const auto result=doc.DropColumns(request);
            if(request.target==pl::ColumnDropTarget::ExistingLayer) {
                rescaleNoticeLayer=0;
                const auto spec=std::get<pl::Layer>(p.object(request.layer).data).spec;
                const auto outside=[&](pl::Id column,const std::optional<std::array<double,2>>& range) {
                    if(!column || !range || !std::holds_alternative<pl::Column>(p.object(column).data))return false;
                    const auto& values=std::get<pl::Column>(p.object(column).data).values();
                    if(!std::holds_alternative<std::vector<double>>(values))return false;
                    for(double value:std::get<std::vector<double>>(values))if(std::isfinite(value) && (value<(*range)[0] || value>(*range)[1]))return true;
                    return false;
                };
                bool beyond=false;
                for(const auto& series:pairing.series)beyond|=outside(series.x,spec.x.range) || outside(series.y,spec.y.range);
                if(beyond && spec.autoFit!=plot::AutoFit::Manual) {
                    auto object=p.object(request.layer);auto& target=std::get<pl::Layer>(object.data);target.spec.x.range.reset();target.spec.y.range.reset();
                    doc.Execute(p.change("Rescale",{std::move(object)}));
                } else if(beyond)rescaleNoticeLayer=request.layer;
            }
            const auto committed=group.Commit();if(!committed)throw std::runtime_error(committed.Error().technicalDetails);
            state->Show(result);
        } catch(...) {(void)group.Cancel();throw;}
    }
    void WorkspacePanel::ColumnDropButton(const char* label,pl::ColumnDropTarget target,pl::Id graph) {
        ImGui::SmallButton(label);
        if(ImGui::IsItemHovered())ImGui::SetTooltip("Drop the shared column selection here. One drop = one Undo.");
        if(ImGui::BeginDragDropTarget()) {
            if(const auto* payload=ImGui::AcceptDragDropPayload("SST_PLOT_COLUMNS"))Attempt([&]{AcceptColumnDrop(*payload,target,graph);});
            ImGui::EndDragDropTarget();
        }
    }
    void WorkspacePanel::ColumnSelectionControls(pl::Id sheet) {
        auto& p=*state->document->project;std::set<pl::Id> sheets;
        for(auto id:p.selectedColumns())sheets.insert(p.object(id).parent);
        const auto next=[&](float width){ImGui::SameLine();if(ImGui::GetContentRegionAvail().x<width)ImGui::NewLine();};
        ImGui::Text("Selection: %zu columns / %zu sheets",p.selectedColumns().size(),sheets.size());next(125);
        if(ImGui::SmallButton("Add sheet columns"))Attempt([&]{
            auto columns=p.children(sheet);std::erase_if(columns,[&](auto id){return std::get<pl::Column>(p.object(id).data).hidden;});p.selectColumns(std::move(columns),true);
        });
        if(ImGui::IsItemHovered())ImGui::SetTooltip("Add every visible column in this sheet. Ctrl+click toggles individual columns across books; Shift extends a range.");
        next(110);ImGui::BeginDisabled(p.selectedColumns().empty());
        ImGui::SmallButton("Drag selection");ColumnDragSource();
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Drag all selected columns across books and sheets onto a graph layer or a Drop target.");
        next(130);ColumnDropButton("Drop: New graph",pl::ColumnDropTarget::NewGraph);
        next(110);
        if(ImGui::SmallButton("Clear selection"))p.selectColumns({});
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Clear the project column selection. Sheet focus stays unchanged.");
        next(150);ImGui::TextUnformatted("Set As");ImGui::SameLine();ImGui::SetNextItemWidth(95);
        if(ImGui::BeginCombo("##selection-role","Choose...")) {
            for(auto role:{pl::Role::None,pl::Role::X,pl::Role::Y,pl::Role::Z,pl::Role::YError,pl::Role::XError,pl::Role::Label,pl::Role::Disregard})
                if(ImGui::Selectable(role==pl::Role::None?"None":pl::roleTag(role).c_str()))Attempt([&]{SetSelectedRole(role);});
            ImGui::EndCombo();
        }
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Set the role of all selected columns in one Undo step. Select columns first.");
        ImGui::EndDisabled();
    }
    // OWN1211_62: Origin's floating mini toolbar after a multi-column selection. It stays faded and lets clicks through
    // (NoInputs) until the mouse is over it, so it never steals a click from the cells it floats over.
    void WorkspacePanel::ColumnToolbar(pl::Id sheet)
    {
        using A=sst::ui::worksheet::ColumnAction;
        auto& v=sheetViews[sheet];
        if(v.row || v.columns.size()<2 || v.outlines.empty() || fillDragging || ImGui::GetDragDropPayload() || ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {v.toolbar={};return;}
        const auto& block=v.outlines.front();
        const bool hovered=v.toolbar.z>v.toolbar.x && ImGui::IsMouseHoveringRect({v.toolbar.x,v.toolbar.y},{v.toolbar.z,v.toolbar.w},false);
        ImGui::SetNextWindowPos({block.x+(block.z-block.x)*.45f,block.y+ImGui::GetFrameHeight()});
        ImGui::SetNextWindowViewport(ImGui::GetWindowViewport()->ID);
        ImGui::SetNextWindowBgAlpha(.9f);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha,hovered?1.f:.45f);
        const auto flags=ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_AlwaysAutoResize|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoFocusOnAppearing
            |ImGuiWindowFlags_NoNav|ImGuiWindowFlags_NoDocking|(hovered?ImGuiWindowFlags_None:ImGuiWindowFlags_NoInputs);
        if(ImGui::Begin(("##column-toolbar-"+std::to_string(sheet)).c_str(),nullptr,flags)) {
            if(!ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId))ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
            const auto tool=[&](const char* icon,const char* tooltip,auto action){
                if(ImGui::Button(icon))Attempt(action);
                if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",tooltip);
                ImGui::SameLine();
            };
            // Origin: Hide, Column width, Find, Plot, Copy, Delete, Move, Freeze. Column width and Freeze have no PlotLab action yet.
            tool(ICON_FA_EYE_SLASH "##hide","Hide the selected columns",[&]{ColumnAction(sheet,{A::Hide});});
            tool(ICON_FA_MAGNIFYING_GLASS "##find","Find and replace in the selected columns",[&]{operationsSheet=sheet;operationColumns=v.columns;dataAction=3;});
            tool(ICON_FA_CHART_LINE "##plot","Plot the selected columns (Line + Symbol)",[&]{PlotSelection(sheet,plot::SeriesKind::LineScatter);});
            tool(ICON_FA_COPY "##copy","Copy the selected columns",[&]{ColumnAction(sheet,{A::Copy});});
            tool(ICON_FA_TRASH "##delete","Delete the selected columns",[&]{ColumnAction(sheet,{A::Delete});});
            if(ImGui::Button(ICON_FA_ARROWS_LEFT_RIGHT "##move"))ImGui::OpenPopup("Move columns");
            if(ImGui::IsItemHovered())ImGui::SetTooltip("Move the selected columns");
            if(ImGui::BeginPopup("Move columns")) {
                const std::pair<const char*,A> moves[]={{"Move Left",A::Left},{"Move Right",A::Right},{"Move to First",A::First},{"Move to Last",A::Last}};
                for(const auto& move:moves)if(ImGui::MenuItem(move.first))Attempt([&]{ColumnAction(sheet,{move.second});});
                ImGui::EndPopup();
            }
            const auto at=ImGui::GetWindowPos(),size=ImGui::GetWindowSize();v.toolbar={at.x,at.y,at.x+size.x,at.y+size.y};
        }
        ImGui::End();
        ImGui::PopStyleVar();
    }
    void WorkspacePanel::ApplyColumnSettings(const std::vector<pl::Id>& columns, pl::ColumnSettings settings)
    {
        auto& doc=*state->document;
        auto group=doc.undo->ScopedGroup("Column settings");
        try {
            for(auto id:columns){settings.column=id;doc.WorksheetCommand(settings);}
            const auto result=group.Commit();if(!result)throw std::runtime_error(result.Error().technicalDetails);
        } catch(...) {(void)group.Cancel();throw;}
    }
    void WorkspacePanel::ColumnAction(pl::Id sheet, sst::ui::worksheet::ColumnMenuResult choice)
    {
        using A=sst::ui::worksheet::ColumnAction;
        const auto action=choice.action;if(action==A::None)return;
        auto& doc=*state->document;auto& p=*doc.project;auto& view=sheetViews[sheet];
        state->selected=sheet;
        if(action>=A::X && action<=A::Disregard) {
            const pl::Role roles[]={pl::Role::X,pl::Role::Y,pl::Role::Z,pl::Role::YError,pl::Role::XError,pl::Role::Label,pl::Role::Disregard};
            SetSelectedRole(roles[static_cast<int>(action)-static_cast<int>(A::X)]);return;
        }
        std::vector<pl::Id> selected;
        for(auto id:p.children(sheet))if(view.columns.contains(id))selected.push_back(id);
        if(selected.empty() && action!=A::Unhide)throw std::invalid_argument("Select columns first.");
        if(action==A::Plot){PlotSelection(sheet,choice.kind);return;}
        if(action==A::MultiPanel) {
            auto group=doc.undo->ScopedGroup("Multi-Panel plot");
            try {
                const auto graph=doc.PlotColumns(sheet,selected,plot::SeriesKind::LineScatter);
                const auto first=p.children(graph).front();const auto plots=p.children(first);
                for(std::size_t i=1;i<plots.size();++i) {
                    auto layer=std::get<pl::Layer>(p.object(first).data);layer.active=false;layer.view={};
                    const auto& series=std::get<pl::Plot>(p.object(plots[i]).data);layer.spec.y.label=p.object(series.y).name;layer.spec.y.unit=std::get<pl::Column>(p.object(series.y).data).units;
                    doc.Execute(pl::createLayer(p,graph,"Panel "+std::to_string(i+1),std::move(layer)));
                    plot::PlotEdit transfer;transfer.kind=plot::PlotEditKind::Transfer;transfer.series={std::to_string(plots[i])};transfer.targetLayer=p.children(graph).back();doc.Execute(pl::editPlot(p,first,transfer));
                }
                doc.Execute(pl::arrangeLayers(p,graph,1,true,false));
                const auto result=group.Commit();if(!result)throw std::runtime_error(result.Error().technicalDetails);state->Show(graph);
            } catch(...) {(void)group.Cancel();throw;}
            return;
        }
        if(action==A::Spatial) {
            if(!state->workflowPanel)state->workflowPanel=CreateRef<PlotWorkflowPanel>(*state);
            state->workflowPanel->OpenMap(sheet,plot::Is3D(choice.kind)?choice.kind:plot::SeriesKind::Heatmap,selected);return;
        }
        if(action==A::Templates){RunAction("templates");return;}
        if(action==A::Cut || action==A::Copy) {
            if(view.row && (p.selection().worksheet!=sheet || p.selection().rows.empty()))throw std::invalid_argument("Select cells in this worksheet first.");
            CopySelection(sheet);if(action==A::Cut)doc.ClearCells(sheet,selected,view.row?p.selection().rows:std::vector<pl::Id>{});return;
        }
        if(action==A::Paste){PasteSelection(sheet,ImGui::GetClipboardText());return;}
        if(action==A::PasteSpecial){BeginPasteSpecial();return;}
        if(action==A::Clear){doc.ClearCells(sheet,selected);return;}
        if(action==A::Delete){remove=selected.front();removeColumns=selected;return;}
        if(action==A::CopyTo){copySource=sheet;copyColumns=selected;copyDestination=0;return;}
        if(action==A::Categorical || action==A::Hide || action==A::Unhide) {
            pl::ColumnSettings settings;
            if(action==A::Categorical)settings.display=pl::DisplayFormat{pl::DisplayMode::Categorical,6};
            else settings.hidden=action==A::Hide;
            if(action==A::Unhide)selected=p.children(sheet);
            ApplyColumnSettings(selected,settings);return;
        }
        if(action==A::Values || action==A::Properties || action==A::Format) {
            EditColumn(view.column);metadataColumns=selected;valuesDialog=action==A::Values;formatOnly=action==A::Format;return;
        }
        if(action==A::Insert || (action>=A::Left && action<=A::Last) || (action>=A::Rows && action<=A::Alphabet)) {
            pl::ColumnBatch request;request.worksheet=sheet;request.columns=selected;request.seed=std::random_device{}();
            if(action==A::Insert)request.action=pl::ColumnBatchAction::Insert;
            else if(action>=A::Left && action<=A::Last)request.action=static_cast<pl::ColumnBatchAction>(static_cast<int>(pl::ColumnBatchAction::Left)+static_cast<int>(action)-static_cast<int>(A::Left));
            else request.action=static_cast<pl::ColumnBatchAction>(static_cast<int>(pl::ColumnBatchAction::Rows)+static_cast<int>(action)-static_cast<int>(A::Rows));
            doc.WorksheetCommand(std::move(request));return;
        }
        operationsSheet=sheet;operationColumns=view.columns;confirmBreak=false;nestedKeys.clear();operationMode=0;
        const auto columns=p.children(sheet);const auto focus=std::find(columns.begin(),columns.end(),view.column);
        dataColumn=focus==columns.end()?0:static_cast<int>(focus-columns.begin());
        const auto x=p.pairedX(view.column);const auto xi=std::find(columns.begin(),columns.end(),x);dataSecondColumn=xi==columns.end()?0:static_cast<int>(xi-columns.begin());
        if(action>=A::SortColumnAscending && action<=A::SortSheetCustom) {
            dataAction=0;columnOnly=action<=A::SortColumnCustom;
            descending=action==A::SortColumnDescending || action==A::SortSheetDescending;
        } else if(action==A::Normalize)dataAction=11;
        else if(action==A::Frequency){dataAction=14;operationName="Frequency";}
        else if(action==A::Statistics){dataAction=13;operationName="Statistics";}
    }
    void WorkspacePanel::ColumnMenu(pl::Id sheet)
    {
        const auto columns=state->document->project->children(sheet);const auto& selected=sheetViews[sheet].columns;
        bool left=false,right=false,unselected=false;
        for(auto id:columns){if(selected.contains(id))left|=unselected;else unselected=true;}
        unselected=false;for(auto it=columns.rbegin();it!=columns.rend();++it){if(selected.contains(*it))right|=unselected;else unselected=true;}
        const auto choice=sst::ui::worksheet::ColumnMenu({true,true,true,left,right,true});
        if(choice.action!=sst::ui::worksheet::ColumnAction::None)Attempt([&]{ColumnAction(sheet,choice);});
        if(ImGui::BeginMenu("Header rows")){HeaderMenu(sheet);ImGui::EndMenu();}
        LinkMenu(sheet);
    }
    // Linked sets: a sort by a member permutes every set holding it (overlap allowed, latest action wins).
    void WorkspacePanel::LinkMenu(pl::Id sheet)
    {
        auto& doc=*state->document;auto& p=*doc.project;
        const auto columns=p.children(sheet);const auto& selected=sheetViews[sheet].columns;
        std::vector<pl::Id> ordered;for(auto id:columns) if(selected.contains(id)) ordered.push_back(id);
        const auto& sets=std::get<pl::Worksheet>(p.object(sheet).data).linkSets;
        const auto linkRequest=[&](pl::LinkSetAction action) {pl::LinkSetRequest r;r.action=action;r.worksheet=sheet;return r;};
        if(!ImGui::BeginMenu("Link sets")) return;
        if(ImGui::MenuItem("Link Selected Columns",nullptr,false,ordered.size()>=2)) Attempt([&]{auto r=linkRequest(pl::LinkSetAction::Create);r.columns=ordered;doc.WorksheetCommand(std::move(r));});
        const bool oneLinkedSelection=std::none_of(ordered.begin(),ordered.end(),[&](pl::Id id){return !LinkSetsContaining(p,sheet,id).empty();});
        if(ImGui::MenuItem("Sort Selected Together by Left Key",nullptr,false,ordered.size()>=2 && oneLinkedSelection))
            Attempt([&]{auto r=linkRequest(pl::LinkSetAction::SortSelected);r.columns=ordered;r.confirmBreakRows=true;doc.WorksheetCommand(std::move(r));});
        if(contextColumn && p.objects().contains(contextColumn) && p.object(contextColumn).parent==sheet) {
            const auto owning=LinkSetsContaining(p,sheet,contextColumn);
            ImGui::Separator();
            if(!owning.empty()) {
                std::string scope;for(const auto* set:owning) scope+=(scope.empty()?"":", ")+set->name;
                if(ImGui::MenuItem("Sort Link Set Ascending")) Attempt([&]{auto r=linkRequest(pl::LinkSetAction::Sort);r.key=contextColumn;doc.WorksheetCommand(std::move(r));});
                if(ImGui::MenuItem("Sort Link Set Descending")) Attempt([&]{auto r=linkRequest(pl::LinkSetAction::Sort);r.key=contextColumn;r.descending=true;doc.WorksheetCommand(std::move(r));});
                if(ImGui::IsItemHovered()) ImGui::SetTooltip("Permutes every set holding this column: %s",scope.c_str());
                for(const auto* set:owning) {
                    ImGui::PushID(static_cast<int>(set->id));
                    if(ImGui::MenuItem(("Unlink From \"" + set->name + "\"").c_str())) Attempt([&]{auto r=linkRequest(pl::LinkSetAction::Unlink);r.set=set->id;r.columns={contextColumn};doc.WorksheetCommand(std::move(r));});
                    if(ImGui::MenuItem(("Delete Link Set \"" + set->name + "\"").c_str())) Attempt([&]{auto r=linkRequest(pl::LinkSetAction::Delete);r.set=set->id;doc.WorksheetCommand(std::move(r));});
                    ImGui::PopID();
                }
            }
        }
        for(const auto& set:sets) {
            std::vector<pl::Id> inSet;for(auto id:ordered) if(std::find(set.members.begin(),set.members.end(),id)!=set.members.end()) inSet.push_back(id);
            if(inSet.empty()) continue;
            ImGui::PushID(static_cast<int>(set.id));
            if(ImGui::MenuItem(("Unlink Selected From \"" + set.name + "\"").c_str())) Attempt([&]{auto r=linkRequest(pl::LinkSetAction::Unlink);r.set=set.id;r.columns=inSet;doc.WorksheetCommand(std::move(r));});
            ImGui::PopID();
        }
        ImGui::EndMenu();
    }
    void WorkspacePanel::PlotSelection(pl::Id sheet, plot::SeriesKind kind)
    {
        const auto& selected = sheetViews[sheet].columns;
        PlotResolved(sheet,{selected.begin(),selected.end()},kind);
    }
    pl::Id WorkspacePanel::PlotResolved(pl::Id sheet,const std::vector<pl::Id>& columns,plot::SeriesKind kind,
                                      pl::Id graph,pl::Id layer,const std::vector<plot::ColumnMapping>& mappings) {
        auto& doc=*state->document;
        const auto pairing=pl::resolvePlotColumns(*doc.project,sheet,columns,kind,mappings);
        if(!pairing.valid()) {
            if(std::any_of(pairing.issues.begin(),pairing.issues.end(),[](const auto& issue){return issue.candidates.empty();}))
                throw std::invalid_argument(pairing.issues.front().message);
            pendingColumnPlot=PendingColumnPlot{sheet,graph,layer,columns,kind,mappings,pairing.issues};
            return graph;
        }
        if(layer) {
            plot::PlotEdit edit;edit.kind=plot::PlotEditKind::AddColumns;edit.worksheet=sheet;
            edit.columns=columns;edit.columnMappings=mappings;doc.EditPlot(layer,edit);
        } else graph=doc.PlotColumns(sheet,columns,kind,graph,0,0,mappings);
        state->Show(graph);return graph;
    }
    void WorkspacePanel::ColumnMappingControls() {
        namespace widgets=sst::ui::widgets;
        if(!pendingColumnPlot)return;
        auto& pending=*pendingColumnPlot;auto& p=*state->document->project;
        if(!p.objects().contains(pending.sheet) || std::any_of(pending.columns.begin(),pending.columns.end(),[&](auto id){return !p.objects().contains(id);})) {
            pendingColumnPlot.reset();state->status="Column mapping source changed; select columns again.";return;
        }
        ImGui::PushID("Column mapping");ImGui::SeparatorText("Column mapping");
        for(const auto& issue:pending.issues) {
            auto found=std::find_if(pending.mappings.begin(),pending.mappings.end(),[&](const auto& m){return m.y==issue.y;});
            if(found==pending.mappings.end()){pending.mappings.push_back({issue.y});found=std::prev(pending.mappings.end());}
            auto& choice=issue.role==pl::Role::YError?found->yError:issue.role==pl::Role::XError?found->xError:issue.role==pl::Role::Label?found->label:found->z;
            ImGui::PushID(std::to_string(issue.y).c_str());ImGui::PushID(static_cast<int>(issue.role));
            const auto caption=p.object(issue.y).name+" / "+pl::roleTag(issue.role);
            const auto preview=choice?(choice.value()?(p.objects().contains(*choice)?p.object(*choice).name:"Missing column"):"None"):"Choose column";
            if(widgets::BeginCombo(caption.c_str(),preview.c_str())) {
                if(ImGui::Selectable("None",choice==0))choice=0;
                for(auto id:issue.candidates)if(p.objects().contains(id) && ImGui::Selectable((p.object(id).name+"##"+std::to_string(id)).c_str(),choice==id))choice=id;
                widgets::EndCombo();
            }
            if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",issue.message.c_str());
            ImGui::PopID();ImGui::PopID();
        }
        if(pending.drop)pending.drop->mappings=pending.mappings;
        const auto pairing=pending.drop?pl::resolveColumnDrop(p,*pending.drop):pl::resolvePlotColumns(p,pending.sheet,pending.columns,pending.kind,pending.mappings);
        ImGui::BeginDisabled(!pairing.valid());
        if(ImGui::Button("Apply mapping"))Attempt([&] {
            const auto request=pending;
            const auto graph=request.drop?state->document->DropColumns(*request.drop):PlotResolved(request.sheet,request.columns,request.kind,request.graph,request.layer,request.mappings);
            state->Show(graph);
            if(graphDialog)targetGraph=graph;
            pendingColumnPlot.reset();
        });
        if(!pairing.valid() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("%s",pairing.issues.front().message.c_str());
        ImGui::EndDisabled();ImGui::SameLine();
        if(ImGui::Button("Cancel mapping"))pendingColumnPlot.reset();
        ImGui::Separator();ImGui::PopID();
    }
    void WorkspacePanel::NewWorkbook(pl::Id folder)
    {
        auto& doc = *state->document; auto& p = *doc.project;
        const auto before = p.children(folder);
        pl::Table table; table.names = {"A", "B"}; table.columns.resize(2);
        table.columns[0].role = pl::Role::X; table.columns[1].role = pl::Role::Y;
        for (auto& column : table.columns) column.values() = std::vector<double>(30, std::numeric_limits<double>::quiet_NaN());
        auto group = doc.undo->ScopedGroup("New workbook");
        try {
            doc.Execute(pl::importTable(p, folder, doc.NextName(1, "Book"), table));
            for (auto book : p.children(folder)) if (std::find(before.begin(), before.end(), book) == before.end()) {
                const auto sheet = p.children(book).front(); doc.Rename(sheet, "Sheet1"); state->Show(sheet);
            }
            const auto result = group.Commit(); if (!result) throw std::runtime_error(result.Error().technicalDetails);
        } catch (...) { (void)group.Cancel(); throw; }
    }
    void WorkspacePanel::NewWorksheet(pl::Id book)
    {
        auto& doc = *state->document; auto& p = *doc.project;
        const auto sheet = p.reserveId(); pl::Worksheet data;
        for (int r = 0; r < 30; ++r) data.rows.push_back(p.reserveId());
        pl::Column x, y; x.role = pl::Role::X; y.role = pl::Role::Y;
        x.values() = y.values() = std::vector<double>(30, std::numeric_limits<double>::quiet_NaN());
        doc.Execute(p.change("New worksheet", {{sheet, book, doc.NextName(2, "Sheet", book), 0, std::move(data)},
            {p.reserveId(), sheet, "A", 0, std::move(x), 0}, {p.reserveId(), sheet, "B", 0, std::move(y), 1}}));
        activeSheets[book] = sheet; state->Show(sheet);
    }
    void WorkspacePanel::BeginGraphDialog(pl::Id graph, pl::Id sheet)
    {
        auto& p = *state->document->project;
        targetGraph = graph; sheetChoice = sheet; xChoice = errorChoice = 0;
        availableColumns.clear(); plottedSeries.clear(); graphDialog = true;
        if (graph) {
            const auto layers = p.children(graph);
            if (!layers.empty()) {
                const auto plots = p.children(pl::activeLayer(p,graph));
                if (!plots.empty()) {
                    const auto& source = std::get<pl::Plot>(p.object(plots.front()).data);
                    if (!sheetChoice) sheetChoice = source.worksheet;
                    if (sheetChoice == source.worksheet) { xChoice = source.x; errorChoice = source.yError; }
                }
            }
        }
        if (!sheetChoice) for (const auto& [id, o] : p.objects()) if (std::holds_alternative<pl::Worksheet>(o->data) && pl::windowInSubproject(p,id)) { sheetChoice = id; break; }
        if (sheetViews.contains(sheetChoice)) availableColumns = sheetViews[sheetChoice].columns;
    }
    void WorkspacePanel::AddAvailablePlots()
    {
        std::vector<plot::ColumnMapping> mappings;
        for(auto id:availableColumns){plot::ColumnMapping m{id};if(xChoice)m.x=xChoice;if(errorChoice)m.yError=errorChoice;mappings.push_back(m);}
        targetGraph=PlotResolved(sheetChoice,{availableColumns.begin(),availableColumns.end()},static_cast<plot::SeriesKind>(plotType<3?plotType:plotType+5),targetGraph,0,mappings);
        availableColumns.clear();
    }
    void WorkspacePanel::Worksheet(pl::Id id)
    {
        auto& p = *state->document->project;
        bool open = true;
        ImGui::SetNextWindowPos({ImGui::GetMainViewport()->WorkPos.x + 350, ImGui::GetMainViewport()->WorkPos.y + 10}, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize({std::max(900.0f, ImGui::GetMainViewport()->WorkSize.x - 370), std::max(600.0f, ImGui::GetMainViewport()->WorkSize.y - 60)}, ImGuiCond_FirstUseEver);
        const auto book = p.object(id).parent;
        windows.Render(Title("Workbook: ", p.object(book), p.id()), open, 0, [&] {
            WorksheetContents(id);
            const auto inner=ImGui::GetCurrentWindow()->InnerRect;
            PlotTypeStrip(id,inner.Min,inner.GetSize());ImGui::Dummy({0,0});
        }, false, contentDock, layoutRebuilt, PanelKind::Document);
        if (!open) for (auto sheet : p.children(book)) state->sheets.erase(sheet);
    }
    void WorkspacePanel::WorksheetContents(pl::Id id)
    {
        SyncProject();
        if(pendingColumnPlot && pendingColumnPlot->sheet==id && !pendingColumnPlot->layer && (!pendingColumnPlot->drop || !pendingColumnPlot->graph) && !graphDialog)ColumnMappingControls();
        auto& doc = *state->document; auto& p = *doc.project; auto& v = sheetViews[id];
        if(std::get<pl::Worksheet>(p.object(id).data).analysisOutdated) {
            ImGui::TextUnformatted("Analysis outdated: source data changed. Recalculate before using this result.");
            const bool recalculable=std::get<pl::Worksheet>(p.object(id).data).fit && std::get<pl::Worksheet>(p.object(id).data).fit->mode==pl::FitRecalculate::Manual;
            if(recalculable) {
                const auto& job=doc.Workflow().templateJobs.Status();const bool running=job.stage==SnapshotStage::Running;
                ImGui::SameLine();ImGui::BeginDisabled(running);if(ImGui::Button(running?"Recalculating...###Recalculate fit":"Recalculate fit"))Attempt([&]{(void)doc.Workflow().templateJobs.RecalculateFit(id);});ImGui::EndDisabled();   // job on a snapshot, published by Poll
                if(job.stage==SnapshotStage::Failed && job.files.empty())ImGui::TextWrapped("%s",job.message.c_str());
            }
        }
        doc.activeSheet=id;
        const auto* app=Application::TryGet();
        const auto appAccent=app?app->GetConfig().appearance.accentColor:AppearanceConfig{}.accentColor;
        const ImVec4 selectionAccent{appAccent[0],appAccent[1],appAccent[2],appAccent[3]};
        // OWN1211_62 (OriginPro 2024b dark): body tint = accent at 12 % (19,19,19 -> 24,34,42 with Origin's blue); the selected
        // header is a solid, more saturated and darker accent (58,142,210 -> 18,94,156: S x1.22, V x0.75), white label.
        const auto selectionColor = ImGui::ColorConvertFloat4ToU32({selectionAccent.x,selectionAccent.y,selectionAccent.z,.12f});
        float accentH=0,accentS=0,accentV=0;ImGui::ColorConvertRGBtoHSV(selectionAccent.x,selectionAccent.y,selectionAccent.z,accentH,accentS,accentV);
        ImVec4 headerFill{0,0,0,1};ImGui::ColorConvertHSVtoRGB(accentH,std::min(1.f,accentS*1.22f),accentV*.75f,headerFill.x,headerFill.y,headerFill.z);
        const auto headerFillColor=ImGui::ColorConvertFloat4ToU32(headerFill);
        const auto tinted=[&](ImVec4 base){for(int k=0;k<3;++k)(&base.x)[k]+=((&selectionAccent.x)[k]-(&base.x)[k])*.12f;return base;};
        const float uiScale=ImGui::GetStyle().FontSizeBase*ImGui::GetStyle().FontScaleMain*ImGui::GetMainViewport()->DpiScale/13;
        const float outlineWidth=std::max(2.f,std::round(2*uiScale)),cornerSize=std::max(6.f,std::round(6*uiScale));
        const auto selectable = [](const char* label, bool selected, ImGuiSelectableFlags flags) {
            if (selected) { ImGui::PushStyleColor(ImGuiCol_HeaderHovered, {0,0,0,0}); ImGui::PushStyleColor(ImGuiCol_HeaderActive, {0,0,0,0}); }
            const bool pressed = ImGui::Selectable(label, false, flags);
            if (selected) ImGui::PopStyleColor(2);
            return pressed;
        };
        auto columns = p.children(id);
        std::erase_if(columns,[&](auto key){return std::get<pl::Column>(p.object(key).data).hidden;});
        std::erase_if(v.columns, [&](auto column) { return std::find(columns.begin(), columns.end(), column) == columns.end(); });
        v.columns.clear();for(auto column:p.selectedColumns())if(p.object(column).parent==id)v.columns.insert(column);
        ImGui::PushID(std::to_string(id).c_str());
        ColumnSelectionControls(id);
        v.columns.clear();for(auto column:p.selectedColumns())if(p.object(column).parent==id)v.columns.insert(column);
        const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
        const bool keyboard = focused && !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive();
        if (keyboard && keymapRegistered && ImGui::GetIO().KeyShift && ImGui::IsKeyPressed(ImGuiKey_F10) && Exists(p, v.column, 3)) { contextColumn = v.column; ImGui::OpenPopup("Column menu"); }
        if (focused && !state->activate) state->selected = id;
        if (keyboard && !keymapRegistered) {
            if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D)) Attempt([&]{if(ImGui::GetIO().KeyAlt)BeginInsert(id,false);else AddColumnNow(id);});
            if ((ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Q)) || ImGui::IsKeyPressed(ImGuiKey_F4)) {
                if (Exists(p, v.column, 3)) { EditColumn(v.column); valuesDialog = !ImGui::IsKeyPressed(ImGuiKey_F4); }
            }
            if (ImGui::GetIO().KeyShift && ImGui::IsKeyPressed(ImGuiKey_F10) && Exists(p, v.column, 3)) { contextColumn = v.column; ImGui::OpenPopup("Column menu"); }
            if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_X)) Attempt([&]{ColumnAction(id,{sst::ui::worksheet::ColumnAction::Cut});});
            if (ImGui::IsKeyPressed(ImGuiKey_Delete)) Attempt([&]{doc.ClearCells(id,{v.columns.begin(),v.columns.end()},v.row?p.selection().rows:std::vector<pl::Id>{});});
            if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C)) Attempt([&] { CopySelection(id); });
            if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V)) Attempt([&] { PasteSelection(id, ImGui::GetClipboardText()); });
        }
        const auto button = [&](const char* icon, const char* tooltip, auto action) {
            if (ImGui::Button(icon, {ImGui::GetFrameHeight() + 5, 0})) Attempt(action);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tooltip);
            ImGui::SameLine();
        };
        ImGui::BeginChild("Toolbar", {0, ImGui::GetFrameHeight() + (ImGui::GetContentRegionAvail().x < 700 ? ImGui::GetStyle().ScrollbarSize : 0)}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
        button(ICON_FA_BOOK "##new", "New Book", [&] { NewWorkbook(p.object(p.object(id).parent).parent); });
        button(ICON_FA_CHART_LINE "##graph", "New Graph from selection (Line + Symbol)", [&] { PlotSelection(id, plot::SeriesKind::LineScatter); });
        button(ICON_FA_FILE_IMPORT, "Import CSV / TSV / DAT", [&] { (void)state->document->commands->Execute(CommandID{"plotlab.ui.import"}); });
        button(ICON_FA_FLASK "##analysis", "Fit model / scientific analysis", [&] { RunAction("analysis"); });
        button(ICON_FA_BORDER_ALL "##map", "Heatmap / contour / surface / 3D scatter / 3D line", [&] { RunAction("map"); });
        button(ICON_FA_FILE_EXPORT "##data", "Export worksheet CSV / TSV / DAT", [&] { RunAction("export_data"); });
        button(ICON_FA_TABLE_COLUMNS, "Add New Column (Ctrl+D); Add New Columns... is Ctrl+Alt+D", [&] { AddColumnNow(id); });
        button(ICON_FA_CALCULATOR, "Set Column Values (Ctrl+Q)", [&] { if (!v.column) throw std::invalid_argument("Select a column first"); EditColumn(v.column); valuesDialog = true; });
        button(".0+##decimals", "Increase decimal places (display only)", [&] { ChangeDecimals(id,1); });
        button(".0-##decimals", "Decrease decimal places (display only)", [&] { ChangeDecimals(id,-1); });
        button(ICON_FA_SORT, "Sort / Filter", [&] { operationsSheet = id; dataAction = 0; });
        button(ICON_FA_MASK, "Mask selected cells", [&] { MaskSelection(id, true); });
        button(ICON_FA_CHART_SIMPLE "##statistics", "Statistics", [&] { operationsSheet = id; dataAction = 13; });
        button(ICON_FA_CHART_LINE "##line", "Line", [&] { PlotSelection(id, plot::SeriesKind::Line); });
        button(ICON_FA_BRAILLE, "Scatter", [&] { PlotSelection(id, plot::SeriesKind::Scatter); });
        button(ICON_FA_BEZIER_CURVE, "Line + Symbol", [&] { PlotSelection(id, plot::SeriesKind::LineScatter); });
        button(ICON_FA_CHART_COLUMN, "Column", [&] { PlotSelection(id, plot::SeriesKind::Column); });
        if(ImGui::Button(ICON_FA_CHART_SIMPLE "##gallery"))ImGui::OpenPopup("Plot gallery");
        if(ImGui::IsItemHovered())ImGui::SetTooltip("Bar, histogram, box, area, waterfall and error band");
        if(ImGui::BeginPopup("Plot gallery")){for(int k=9;k<=18;++k)if(ImGui::MenuItem(plot::SeriesNames[k]))Attempt([&]{PlotSelection(id,static_cast<plot::SeriesKind>(k));});ImGui::EndPopup();}ImGui::SameLine();
        if (ImGui::Button(ICON_FA_ELLIPSIS)) ImGui::OpenPopup("Sheet actions");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Worksheet actions and header rows");
        if (ImGui::BeginPopup("Sheet actions")) {
            if (ImGui::MenuItem("Add row")) Attempt([&] { doc.ResizeRows(id); });
            if (ImGui::MenuItem("Delete selected rows")) Attempt([&] {
                const auto rows = std::get<pl::Worksheet>(p.object(id).data).rows;
                const auto selection = p.selection();
                if (selection.worksheet != id || selection.rows.empty()) throw std::invalid_argument("Select rows first");
                auto group = doc.undo->ScopedGroup("Delete rows");
                try {
                    for (std::size_t r = rows.size(); r-- > 0;) if (std::find(selection.rows.begin(), selection.rows.end(), rows[r]) != selection.rows.end()) doc.ResizeRows(id, r);
                    const auto result = group.Commit(); if (!result) throw std::runtime_error(result.Error().technicalDetails);
                } catch (...) { (void)group.Cancel(); throw; }
            });
            if (ImGui::MenuItem("Unhide Columns")) Attempt([&]{ColumnAction(id,{sst::ui::worksheet::ColumnAction::Unhide});});
            if (ImGui::MenuItem("Add text column")) Attempt([&] { doc.AddColumn(id, true); });
            if (ImGui::MenuItem("Recalculate")) Attempt([&]{doc.Recalculate();});
            if (ImGui::MenuItem("Data operations...")) operationsSheet = id;
            if (ImGui::BeginMenu("Header rows")) { HeaderMenu(id); ImGui::EndMenu(); }
            ImGui::EndPopup();
        }
        ImGui::EndChild();
        bool columnMenuRequested = false;
        const auto snapshot = p.objects().at(id); const auto& sheet = std::get<pl::Worksheet>(snapshot->data); const auto& rows = sheet.rows;
        const auto& io = ImGui::GetIO();
        if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && io.KeyCtrl && io.MouseWheel != 0) v.zoom = std::clamp(v.zoom + io.MouseWheel * .1f, .5f, 2.5f);
        ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * v.zoom);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImGui::GetStyleColorVec4(ImGuiCol_TableHeaderBg));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1);
        // shortcut: ImGui tables allow 510 data columns; use horizontal virtualization if real workbooks exceed that.
        const auto count = std::min<std::size_t>(columns.size(), 510);
        if (columns.size() > count) ImGui::TextWrapped("Showing the first 510 columns. Additional columns remain in the project.");
        bool navigate = false;
        if (keyboard && !rows.empty() && !columns.empty()) {
            auto c = std::find(columns.begin(), columns.end(), v.column); auto r = std::find(rows.begin(), rows.end(), v.row);
            int ci = c == columns.end() ? 0 : static_cast<int>(c - columns.begin()); int ri = r == rows.end() ? 0 : static_cast<int>(r - rows.begin());
            int dc = ImGui::IsKeyPressed(ImGuiKey_RightArrow) - ImGui::IsKeyPressed(ImGuiKey_LeftArrow);
            int dr = ImGui::IsKeyPressed(ImGuiKey_DownArrow) - ImGui::IsKeyPressed(ImGuiKey_UpArrow);
            if (dc || dr) {
                if (r == rows.end() && dr > 0) ri = -1;
                ci = std::clamp(ci + dc, 0, static_cast<int>(columns.size() - 1));
                ri = std::clamp(ri + dr, 0, static_cast<int>(rows.size() - 1));
                while (dr && !p.rowVisible(id, ri) && ri + dr >= 0 && ri + dr < static_cast<int>(rows.size())) ri += dr;
                if (p.rowVisible(id, ri)) { SelectCell(id, columns[ci], rows[ri], io.KeyShift); navigate = true; }
            }
        }
        std::vector<pl::Id> fillSource;for(auto key:columns)if(v.columns.contains(key))fillSource.push_back(key);
        const auto& selectedRows=p.selection().rows;
        const auto firstRow=selectedRows.empty()?std::size_t{0}:std::size_t(std::find(rows.begin(),rows.end(),selectedRows.front())-rows.begin());
        const auto lastRow=selectedRows.empty()?firstRow:std::size_t(std::find(rows.begin(),rows.end(),selectedRows.back())-rows.begin());
        const auto firstColumn=fillSource.empty()?columns.end():std::find(columns.begin(),columns.end(),fillSource.front());
        const auto lastColumn=fillSource.empty()?columns.end():std::find(columns.begin(),columns.end(),fillSource.back());
        const auto fillTarget=std::find(columns.begin(),columns.end(),fillColumn);
        const bool horizontalFill=fillDragging && lastColumn!=columns.end() && fillTarget!=columns.end() && fillTarget-lastColumn>static_cast<std::ptrdiff_t>(fillRow>=lastRow?fillRow-lastRow:0);
        if (count && ImGui::BeginTable("data", static_cast<int>(count + 1), ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingFixedFit, {0, std::max(60.0f, ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing())})) {
            ImGui::TableSetupColumn("Row", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Long Name").x + 15);
            // ImGui reads the initial width only while the table initializes, so measure the content only then.
            const bool measure = ImGui::GetCurrentTable()->IsInitializing;
            for (std::size_t c = 0; c < count; ++c) {
                const auto& column = std::get<pl::Column>(p.object(columns[c]).data);
                const float width = column.widthPx > 0 ? static_cast<float>(column.widthPx) * v.zoom : measure ? AutoColumnWidth(p, columns[c], 4 * ImGui::GetFontSize()) : 112 * v.zoom;
                ImGui::TableSetupColumn(p.object(columns[c]).name.c_str(), ImGuiTableColumnFlags_WidthFixed, width);
            }
            // OWN1211_67: a width changed in the model (Fit Column Width, Undo/Redo, reopen) is pushed into the table once; later drags stay with ImGui.
            for (std::size_t c = 0; c < count; ++c) {
                const auto id = columns[c]; const double desired = std::get<pl::Column>(p.object(id).data).widthPx;
                const auto applied = v.appliedWidths.find(id);
                if (applied != v.appliedWidths.end() ? applied->second != desired : desired > 0) {
                    ImGui::TableSetColumnWidth(static_cast<int>(c) + 1, desired > 0 ? static_cast<float>(desired) * v.zoom : 112 * v.zoom);
                    v.appliedWidths[id] = desired;
                }
            }
            int headers = 1;
            for (const auto* h : pl::headerNames) if (std::find(sheet.hiddenHeaders.begin(), sheet.hiddenHeaders.end(), h) == sheet.hiddenHeaders.end()) ++headers;
            for (const auto& row : sheet.parameters) if (row.visible) ++headers;
            auto metadataFields=pl::tagNames(p,id);
            for(auto column:columns)for(const auto& field:p.object(column).tags)if(std::find(metadataFields.begin(),metadataFields.end(),field.name)==metadataFields.end())metadataFields.push_back(field.name);
            headers+=static_cast<int>(metadataFields.size());
            ImGui::TableSetupScrollFreeze(1, headers);
            // OWN1211_67: double-click on a header divider fits that column (Origin / Excel). Columns[0] is the Row column.
            if (const auto* table = ImGui::GetCurrentTable(); ImGui::IsMouseDoubleClicked(0)) {
                const auto mouse = ImGui::GetMousePos();
                if (mouse.y >= table->OuterRect.Min.y && mouse.y < table->OuterRect.Min.y + ImGui::GetFrameHeight())
                    for (std::size_t c = 0; c < count; ++c) if (std::abs(mouse.x - table->Columns[c + 1].MaxX) <= 4) Attempt([&] { FitColumnWidths(id, {columns[c]}); });
            }
            ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted("Row");
            if (ImGui::BeginPopupContextItem("Header rows")) { HeaderMenu(id); ImGui::EndPopup(); }
            for (std::size_t c = 0; c < count; ++c) {
                if (!ImGui::TableSetColumnIndex(static_cast<int>(c + 1))) continue;
                const auto column = columns[c]; const auto& o = p.object(column); const auto& col = std::get<pl::Column>(o.data);
                ImGui::PushID(std::to_string(column).c_str());
                auto letter=std::string{};for(auto n=c+1;n;n=(n-1)/26)letter.insert(letter.begin(),char('A'+(n-1)%26));
                const auto label = letter + "(" + pl::roleTag(col.role) + ")";
                const bool columnSelected=v.columns.contains(column),headerSelected=columnSelected && !v.row;
                if (columnSelected) ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, headerSelected?headerFillColor:selectionColor);
                if (headerSelected) ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32_WHITE);
                const auto labelPos=ImGui::GetCursorScreenPos();
                const bool headerPressed=selectable(label.c_str(), columnSelected, ImGuiSelectableFlags_AllowDoubleClick);
                if(const auto sets=LinkSetsContaining(p,id,column);!sets.empty()) {
                    // Band colour = first set holding the column; overlapping sets are listed in the N-panel Range line.
                    const auto min=ImGui::GetItemRectMin(),max=ImGui::GetItemRectMax();
                    ImGui::GetWindowDrawList()->AddRectFilled(min,{max.x,min.y+4},static_cast<ImU32>(sets.front()->color));
                }
                if (headerSelected) {
                    // ponytail: bold = 1 px overdraw of the regular font; a real bold face when Core loads one.
                    if (column == v.column) ImGui::GetWindowDrawList()->AddText({labelPos.x + 1, labelPos.y}, IM_COL32_WHITE, label.c_str());
                    ImGui::PopStyleColor();
                }
                if (headerPressed) SelectColumn(id, column, io.KeyShift, io.KeyCtrl);
                ColumnDragSource(column);
                if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) { EditColumn(column); valuesDialog = false; }
                if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                    if (io.KeyShift || !v.columns.contains(column) || v.row) SelectColumn(id, column, io.KeyShift, false);
                    v.column = column;
                    contextColumn = column;
                }
                const bool context = ImGui::IsItemClicked(ImGuiMouseButton_Right);
                ImGui::PopID();
                if (context) columnMenuRequested = true;
            }
            const float headerBottom=GImGui->CurrentTable->RowPosY2;bool cornerRow=true;
            // OWN1210_53: drag-to-graph strip at the selected column's right edge, inside the border (the resize divider stays free).
            // Origin shows it on the label rows (Long Name..Sparklines) and the selection; the column-name row only resizes.
            const auto plotEdgeItem=[&](const ImRect& edge) {
                auto& g=*GImGui;const auto saved=g.LastItemData;
                const auto key=ImGui::GetID("##plot-selection");bool hovered=false,held=false;
                if(ImGui::ItemAdd(edge,key))ImGui::ButtonBehavior(edge,key,&hovered,&held);
                IMGUI_TEST_ENGINE_ITEM_INFO(key,"##plot-selection",GImGui->LastItemData.StatusFlags);
                if(ImGui::IsItemHovered() || held) {ImGui::SetTooltip("Drag the selected columns onto a layer, New layer or New graph");ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);}
                ColumnDragSource();
                g.LastItemData=saved;
            };
            const pl::Id edgeColumn=v.row?0:[&]{pl::Id last=0;for(auto key:columns)if(v.columns.contains(key))last=key;return last;}();
            const auto headerRow = [&](const std::string& label, pl::Id parameter) {
                ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(label == "F(x)" ? "F(x)=" : label.c_str());
                if (ImGui::BeginPopupContextItem((label + " rows").c_str())) { HeaderMenu(id); ImGui::EndPopup(); }
                ImGui::PushID(label.c_str()); ImGui::PushID(std::to_string(parameter).c_str());
                const bool corner=std::exchange(cornerRow,false);
                for (std::size_t c = 0; c < count; ++c) {
                    if (!ImGui::TableSetColumnIndex(static_cast<int>(c + 1))) continue;
                    const auto column = columns[c]; const auto columnSnapshot = p.objects().at(column); const auto& col = std::get<pl::Column>(columnSnapshot->data);
                    ImGui::PushID(std::to_string(column).c_str());
                    const bool tint=v.columns.contains(column) && !v.row;
                    if(tint){ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg,selectionColor);ImGui::PushStyleColor(ImGuiCol_FrameBg,tinted(ImGui::GetStyleColorVec4(ImGuiCol_FrameBg)));}
                    const bool headerEdge=column==edgeColumn && !fillDragging;const float cellTop=ImGui::GetCursorScreenPos().y;
                    if(headerEdge)ImGui::SetNextItemAllowOverlap();
                    if (label == "Sparklines" && !parameter) {
                        if (const auto* values = std::get_if<std::vector<double>>(&col.values()); values && !values->empty()) {
                            float sample[64]; const auto n = static_cast<int>(std::min<std::size_t>(64, values->size()));
                            for (int i = 0; i < n; ++i) sample[i] = static_cast<float>((*values)[n == 1 ? 0 : std::size_t(i) * (values->size() - 1) / (n - 1)]);
                            ImGui::PlotLines("##spark", sample, n, 0, nullptr, FLT_MAX, FLT_MAX, {ImGui::GetContentRegionAvail().x, 20 * v.zoom});
                        }
                    } else {
                        std::string text = parameter ? (col.parameters.contains(parameter) ? col.parameters.at(parameter) : "") : label == "Long Name" ? col.longName : label == "Units" ? col.units : label == "F(x)" ? (col.formula ? col.formula->expression : "") : col.comments;
                        ImGui::SetNextItemWidth(-1);
                        const bool formulaHeader = label == "F(x)" && !parameter;
                        const bool pythonHeader=formulaHeader && col.formula && col.formula->language==pl::FormulaLanguage::Python;
                        if(formulaHeader && col.producer) {
                            ImGui::TextUnformatted(p.recomputeInfo(column).stale?"Manual: stale":"Manual: clean");
                            if(ImGui::IsItemHovered())ImGui::SetTooltip("Double-click to edit linked analysis settings or Recalculate.");
                        }
                        else if(pythonHeader)PythonHeader(column);
                        else if (ImGui::InputText("##header", &text, ImGuiInputTextFlags_EnterReturnsTrue)) Attempt([&] {
                            if (formulaHeader) {
                                if (text.empty()) { if (col.formula) doc.Execute(p.detach(column)); }
                                else {
                                    auto definition = col.formula.value_or(pl::Formula{}); definition.expression = text;
                                    if(text.starts_with("py:")){definition.language=pl::FormulaLanguage::Python;definition.expression=text.substr(3);}
                                    else if(text.find("np.")!=std::string::npos || text.starts_with("result =") || text.starts_with("return "))definition.language=pl::FormulaLanguage::Python;
                                    definition.bindings.clear(); definition.parameterBindings.clear(); definition.bindingDiagnostic.clear(); definition.excludeMasked = true;
                                    if(definition.language==pl::FormulaLanguage::Python){PythonRequest request;request.action=PythonAction::Formula;request.column=column;request.worksheet=id;request.source=definition.expression;request.formula=std::move(definition);pythonRun=doc.SubmitPython(std::move(request));}
                                    else doc.SetColumnValues(column, std::move(definition));
                                }
                                return;
                            }
                            auto o = p.object(column); auto& update = std::get<pl::Column>(o.data);
                            if (parameter) update.parameters[parameter] = text;
                            else if (label == "Long Name") update.longName = text;
                            else if (label == "Units") update.units = text;
                            else update.comments = text;
                            doc.Execute(p.change("Column header", {std::move(o)}));
                        });
                        if (formulaHeader && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {if(col.producer)doc.Workflow().panel.OpenLinked(column);else {EditColumn(column);valuesDialog = true;}}
                    }
                    if(headerEdge) {
                        const float right=GImGui->CurrentTable->Columns[static_cast<int>(c+1)].MaxX;
                        // The first label row also carries the corner square of the selection outline (Origin's drag handle).
                        plotEdgeItem(ImRect({right-12,corner?headerBottom-cornerSize*.5f:cellTop},{corner?right+cornerSize*.5f:right-4,std::max(cellTop+ImGui::GetTextLineHeight(),ImGui::GetItemRectMax().y)}));
                    }
                    if(tint)ImGui::PopStyleColor();
                    ImGui::PopID();
                }
                ImGui::PopID(); ImGui::PopID();
            };
            for (const auto* h : pl::headerNames) if (std::find(sheet.hiddenHeaders.begin(), sheet.hiddenHeaders.end(), h) == sheet.hiddenHeaders.end()) headerRow(h, 0);
            for (const auto& row : sheet.parameters) if (row.visible) headerRow(row.name, row.id);
            for(const auto& key:metadataFields) {
                ImGui::TableNextRow();ImGui::TableSetColumnIndex(0);ImGui::TextUnformatted(key.c_str());
                for(std::size_t c=0;c<count;++c)if(ImGui::TableSetColumnIndex(static_cast<int>(c+1))) {
                    if(v.columns.contains(columns[c]) && !v.row)ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg,selectionColor);
                    const auto value=pl::resolveTag(p,columns[c],key);const auto text=pl::tagText(value,true);
                    if(value.state==pl::TagState::Conflict)ImGui::TextUnformatted("Conflict");
                    else if(text.empty())ImGui::TextDisabled("--");
                    else if(value.inherited)ImGui::TextDisabled("%s",text.c_str());else ImGui::TextUnformatted(text.c_str());
                    if(ImGui::IsItemHovered()){ImGui::BeginTooltip();if(value.owner)ImGui::Text("From: %s",p.object(value.owner).name.c_str());for(const auto& candidate:value.field.candidates)ImGui::Text("%s: %s",candidate.rule.c_str(),candidate.location.c_str());ImGui::EndTooltip();}
                }
            }
            const bool filtering = !sheet.filters.empty();
            ImGuiListClipper clipper; clipper.Begin(static_cast<int>(filtering ? sheet.visibleRows.size() : rows.size()));
            if (navigate) {
                const auto ri = static_cast<std::size_t>(std::find(rows.begin(), rows.end(), v.row) - rows.begin());
                if (!filtering) clipper.IncludeItemByIndex(static_cast<int>(ri));
            }
            while (clipper.Step()) for (int visible = clipper.DisplayStart; visible < clipper.DisplayEnd; ++visible) {
                const auto r = filtering ? sheet.visibleRows[visible] : static_cast<std::size_t>(visible);
                const bool rowSelected = p.selection().worksheet == id && std::find(p.selection().rows.begin(), p.selection().rows.end(), rows[r]) != p.selection().rows.end();
                ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); ImGui::PushID(std::to_string(rows[r]).c_str());
                const auto selectRow = [&](bool extend) {
                    if (io.KeyCtrl && !extend) {
                        doc.SelectRow(id, r, id, true); v.anchorRow = v.row = rows[r]; v.anchorColumn = v.column = columns.front();
                    } else SelectCell(id, columns.front(), rows[r], extend);
                    v.columns = std::set<pl::Id>(columns.begin(), columns.end());
                };
                if (rowSelected) ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, selectionColor);
                if (selectable(std::to_string(r + 1).c_str(), rowSelected, ImGuiSelectableFlags_SelectOnClick)) selectRow(io.KeyShift);
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseDragging(0)) selectRow(true);
                if (navigate && rows[r] == v.row) ImGui::SetScrollHereY();
                for (std::size_t c = 0; c < count; ++c) {
                    if (!ImGui::TableSetColumnIndex(static_cast<int>(c + 1))) continue;
                    const auto column = columns[c]; const auto columnSnapshot = p.objects().at(column); const auto& col = std::get<pl::Column>(columnSnapshot->data);
                    ImGui::PushID(std::to_string(column).c_str());
                    const bool selected = v.columns.contains(column) && (!v.row || rowSelected);
                    if (selected) ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, selectionColor);
                    else if (auto color = p.maskColor(column, r)) ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, color);
                    auto text = col.values().index() == 0 ? pl::formatValue(std::get<std::vector<double>>(col.values())[r], col.display) : std::get<std::vector<std::string>>(col.values())[r];
                    const auto at=columns.begin()+c;
                    const bool fillPreview=fillDragging && firstColumn!=columns.end() && fillTarget!=columns.end() && fillTarget>=lastColumn && fillRow>=lastRow && r>=firstRow && r<=(horizontalFill?lastRow:fillRow) && at>=firstColumn && at<=(horizontalFill?fillTarget:lastColumn) && !(at<=lastColumn && r<=lastRow);
                    if(fillPreview) {
                        ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg,ImGui::ColorConvertFloat4ToU32({selectionAccent.x,selectionAccent.y,selectionAccent.z,.22f}));
                        try {const auto value=p.filledCell(fillSource,firstRow,lastRow,static_cast<std::size_t>(at-firstColumn),r,horizontalFill,io.KeyCtrl);text=std::holds_alternative<double>(value)?pl::formatValue(std::get<double>(value),col.display):std::get<std::string>(value);}
                        catch(const std::exception&){text="Incompatible fill";}
                    }
                    const auto label = text + "##cell";
                    // OWN1210_53 (Origin): no glyph; the right edge of the selected column is the drag-to-graph zone. It sits just inside
                    // the border so the table's column-resize divider (border +/- 4 px) keeps working.
                    const bool plotHandle=selected && at==lastColumn && !fillDragging;
                    const float columnRight=GImGui->CurrentTable->Columns[static_cast<int>(c+1)].MaxX;
                    if(plotHandle)ImGui::SetNextItemAllowOverlap();
                    const bool cellClicked=selectable(label.c_str(), selected, ImGuiSelectableFlags_AllowDoubleClick | static_cast<ImGuiSelectableFlags>(ImGuiSelectableFlags_SelectOnClick));
                    const auto cellMin=ImGui::GetItemRectMin(),cellMax=ImGui::GetItemRectMax();auto* draw=ImGui::GetWindowDrawList();
                    const ImRect plotEdge({columnRight-12,cellMin.y},{columnRight-4,cellMax.y});
                    const bool overPlotHandle=plotHandle && plotEdge.Contains(ImGui::GetMousePos());
                    if (cellClicked && !overPlotHandle && !(selected && ImGui::IsMouseHoveringRect({cellMax.x-14,cellMax.y-8},{cellMax.x-7,cellMax.y-1},false))) SelectCell(id, column, rows[r], io.KeyShift);
                    const auto accent=ImGui::ColorConvertFloat4ToU32(selectionAccent);
                    if(selected && v.row && !selectedRows.empty()) {
                        if(r==firstRow)draw->AddLine(cellMin,{cellMax.x,cellMin.y},accent);
                        if(r==lastRow)draw->AddLine({cellMin.x,cellMax.y},cellMax,accent);
                        if(at==firstColumn)draw->AddLine(cellMin,{cellMin.x,cellMax.y},accent);
                        if(at==lastColumn)draw->AddLine({cellMax.x,cellMin.y},cellMax,accent);
                    }
                    if(fillDragging && ImGui::IsMouseHoveringRect(cellMin,cellMax,false)){fillColumn=column;fillRow=r;}
                    if(selected && !selectedRows.empty() && r==lastRow && at==lastColumn) {
                        const ImVec2 handleMin{cellMax.x-14,cellMax.y-8},handleMax{cellMax.x-7,cellMax.y-1};
                        draw->AddRectFilled(handleMin,handleMax,accent);
                        if(ImGui::IsMouseHoveringRect(handleMin,handleMax,false)){ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);if(ImGui::IsMouseClicked(0)){fillDragging=true;fillColumn=column;fillRow=r;}}
                    }
                    if (!fillDragging && !overPlotHandle && !ImGui::GetDragDropPayload() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseDragging(0) && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) SelectCell(id, column, rows[r], true);
                    if (ImGui::IsItemHovered() && col.cellFormulas.contains(rows[r]))ImGui::SetTooltip("=%s",col.cellFormulas.at(rows[r]).expression.c_str());
                    const bool currentCell=v.column==column && v.row==rows[r];
                    const bool replace=keyboard && currentCell && !io.KeyCtrl && !io.KeyAlt && !io.InputQueueCharacters.empty();
                    const bool edit=keyboard && currentCell && ImGui::IsKeyPressed(ImGuiKey_F2);
                    if ((ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) || replace || edit) {
                        {
                            cellText=replace?"":col.cellFormulas.contains(rows[r])?"="+col.cellFormulas.at(rows[r]).expression:col.values().index()==0?pl::fullPrecision(std::get<std::vector<double>>(col.values())[r]):text;
                            if(replace) {
                                // Popup focus arrives next frame; retain the keystroke that opened it.
                                for(auto ch:io.InputQueueCharacters){char utf8[5];const auto n=ImTextCharToUtf8(utf8,ch);cellText.append(utf8,n);}
                                ImGui::GetIO().InputQueueCharacters.clear();
                            }
                            ImGui::ClearActiveID();cellFocusFrames=2;ImGui::OpenPopup("Edit cell");
                        }
                    }
                    if (ImGui::BeginPopupContextItem("Cell menu")) {
                        if (ImGui::MenuItem("Copy", "Ctrl+C")) CopySelection(id);
                        if (ImGui::MenuItem("Paste", "Ctrl+V")) Attempt([&] { PasteSelection(id, ImGui::GetClipboardText()); });
                        if (ImGui::MenuItem("Mask")) Attempt([&] { MaskSelection(id, true); });
                        if (ImGui::MenuItem("Unmask")) Attempt([&] { MaskSelection(id, false); });
                        if(ImGui::BeginMenu("Analysis")) {
                            for(const auto& item:menuCommands)if(std::string_view(item.category)=="Analysis" || std::string_view(item.action)=="statistics")
                                if(ImGui::MenuItem(item.name))Attempt([&]{state->selected=id;auto result=doc.commands->Execute(CommandID{"plotlab.ui."+std::string(item.action)});if(!result)throw std::runtime_error(result.Error().technicalDetails);});
                            ImGui::EndMenu();
                        }
                        ImGui::EndPopup();
                    }
                    if (ImGui::BeginPopup("Edit cell")) {
                        ImGui::TextUnformatted("Value (column units)");ImGui::SameLine();
                        bool focus=cellFocusFrames>0;
                        if (focus) {ImGui::SetKeyboardFocusHere();--cellFocusFrames;}
                        const auto keepOpeningText=[](ImGuiInputTextCallbackData* data) {
                            if(*static_cast<const bool*>(data->UserData))data->CursorPos=data->SelectionStart=data->SelectionEnd=data->BufTextLen;
                            return 0;
                        };
                        const bool submitted=ImGui::InputText("##value", &cellText, ImGuiInputTextFlags_EnterReturnsTrue|ImGuiInputTextFlags_CallbackAlways,keepOpeningText,&focus);
                        const bool enter=submitted || (ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_Enter));
                        const bool tab=ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_Tab);
                        if (enter || tab) Attempt([&] {
                            // Typing into a column formula's output detaches the formula in the same Undo step (owner 2026-12-06).
                            const bool detach=col.formula.has_value();
                            auto group=doc.undo->ScopedGroup("Edit cell");
                            try {
                                if(detach)doc.Execute(p.detach(column));
                                const auto& edited=std::get<pl::Column>(p.object(column).data);
                                if(edited.values().index()==0 && cellText.starts_with('='))doc.WorksheetCommand(pl::SetCellFormula{column,r,cellText});
                                else doc.Execute(p.setCells(column,r,edited.values().index()==0?pl::Values{std::vector<double>{ParseNumericCell(cellText)}}:pl::Values{std::vector<std::string>{cellText}}));
                                const auto result=group.Commit();if(!result)throw std::runtime_error(result.Error().technicalDetails);
                            } catch(...) {(void)group.Cancel();throw;}
                            if(detach)state->status="Column formula detached (Ctrl+Z restores it).";
                            ImGui::CloseCurrentPopup();
                            const auto nextC=tab?std::min(c+1,count-1):c;const auto nextR=tab?r:std::min(r+1,rows.size()-1);
                            SelectCell(id,columns[nextC],rows[nextR],false);
                        });
                        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape,ImGuiInputFlags_None,ImGuiKeyOwner_Any)) ImGui::CloseCurrentPopup();
                        ImGui::EndPopup();
                    }
                    if(plotHandle)plotEdgeItem(plotEdge);
                    ImGui::PopID();
                }
                ImGui::PopID();
            }
            // OWN1211_62: one 2 px accent outline per contiguous block of selected columns, from the header's bottom through
            // every row, plus the corner square (top right of the last block) where the drag-to-graph handle sits.
            auto* table=ImGui::GetCurrentTable();auto* inner=table->InnerWindow;
            v.outlines.clear();v.corner={};
            if(!v.row) {
                const float bottom=table->RowPosY2;  // the clipper seeks past the last row, so this is the sheet's real bottom
                for(std::size_t c=0;c<count;)if(!v.columns.contains(columns[c]))++c;else {
                    auto end=c;while(end+1<count && v.columns.contains(columns[end+1]))++end;
                    v.outlines.push_back({table->Columns[static_cast<int>(c+1)].MinX,headerBottom,table->Columns[static_cast<int>(end+1)].MaxX,bottom});c=end+1;
                }
            }
            ImGui::EndTable();
            if(!v.outlines.empty()) {
                const auto& last=v.outlines.back();v.corner={last.z-cornerSize*.5f,last.y-cornerSize*.5f,last.z+cornerSize*.5f,last.y+cornerSize*.5f};
                const auto accent=ImGui::ColorConvertFloat4ToU32(selectionAccent);auto* draw=inner->DrawList;
                draw->PushClipRect({table->Columns[0].MaxX,table->InnerClipRect.Min.y},table->InnerClipRect.Max,false);
                for(const auto& r:v.outlines)draw->AddRect({r.x,r.y},{r.z,r.w},accent,0,0,outlineWidth);
                draw->AddRectFilled({v.corner.x,v.corner.y},{v.corner.z,v.corner.w},accent);
                draw->PopClipRect();
            }
        }
        if(fillDragging && ImGui::IsMouseReleased(0)) {
            fillDragging=false;
            Attempt([&]{
                std::vector<pl::Id> source;for(auto key:columns)if(v.columns.contains(key))source.push_back(key);
                const auto& selection=p.selection().rows;if(selection.empty())return;
                const auto first=std::find(rows.begin(),rows.end(),selection.front())-rows.begin(),last=std::find(rows.begin(),rows.end(),selection.back())-rows.begin();
                doc.Execute(p.fillCells(id,source,first,last,fillColumn,fillRow,io.KeyCtrl));
            });
        }
        ImGui::PopStyleVar(); ImGui::PopStyleColor(); ImGui::PopFont();
        ColumnToolbar(id);
        if (columnMenuRequested) ImGui::OpenPopup("Column menu");
        if (ImGui::BeginPopup("Column menu")) { ColumnMenu(id); ImGui::EndPopup(); }
        ImGui::PopID();
        const auto book = p.object(id).parent;
        ImGui::PushID(("book" + std::to_string(book)).c_str());
        if (ImGui::BeginTabBar("Sheets")) {
            for (auto tabSheet : p.children(book)) {
                const auto label = p.object(tabSheet).name + "##" + std::to_string(tabSheet);
                if (ImGui::BeginTabItem(label.c_str(), nullptr, tabSheet == id && renderedSheets[book] != id ? ImGuiTabItemFlags_SetSelected : 0)) {
                    if (tabSheet != id && renderedSheets[book] == id) { activeSheets[book] = tabSheet; state->Show(tabSheet); }
                    ImGui::EndTabItem();
                }
            }
            if (ImGui::TabItemButton("+", ImGuiTabItemFlags_Trailing)) Attempt([&] { NewWorksheet(book); });
            ImGui::EndTabBar();
        }
        renderedSheets[book] = id;
        ImGui::PopID();
    }
    void WorkspacePanel::Graph(pl::Id id)
    {
        auto& p = *state->document->project; bool open = true;
        ImGui::SetNextWindowPos({ImGui::GetMainViewport()->WorkPos.x + 350, ImGui::GetMainViewport()->WorkPos.y + 320}, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize({900, 650}, ImGuiCond_FirstUseEver);
        windows.Render(Title("Graph: ", p.object(id), p.id()), open, 0, [&] { GraphContents(id); }, false, contentDock, layoutRebuilt, PanelKind::Document);
        if (!open) state->graphs.erase(id);
    }
    void WorkspacePanel::GraphContents(pl::Id id)
    {
        SyncProject();
        if(pendingColumnPlot && pendingColumnPlot->graph==id && (pendingColumnPlot->layer || pendingColumnPlot->drop) && !graphDialog)ColumnMappingControls();
        auto& doc = *state->document; auto& p = *doc.project;
        ImGui::PushID(static_cast<int>(id));
        ColumnDropButton("Drop: New layer",pl::ColumnDropTarget::NewLayer,id);ImGui::SameLine();
        ColumnDropButton("Drop: New graph",pl::ColumnDropTarget::NewGraph);ImGui::PopID();
        if(removeLayer && !Exists(p,removeLayer,5))removeLayer=0;
        if(removeLayer && p.object(removeLayer).parent==id){Attempt([&]{doc.RemoveLayer(removeLayer);});removeLayer=0;} // before this frame reads the active layer
        const auto active=pl::activeLayer(p,id);const auto activeKey=active;auto& editor = state->plotEditors[activeKey];
        editor.sampleColor=state->sampleColor;
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !state->activate) state->selected = id;
        const auto plotsInLayer = p.children(active);
        if(layerPopupGraph==id){ImGui::OpenPopup("Layers / inset");layerPopupGraph=0;}
        if(errorPopupGraph==id){ImGui::OpenPopup("Series / errors");errorPopupGraph=0;}
        if(mergePopupGraph==id){ImGui::OpenPopup("Merge Graph");mergePopupGraph=0;}
        if(ImGui::BeginPopup("Merge Graph")) {
            ImGui::TextUnformatted("Insert a copy of another graph into this one (inset, top right).");
            bool any=false;pl::Id chosen=0;
            for(const auto& [key,object]:p.objects())if(object->data.index()==4 && key!=id) {
                any=true;if(ImGui::Selectable((object->name+"###merge"+std::to_string(key)).c_str()))chosen=key;
            }
            if(!any)ImGui::TextDisabled("The project has no other graph.");
            if(chosen)Attempt([&]{doc.Execute(pl::insertGraph(p,id,chosen,InsetFrame(p,id)));ImGui::CloseCurrentPopup();});
            ImGui::EndPopup();
        }
        editor.axisLayers.clear();
        for (auto layer : p.children(id)) editor.axisLayers.emplace_back(layer, p.object(layer).name);
        if(!editor.layer)editor.layer = active;
        const auto details = [&] {
            if (editor.selected.empty() && !plotsInLayer.empty()) editor.Select(std::to_string(plotsInLayer.front()), false);
            editor.details = true;
        };
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_F2)) {
            // OWN-31: F2 edits the selected drawn object first; Plot Details otherwise.
            if(editor.shapeSelected && *editor.shapeSelected<std::get<pl::Layer>(p.object(active).data).spec.annotations.size())editor.shapePropertiesRequest=true;
            else details();
        }
        const auto toolbarAction=RenderPlotToolbar(!plotsInLayer.empty(),ImGui::GetFrameHeightWithSpacing()*float(p.children(id).size()+1));
        if (toolbarAction=="rescale") RescaleLinked(*state,p,id);
        if (toolbarAction=="contents") BeginGraphDialog(id);
        if (toolbarAction=="details") details();
        if(toolbarAction=="grid_settings"){editor.axisDialog=plot::AxisSide::Bottom;editor.axisSection=4;editor.axisScrollTo=-2;}
        if(toolbarAction=="grids") {
            const auto& spec=std::get<pl::Layer>(p.object(active).data).spec;const bool enabled=!(spec.x.grid || spec.y.grid);
            plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Axis;edit.side=plot::AxisSide::Bottom;edit.axisBefore=spec.x;edit.axisBefore->grid=!enabled;edit.axis=spec.x;edit.axis->grid=enabled;edit.axes={{active,plot::AxisSide::Bottom},{active,plot::AxisSide::Left}};editor.pending.push_back(std::move(edit));
        }
        if (toolbarAction=="axes") ImGui::OpenPopup("Axes");
        if (ImGui::BeginPopup("Axes")) {
            const char* sides[] = {"Bottom", "Left", "Top", "Right"};
            for (int side = 0; side < 4; ++side) if (ImGui::MenuItem(sides[side])) editor.axisDialog = static_cast<plot::AxisSide>(side);
            ImGui::EndPopup();
        }
        if (toolbarAction=="legend") editor.legendDialog = true;
        if (toolbarAction=="templates") RunAction("templates");
        ImGui::SameLine();
        const auto readerOwner=doc.ReaderLayer(id);const bool readerOn=readerOwner && state->views.contains(readerOwner) && state->views.at(readerOwner).reader.enabled;
        if(readerOn){ImGui::PushStyleColor(ImGuiCol_Button,ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));ImGui::PushStyleColor(ImGuiCol_Border,ImGui::GetStyleColorVec4(ImGuiCol_CheckMark));ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,2);}
        if(ImGui::Button("Reader"))Attempt([&]{RunAction("reader");});
        if(readerOn){ImGui::PopStyleVar();ImGui::PopStyleColor(2);}
        if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",readerOn?"Data Reader is ON: the crosshair follows the mouse on the reader's curve; click pins the nearest point (and picks its curve), Left/Right move point by point, Up/Down change curve. Click again or press Esc to end it.":"Data Reader is off. Click to read source points and physical differences.");
        if(toolbarAction=="layers"){state->status="Choose the active layer, inset frame and shared ranges.";ImGui::OpenPopup("Layers / inset");}
        // Labelled controls use stretch tables, which need a finite width inside auto-sized popups.
        ImGui::SetNextWindowSizeConstraints({540,0},{FLT_MAX,FLT_MAX});
        if(ImGui::BeginPopup("Layers / inset")) {
            if(sst::ui::widgets::BeginCombo("Active layer",p.object(active).name.c_str())){for(auto key:p.children(id))if(ImGui::Selectable((p.object(key).name+"###layer"+std::to_string(key)).c_str(),key==active))Attempt([&]{auto l=std::get<pl::Layer>(p.object(key).data);l.active=true;doc.Execute(pl::editLayer(p,key,std::move(l)));});sst::ui::widgets::EndCombo();}
            for(auto key:p.children(active)){ImGui::PushID(static_cast<int>(key));auto e=p.series(key);const auto c=e.style.color[3]<0?plot::ScientificColor(static_cast<std::size_t>(key)):e.style.color;ImGui::ColorButton("##style",{c[0],c[1],c[2],c[3]},ImGuiColorEditFlags_NoTooltip,{18,18});if(ImGui::IsItemHovered())ImGui::SetTooltip("Group: %s; %s; %s",e.group.c_str(),plot::SeriesNames[static_cast<int>(e.kind)],e.independentStyle?"own style":"group style");ImGui::SameLine();if(ImGui::Selectable(p.object(key).name.c_str(),std::find(editor.selected.begin(),editor.selected.end(),std::to_string(key))!=editor.selected.end()))editor.Select(std::to_string(key),ImGui::GetIO().KeyCtrl);ImGui::PopID();}
            if(ImGui::Button("Add layer"))Attempt([&]{doc.AddLayer(id,doc.NextName(5,"Layer",id),&state->views);});
            ImGui::SameLine();if(ImGui::Button("Create inset"))Attempt([&]{
                doc.Execute(pl::duplicateLayer(p,active,doc.NextName(5,"Inset",id),InsetFrame(p,id),&state->views));
            });
            if(ImGui::IsItemHovered())ImGui::SetTooltip("Inset with data: duplicates curve references and the current view; zoom inside the inset independently.");
            ImGui::SameLine();if(ImGui::Button("Empty inset"))Attempt([&]{RunAction("add_inset");});
            if(ImGui::IsItemHovered())ImGui::SetTooltip("Add Inset Graph: an empty layer in the top-right corner; drop columns or Merge Graph into it.");
            ImGui::SameLine();if(ImGui::Button("Merge graph..."))mergePopupGraph=id;
            ImGui::SameLine();ImGui::BeginDisabled(p.children(id).size()<2);
            if(ImGui::Button("Remove layer"))removeLayer=active; // OWN1210-10: applied next frame, before the graph reads its active layer.
            ImGui::EndDisabled();
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("%s",p.children(id).size()<2?"A graph keeps at least one layer.":"Remove the active layer and its curves (Undo restores them).");
            auto l=std::get<pl::Layer>(p.object(active).data);bool changed=false;const char* labels[]={"Left (page fraction)","Bottom (page fraction)","Width (page fraction)","Height (page fraction)"};
            for(int k=0;k<4;++k)changed|=sst::ui::widgets::Double(labels[k],&l.frame[k],.01f);
            const auto link=[&](const char* label,pl::Id& source){if(sst::ui::widgets::BeginCombo(label,source?p.object(source).name.c_str():"Independent")){if(ImGui::Selectable("Independent",!source)){source=0;changed=true;}for(auto key:p.children(id))if(key!=active && ImGui::Selectable((p.object(key).name+"###layer"+std::to_string(key)).c_str(),key==source)){source=key;changed=true;}sst::ui::widgets::EndCombo();}};
            link("Share X range",l.sharedX);link("Share Y range",l.sharedY);if(changed)Attempt([&]{doc.Execute(pl::editLayer(p,active,std::move(l)));});
            if(ImGui::Button("Arrange in grid"))Attempt([&]{doc.ArrangeLayers(id,p.children(id).size()>1?2:1,false,false);});
            ImGui::EndPopup();
        }
        if(toolbarAction=="uncertainty"){state->status="Choose uncertainty columns and series grouping.";ImGui::OpenPopup("Series / errors");}
        ImGui::SetNextWindowSizeConstraints({540,0},{FLT_MAX,FLT_MAX});
        if(ImGui::BeginPopup("Series / errors")) {
            const auto targets=editor.selected.empty() && !plotsInLayer.empty()?std::vector<std::string>{std::to_string(plotsInLayer.front())}:editor.selected;
            if(!targets.empty()) {pl::Id plotId=0;for(auto key:plotsInLayer)if(std::to_string(key)==targets.front())plotId=key;
                if(plotId){const auto& source=std::get<pl::Plot>(p.object(plotId).data);plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Errors;edit.series=targets;edit.xError=source.xError;edit.yError=source.yError;edit.xErrorPlus=source.xErrorPlus;edit.yErrorPlus=source.yErrorPlus;
                    bool changed=ColumnPicker("X error minus",p,source.worksheet,edit.xError,true);changed|=ColumnPicker("X error plus",p,source.worksheet,edit.xErrorPlus,true);changed|=ColumnPicker("Y error minus",p,source.worksheet,edit.yError,true);changed|=ColumnPicker("Y error plus",p,source.worksheet,edit.yErrorPlus,true);if(changed)editor.pending.push_back(edit);
                    if(sst::ui::widgets::BeginCombo("Plot type",plot::SeriesNames[static_cast<int>(source.kind)])){for(int k=0;k<=21;++k)if(k<3 || k>=8)if(ImGui::Selectable(plot::SeriesNames[k],static_cast<int>(source.kind)==k)){plot::PlotEdit e;e.kind=plot::PlotEditKind::Kind;e.series=targets;e.seriesKind=static_cast<plot::SeriesKind>(k);editor.pending.push_back(e);}sst::ui::widgets::EndCombo();}
                    auto group=source.group;if(sst::ui::widgets::Text("Group",&group)){plot::PlotEdit e;e.kind=plot::PlotEditKind::Group;e.series=targets;e.text=group;editor.pending.push_back(e);}
                    {
                        const auto groupName=source.group;
                        if(ImGui::Button("Edit source tags...")){if(!tagPanel)tagPanel=CreateRef<TagPanel>(doc);tagPanel->Open(plotId);}
                        if(!groupName.empty() && ImGui::TreeNode("Group rules")) {
                            const auto& rulesByGroup=std::get<pl::Layer>(p.object(active).data).groupRules;
                            auto rules=rulesByGroup.contains(groupName)?rulesByGroup.at(groupName):pl::GroupRules{};
                            std::vector<plot::GroupTag> tags;for(auto& name:pl::tagNames(p,plotId)){auto unit=pl::resolveTag(p,plotId,name).field.units;tags.push_back({std::move(name),std::move(unit)});}
                            if(plot::RenderGroupRulesEditor(rules,tags))Attempt([&]{doc.Execute(pl::setGroupRules(p,active,groupName,std::move(rules)));});
                            if(ImGui::Button("Reset selected overrides"))Attempt([&]{auto transaction=doc.undo->ScopedGroup("Reset group overrides");for(auto id:plotsInLayer)if(std::find(targets.begin(),targets.end(),std::to_string(id))!=targets.end())doc.Execute(pl::setGroupOverrides(p,id,{}));});
                            ImGui::TreePop();
                        }
                    }
                    if(sst::ui::widgets::BeginCombo("Move to layer",p.object(active).name.c_str())){for(auto key:p.children(id))if(key!=active && ImGui::Selectable((p.object(key).name+"###layer"+std::to_string(key)).c_str())){plot::PlotEdit e;e.kind=plot::PlotEditKind::Transfer;e.series=targets;e.targetLayer=key;editor.pending.push_back(e);}sst::ui::widgets::EndCombo();}
                }
            }else ImGui::TextDisabled("Add a plot to select its errors and group.");
            ImGui::TextWrapped("Plus unset: symmetric error. Values are nonnegative absolute errors in the coordinate column units.");ImGui::EndPopup();
        }
        if (toolbarAction=="font") ImGui::OpenPopup("Graph font");
        if (toolbarAction=="export") {
            exportGraph = id; const auto& g = std::get<pl::Graph>(p.object(id).data); width = g.widthMm; height = g.heightMm;
        }
        if(toolbarAction=="copy_page")OpenGraphExport(WorkspaceExportSource(state,id),true);
            auto graphObject = p.object(id);
            auto &fontSettings = std::get<pl::Graph>(graphObject.data);
            bool fontChanged = false;
            ImGui::SetNextWindowSize({520, 240}, ImGuiCond_Appearing);
            if (ImGui::BeginPopup("Graph font"))
            {
            auto defaults=plot::DefaultPlotDefaults();
            const char* separators[]={"dot","comma","system"};
            if(sst::ui::widgets::BeginCombo("Decimal separator",separators[static_cast<int>(defaults.decimalSeparator)])) {
                for(int i=0;i<3;++i)if(ImGui::Selectable(separators[i],static_cast<int>(defaults.decimalSeparator)==i)) {
                    plot::PlotEdit edit;edit.kind=plot::PlotEditKind::DetailsDefault;edit.decimalSeparator=static_cast<plot::DecimalSeparator>(i);
                    const auto saved=ExecutePlotEdit(*doc.commands,doc.project,active,edit);if(!saved)state->status="Cannot save decimal separator";
                    state->views.clear();
                }
                sst::ui::widgets::EndCombo();
            }
            if(sst::ui::widgets::BeginCombo("New graph preset","Choose preset")) {
                for(const char* preset:{"PlotLab","Origin"})if(ImGui::Selectable(preset)) {
                    plot::PlotEdit edit;edit.kind=plot::PlotEditKind::DetailsDefault;edit.defaultsPreset=preset;
                    const auto saved=ExecutePlotEdit(*doc.commands,doc.project,active,edit);if(!saved)state->status="Cannot save graph preset";
                }
                sst::ui::widgets::EndCombo();
            }
            if (sst::ui::widgets::BeginCombo("Font family", fontSettings.fontFamily.c_str()))
            {
                for (const char *family : {"DejaVu Sans", "DejaVu Serif", "DejaVu Sans Mono"})
                    if (ImGui::Selectable(family, fontSettings.fontFamily == family && fontSettings.fontFile.empty()))
                    {
                        fontSettings.fontFamily = family;
                        fontSettings.fontFile.clear();
                        fontChanged = true;
                    }
                sst::ui::widgets::EndCombo();
            }
            if (ImGui::Button("Load font (.ttf/.otf)..."))
                Attempt([&] {
                    if (auto file = OpenFileDialog({"Font", "ttf,otf"})) {
                        auto resolved = ResolveFont("", file->Utf8(), state->pythonRoot);
                        fontSettings.fontFile = resolved.first;
                        fontSettings.fontFamily = resolved.second;
                        fontChanged = true;
                    }
                });
            fontChanged |= sst::ui::widgets::Double("Graph font (pt)", &fontSettings.fontSizePt, 1, "%.1f");
            ImGui::EndPopup();
            }
            if (fontChanged)
                Attempt([&] { doc.Execute(p.change("Graph font", {graphObject})); });
            const auto layers=p.children(id);
            if(layers.empty()){ImGui::TextDisabled("No layers");return;}
            const auto activeView=active;
            auto& indicator=state->plotEditors[activeView];ConfigurePlotLayout(p,active,indicator,true);
            ImGui::SameLine();ImGui::PushID(static_cast<int>(id));plot::RenderLayerIndicator(indicator);ImGui::PopID();
            ReaderTools(id);
            auto& view=state->views.try_emplace(active,std::get<pl::Layer>(p.object(active).data).view).first->second;
            std::vector<plot::SeriesEntryView> curves;
            for(const auto plot:p.children(active)) {auto curve=p.series(plot);curve.id=pl::legendLabel(p,plot)+"###"+std::to_string(plot);curves.push_back(std::move(curve));}
            const auto available=ImGui::GetContentRegionAvail(); // OWN1210-46: the N sidebar overlays the page; drawn last, below.
            // OWN1210-4: open strips reserve their band left / below the interactive page, so axis and tick labels never sit under them.
            // Interactive page only: export and publication output keep their own page size.
            const auto stripOrigin=ImGui::GetCursorScreenPos();const ImVec2 stripArea=available;
            const float stripLeft=toolsToolbarOpen?ImGui::GetFrameHeight()*1.3f+16:0,stripBottom=plotToolbarOpen?plotStripHeight+8:0;
            const ImVec2 origin{stripOrigin.x+stripLeft,stripOrigin.y};
            // OWN-30: the interactive page IS the window area (no aspect-locked letterbox) at a fixed pixels-per-point, so resizing the Curves / Legend column
            // moves exactly that many pixels between column and plot while fonts and margins stay constant. Export keeps the page size in mm.
            auto paper=plot::InteractivePreview({std::max(1.f,available.x-stripLeft),std::max(1.f,available.y-stripBottom)});paper.size={std::floor(paper.size.x),std::floor(paper.size.y)}; // whole pixels, like the export page
            const auto size=paper.size;
            const std::array<float,2> pagePt{size.x/paper.metrics.pixelsPerPoint,size.y/paper.metrics.pixelsPerPoint};paper.metrics.physicalSizePt=pagePt;
            pl::Id legendTarget=0;bool captureInput=false;
            const auto mouse=ImGui::GetMousePos();
            const bool graphHovered=ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows|ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
            const auto& sidebar=indicator.sidebarRect; // OWN1210-46: the N sidebar (previous frame) takes the input over the graph
            const bool overActiveStrip=toolsStripRect.Contains(mouse) || plotStripRect.Contains(mouse) || (sidebar && ImRect((*sidebar)[0],(*sidebar)[1],(*sidebar)[2],(*sidebar)[3]).Contains(mouse)); // Strips from the previous frame: plot tools must not start under them.
            for(auto layer:layers) {
                auto& editor=state->plotEditors[layer];captureInput|=editor.legendDragging || editor.frameGesture.active || overActiveStrip;
                if(graphHovered && std::get<pl::Layer>(p.object(layer).data).spec.legend.visible && editor.legendRect){const auto& r=*editor.legendRect;if(mouse.x>=r[0] && mouse.y>=r[1] && mouse.x<=r[2] && mouse.y<=r[3])legendTarget=layer;}
            }
            if(legendTarget && (ImGui::IsMouseClicked(0)||ImGui::IsMouseClicked(1))) {
                plot::PlotEdit edit;edit.kind=plot::PlotEditKind::SelectLayer;edit.targetLayer=legendTarget;
                state->plotEditors[legendTarget].pending.push_back(edit);
            }
            // OWN1211_66: the whole graph window takes a column drop. The receiving layer is the topmost frame under the cursor, else the active layer.
            const bool columnDrag=ImGui::GetDragDropPayload() && ImGui::GetDragDropPayload()->IsDataType("SST_PLOT_COLUMNS");
            pl::Id dropLayer=0;
            if(columnDrag) {
                for(auto layer:layers) {
                    const auto& f=std::get<pl::Layer>(p.object(layer).data).frame;
                    const ImRect frameRect(origin.x+static_cast<float>(f[0])*size.x,origin.y+static_cast<float>(1-f[1]-f[3])*size.y,origin.x+static_cast<float>(f[0]+f[2])*size.x,origin.y+static_cast<float>(1-f[1])*size.y);
                    if(frameRect.Contains(mouse))dropLayer=layer;
                }
                if(!dropLayer)dropLayer=pl::activeLayer(p,id);
            }
            std::set<pl::Id> hoveredLayers;
            // LAP-44: overlay layers share one frame and the topmost plot took every click, so objects of a lower layer (or the armed
            // drawing tool of a lower active layer) never got it. The layer whose object was under the mouse last frame, is being dragged,
            // or whose tool is armed owns the click; the other layers' plots stand back for it.
            pl::Id objectLayer=0;
            for(auto layer:layers){const auto& e=state->plotEditors[layer];if(e.shapeHovered || e.shapeDragging || e.annotationDragging || e.toolStart || e.inlineEdit || e.tool!=plot::PlotTool::Pointer)objectLayer=layer;}
            for(auto layer:layers) {
                auto& editor=state->plotEditors[layer];
                editor.legendCanvas=std::array<float,4>{origin.x,origin.y,origin.x+size.x,origin.y+size.y};
                editor.blockPlotInput=captureInput || legendTarget || (objectLayer && objectLayer!=layer);editor.legendHitEnabled=!legendTarget || legendTarget==layer;
                auto f=std::get<pl::Layer>(p.object(layer).data).frame;
                if(editor.frameGesture.active)std::copy(editor.frameGesture.preview.begin(),editor.frameGesture.preview.end(),f.begin());
                ImGui::SetCursorScreenPos({origin.x+static_cast<float>(f[0])*size.x,origin.y+static_cast<float>(1-f[1]-f[3])*size.y});
                ImGui::PushID(static_cast<int>(layer));
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(0,0));
                if(ImGui::BeginChild("##layer",{static_cast<float>(f[2])*size.x,static_cast<float>(f[3])*size.y},ImGuiChildFlags_None,ImGuiWindowFlags_NoBackground|ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse)) {
                    auto metrics=paper.metrics;metrics.physicalSizePt=std::array<float,2>{pagePt[0]*float(f[2]),pagePt[1]*float(f[3])};
                    GraphLayer(id,layer,metrics);
                    if(editor.surface){const auto& surface=*editor.surface;state->views[layer].renderedLayerRectPx=std::array<double,4>{surface.frameMin.x-origin.x,surface.frameMin.y-origin.y,surface.frameMax.x-surface.frameMin.x,surface.frameMax.y-surface.frameMin.y};}
                    if(ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem))hoveredLayers.insert(layer);
                    // OWN1210-31: a click that grabbed another layer's handle (range edge under this layer) does not make this layer active.
                    if(!editor.pointReaderActive && !editor.blockPlotInput && ImGui::IsWindowHovered() && ImGui::IsMouseClicked(0) && pl::activeLayer(p,id)!=layer && (!ImGui::GetActiveID() || GImGui->ActiveIdWindow==ImGui::GetCurrentWindow()))Attempt([&]{plot::PlotEdit edit;edit.kind=plot::PlotEditKind::SelectLayer;const auto result=ExecutePlotEdit(*doc.commands,doc.project,layer,edit);if(!result)throw std::runtime_error(result.Error().technicalDetails);});
                    
                }ImGui::EndChild();ImGui::PopStyleVar();ImGui::PopID();
            }
            // LAP-44: a click on a curve belongs to that curve's layer, also under an overlay. Each layer resolved the click to its own
            // curves (curveHit); the active layer keeps a hit of its own, else the topmost layer with a hit gets the click and becomes
            // active. The overlay plot on top had already taken the mouse (active ID), which hid every lower layer's curves.
            if(ImGui::IsMouseClicked(0)) {
                pl::Id curveLayer=0;const auto active=pl::activeLayer(p,id);
                for(auto layer:layers)if(state->plotEditors[layer].curveHit && (!curveLayer || curveLayer!=active))curveLayer=layer;
                if(curveLayer) {
                    for(auto layer:layers)if(layer!=curveLayer) {
                        auto& e=state->plotEditors[layer];e.curveHit.reset();
                        if(e.surface && ImGui::GetActiveID()==e.surface->inputId)ImGui::ClearActiveID();
                    }
                    if(curveLayer!=active)Attempt([&]{plot::PlotEdit edit;edit.kind=plot::PlotEditKind::SelectLayer;const auto result=ExecutePlotEdit(*doc.commands,doc.project,curveLayer,edit);if(!result)throw std::runtime_error(result.Error().technicalDetails);});
                }
            }
            // LAP-48: a right click on a curve selects it (keeping a selection it belongs to) and makes its layer active, like a left click;
            // the Graph actions menu then offers Group / Ungroup for it. One layer keeps the curve (the active one, else the topmost).
            if(ImGui::IsMouseClicked(1)) {
                pl::Id curveLayer=0;const auto active=pl::activeLayer(p,id);
                for(auto layer:layers)if(!state->plotEditors[layer].contextCurve.empty() && (!curveLayer || curveLayer!=active))curveLayer=layer;
                for(auto layer:layers)if(layer!=curveLayer)state->plotEditors[layer].contextCurve.clear();
                if(curveLayer) {
                    auto& e=state->plotEditors[curveLayer];
                    if(std::find(e.selected.begin(),e.selected.end(),e.contextCurve)==e.selected.end())e.Select(e.contextCurve,false);
                    if(curveLayer!=active)Attempt([&]{plot::PlotEdit edit;edit.kind=plot::PlotEditKind::SelectLayer;const auto result=ExecutePlotEdit(*doc.commands,doc.project,curveLayer,edit);if(!result)throw std::runtime_error(result.Error().technicalDetails);});
                }
            }
            ImGui::SetCursorScreenPos(origin);
            if(ImGui::BeginChild("##graph-object-overlay",size,ImGuiChildFlags_None,ImGuiWindowFlags_NoInputs|ImGuiWindowFlags_NoBackground|ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse|ImGuiWindowFlags_NoSavedSettings)) {
                for(auto layer:layers) {
                    ImGui::PushID(static_cast<int>(layer));auto& editor=state->plotEditors[layer];
                    auto metrics=paper.metrics;const auto& frame=std::get<pl::Layer>(p.object(layer).data).frame;metrics.physicalSizePt=std::array<float,2>{pagePt[0]*float(frame[2]),pagePt[1]*float(frame[3])};metrics.paperRectPx=editor.legendCanvas;
                    const auto& font=std::get<pl::Graph>(p.object(id).data);metrics.font=graphFonts[id].Asset();metrics.fontSizePt=float(font.fontSizePt);
                    if(metrics.font) {
                        ImGui::PushFont(graphFonts[id].Get(font.fontFamily,font.fontFile,font.fontWeight,metrics.ToPixels(float(font.fontSizePt)),font.fontFaceIndex),metrics.ToPixels(float(font.fontSizePt)));
                        plot::RenderCapturedPlotEditor("##graph",std::get<pl::Layer>(p.object(layer).data).spec,state->views[layer],editor,metrics);ImGui::PopFont();
                    }
                    ImGui::PopID();
                }
            }
            ImGui::EndChild();
            // LAP-44: a click on a drawn object makes its layer the active one (Origin) and is the only object selection of the graph,
            // so Delete, F2, Ctrl+C and the properties act on that object.
            if(ImGui::IsMouseClicked(0))for(auto layer:layers)if(const auto& e=state->plotEditors[layer];e.shapeDragging || (e.shapeSelected && e.shapeHovered)) {
                for(auto other:layers)if(other!=layer)state->plotEditors[other].shapeSelected.reset();
                if(pl::activeLayer(p,id)!=layer)Attempt([&]{plot::PlotEdit edit;edit.kind=plot::PlotEditKind::SelectLayer;const auto result=ExecutePlotEdit(*doc.commands,doc.project,layer,edit);if(!result)throw std::runtime_error(result.Error().technicalDetails);});
                break;
            }
            for(auto layer:layers)ApplyPlotEdits(id,layer);
            for(auto layer:layers) {
                auto& editor=state->plotEditors[layer];
                ConfigurePlotLayout(p,layer,editor,true);
                // OWN1210-33b: the active layer (also the only one) shows its handles while it is the selection, like an Origin layer click.
                editor.frameGesture.selected=pl::activeLayer(p,id)==layer && !editor.layerDeselected;
                const auto& sourceFrame=std::get<pl::Layer>(p.object(layer).data).frame;
                if(columnDrag) {
                    const ImVec2 a{origin.x+static_cast<float>(sourceFrame[0])*size.x,origin.y+static_cast<float>(1-sourceFrame[1]-sourceFrame[3])*size.y};
                    const ImVec2 b{a.x+static_cast<float>(sourceFrame[2])*size.x,a.y+static_cast<float>(sourceFrame[3])*size.y};
                    // OWN-27 / OWN1211_66: every layer shows a thin outline while a column is dragged; the receiving layer gets a fill and a thick outline.
                    ImGui::GetWindowDrawList()->AddRect(a,b,ImGui::GetColorU32(ImGuiCol_DragDropTarget,.6f),0,0,1);
                    if(layer==dropLayer) {
                        ImGui::GetWindowDrawList()->AddRectFilled(a,b,ImGui::GetColorU32(ImGuiCol_DragDropTarget,.15f));
                        ImGui::GetWindowDrawList()->AddRect(a,b,ImGui::GetColorU32(ImGuiCol_DragDropTarget),0,0,3);
                    }
                }
                if(!editor.dataRect)continue;
                const auto& r=*editor.dataRect;const auto& source=std::get<pl::Layer>(p.object(layer).data).frame;
                std::array<float,4> frame;std::copy(source.begin(),source.end(),frame.begin());
                ImGui::PushID(static_cast<int>(layer));
                const bool wasSelected=editor.frameGesture.selected;
                if(plot::RenderFrameHandles("##page-layer-handles",origin,size,{r[0],r[1]},{r[2],r[3]},frame,editor.frameGesture,editor.layoutLocked,!editor.pointReaderActive && !legendTarget && !captureInput && hoveredLayers.contains(layer))) {
                    plot::PlotEdit edit;edit.kind=plot::PlotEditKind::LayerFrame;edit.frame=editor.frameGesture.preview;
                    Attempt([&]{const auto result=ExecutePlotEdit(*doc.commands,doc.project,layer,edit);if(!result)throw std::runtime_error(result.Error().technicalDetails);});
                }
                if(!wasSelected && editor.frameGesture.selected) {
                    editor.layerDeselected=false;
                    plot::PlotEdit edit;edit.kind=plot::PlotEditKind::SelectLayer;
                    Attempt([&]{const auto result=ExecutePlotEdit(*doc.commands,doc.project,layer,edit);if(!result)throw std::runtime_error(result.Error().technicalDetails);});
                }
                ImGui::PopID();
            }
            if(columnDrag) {
                const ImRect graphView(stripOrigin,ImVec2(stripOrigin.x+stripArea.x,stripOrigin.y+stripArea.y));
                if(ImGui::BeginDragDropTargetCustom(graphView,ImGui::GetID("column-drop-graph"))) {
                    if(const auto* payload=ImGui::AcceptDragDropPayload("SST_PLOT_COLUMNS"))Attempt([&]{AcceptColumnDrop(*payload,pl::ColumnDropTarget::ExistingLayer,id,dropLayer);});
                    ImGui::EndDragDropTarget();
                }
                ImGui::SetTooltip("Add to Layer %td",std::find(layers.begin(),layers.end(),dropLayer)-layers.begin()+1);
            }
            ImGui::PushID(static_cast<int>(id));
            indicator.sidebarGadgets=[&]{SidebarGadgets(active);};
            plot::RenderPlotSidebar(curves.data(),curves.size(),view,indicator,stripOrigin,{available.x,std::max(1.f,available.y-stripBottom)},&std::get<pl::Layer>(p.object(active).data).spec);
            indicator.sidebarGadgets=nullptr;
            ImGui::PopID();ApplyPlotEdits(id,active);
            // OWN1211_66: non-modal notice after a drop put data outside a manual-axis layer (no dialog, Undo stays with the drop).
            if(rescaleNoticeLayer && std::find(layers.begin(),layers.end(),rescaleNoticeLayer)!=layers.end()) {
                ImGui::SetCursorScreenPos({stripOrigin.x+8,stripOrigin.y+stripArea.y-ImGui::GetFrameHeightWithSpacing()});
                ImGui::PushID("rescale-notice");
                ImGui::TextUnformatted("A significant portion of the new data lies outside the current axes limits.");ImGui::SameLine();
                if(ImGui::SmallButton("Rescale"))Attempt([&]{plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Rescale;state->plotEditors[rescaleNoticeLayer].pending.push_back(std::move(edit));rescaleNoticeLayer=0;});
                ImGui::SameLine();if(ImGui::SmallButton("Dismiss"))rescaleNoticeLayer=0;
                ImGui::PopID();
            }
            ToolsStrip(id,stripOrigin);PlotTypeStrip(id,stripOrigin,stripArea);
            ImGui::SetCursorScreenPos(stripOrigin);ImGui::Dummy(stripArea);
    }
    void WorkspacePanel::ApplyPlotEdits(pl::Id id,pl::Id layer) {
        auto& doc=*state->document;auto& p=*doc.project;const auto viewId=layer;
        auto& editor=state->plotEditors[layer];if(editor.pending.empty())return;
        auto& view=state->views.try_emplace(layer,std::get<pl::Layer>(p.object(layer).data).view).first->second;
            auto pending = std::move(editor.pending); editor.pending.clear();
            for (const auto& edit : pending) Attempt([&] {
                auto next = view;
                // OWN1210-47: without the axis snapshot, Undo of a zoom re-applies the stored viewport instead of keeping ImPlot's limits.
                if(edit.kind==plot::PlotEditKind::Rescale)next.axisState.reset();
                // The edit's undo snapshot carries the current view. setView keeps the layer revision: a revision-bumping write here made
                // Undo of the previous graph edit fail with "Operation conflicts with current object revision".
                p.setView(layer,std::move(next));
                doc.EditPlot(edit.sourceLayer?edit.sourceLayer:layer,edit,[owner=WeakRef<Session>(state),project=WeakRef<pl::Project>(doc.project),layer,target=edit.targetLayer,series=edit.series,moving=edit.kind==plot::PlotEditKind::Place || edit.kind==plot::PlotEditKind::Transfer] {
                    if(auto session=owner.lock();session && session->document->project==project.lock()) {
                        for(auto key:{layer,target})if(Exists(*session->document->project,key,5)) {
                            const auto reader=session->views[key].reader;
                            session->views[key]=std::get<pl::Layer>(session->document->project->object(key).data).view;
                            session->views[key].reader=reader;
                            session->views[key].visibility.clear();
                            if(moving)session->plotEditors[key].selected.clear();
                        }
                        if(moving)for(const auto& key:series) {
                            const auto id=std::stoull(key);if(!Exists(*session->document->project,id,6))continue;
                            const auto parent=session->document->project->object(id).parent;
                            auto& editor=session->plotEditors[parent];editor.Select(key,true);editor.layer=parent;
                        }
                    }
                });
            });
    }
    void WorkspacePanel::GraphLayer(pl::Id id,pl::Id layer,const plot::PreviewMetrics& metrics) {
        auto& doc=*state->document;auto& p=*doc.project;const auto viewId=layer;
        auto& editor=state->plotEditors[layer];
        ConfigurePlotLayout(p,layer,editor,true);editor.deferOverlay=true;
        RangeTools(layer);
        editor.previewSeries=[weak=WeakRef<pl::Project>(doc.project),layer]{
            std::vector<plot::SeriesEntryView> entries;const auto project=weak.lock();if(!project || !project->objects().contains(layer))return entries;
            for(auto id:project->children(layer)){auto entry=project->series(id);entry.id=project->object(id).name+"###"+std::to_string(id);entries.push_back(std::move(entry));}return entries;
        };
        const auto details=[&]{const auto plots=p.children(layer);if(editor.selected.empty() && !plots.empty())editor.Select(std::to_string(plots.front()),false);editor.details=true;};
            auto spec = std::get<pl::Layer>(p.object(layer).data).spec;
            auto plots = p.children(layer);
            bool stale = false;
            for (auto series : plots)
            {
                const auto &source = std::get<pl::Plot>(p.object(series).data);
                for (auto column : {source.x, source.y, source.z, source.yError, source.xError, source.xErrorPlus, source.yErrorPlus})
                    if (column)
                    {
                        const auto &info = p.recomputeInfo(column);
                        stale |= info.stale || info.state != pl::RecomputeState::Clean;
                    }
            }
            if (stale)
                ImGui::TextColored({1, .65f, .15f, 1}, "Stale results: waiting for recompute (see worksheet status)");
            std::vector<plot::SeriesEntryView> entries;
            for (std::size_t i = 0; i < plots.size(); ++i)
            {
                auto e = p.series(plots[i]);
                e.id = pl::legendLabel(p,plots[i]) + "###" + std::to_string(plots[i]);
                if (e.style.color[3] < 0)
                    e.style.color = plot::ScientificColor(i);
                if (e.style.lineWidthPt < 0)
                    e.style.lineWidthPt = 1;
                if (e.style.markerSizePt < 0)
                    e.style.markerSizePt = 4;
                if (e.style.errorCapPt < 0)
                    e.style.errorCapPt = 4;
                entries.push_back(e);
                if ((e.data.yError || e.data.xError) && e.kind != plot::SeriesKind::ErrorBars && e.kind != plot::SeriesKind::ErrorBand)
                {
                    auto error = e;
                    error.id = "##error" + std::to_string(plots[i]);
                    error.kind = plot::SeriesKind::ErrorBars;
                    error.style.legend = false;
                    entries.push_back(error);
                }
            }
            // Mapping stays by engine plot ID; overlays are preview only and excluded from snapshots.
            std::vector<pl::Id> entryPlots;
            for (auto series : plots)
            {
                entryPlots.push_back(series);
                if ((p.series(series).data.yError || p.series(series).data.xError) && p.series(series).kind != plot::SeriesKind::ErrorBars && p.series(series).kind != plot::SeriesKind::ErrorBand)
                    entryPlots.push_back(series);
            }
        auto [savedView,insertedView]=state->views.try_emplace(viewId,std::get<pl::Layer>(p.object(layer).data).view);
        auto& view=savedView->second;if(insertedView && view.viewport)view.fitted=true;
        if(!view.frame && !spec.manualFrame && !spec.legend.outside && spec.legend.position<plot::LegendPosition::OutsideRight && metrics.physicalSizePt) {
            // OWN-30: small FIXED margins (in graph-font units, constant in pixels) around the data frame; the plot absorbs every size change.
            // The earlier fixed page fractions (.12 .13 .80 .78) scaled with the window and bypassed the pixel margins of ImPlotRenderer.
            const float em=metrics.ToPixels(float(std::get<pl::Graph>(p.object(id).data).fontSizePt));
            const float pageW=std::max(1.f,metrics.ToPixels((*metrics.physicalSizePt)[0])),pageH=std::max(1.f,metrics.ToPixels((*metrics.physicalSizePt)[1]));
            // Opposite axes with tick labels (the default Origin look) need their label strip; without them a hair of margin is enough.
            const float left=std::min(pageW*.35f,em*5.f),right=std::min(pageW*.3f,em*(spec.right && spec.right->labelsVisible?4.5f:1.5f));
            const float bottom=std::min(pageH*.35f,em*4.f),top=std::min(pageH*.3f,em*(spec.top && spec.top->labelsVisible?2.5f:1.2f));
            spec.manualFrame=std::array<float,4>{left/pageW,bottom/pageH,1-(left+right)/pageW,1-(bottom+top)/pageH};
        }
            // LAP-48: a right click refreshes the layer/curve/group metadata too, for the Group / Ungroup items of the context menus.
            if(editor.details || ImGui::IsMouseClicked(1))editor.context=pl::describePlotDetails(p,layer);else editor.context.graph=0;
            const auto& page=std::get<pl::Graph>(p.object(id).data);
            editor.context.page={page.widthMm,page.heightMm,page.background};
            editor.undo=[history=doc.undo] {(void)history->Undo();};
            editor.redo=[history=doc.undo] {(void)history->Redo();};
            editor.workbook=[this](pl::Id sheet) {state->sheets.insert(sheet);state->selected=sheet;state->activate=sheet;};
            std::vector<std::pair<pl::Id, std::uint64_t>> sources;
            for (auto series : plots) {
                const auto& source = std::get<pl::Plot>(p.object(series).data);
                sources.emplace_back(series,static_cast<std::uint64_t>(source.kind));
                sources.emplace_back(series,std::bit_cast<std::uint64_t>(source.style.baseline));sources.emplace_back(series,std::bit_cast<std::uint64_t>(source.style.offsetX));sources.emplace_back(series,std::bit_cast<std::uint64_t>(source.style.offsetY));sources.emplace_back(series,source.style.histogramBins);sources.emplace_back(series,source.style.density);
                sources.emplace_back(series,static_cast<std::uint64_t>(source.style.histogramNormalization));
                sources.emplace_back(series,source.style.histogramRange.has_value());
                if(source.style.histogramRange)for(double value:*source.style.histogramRange)sources.emplace_back(series,std::bit_cast<std::uint64_t>(value));
                sources.emplace_back(series,source.style.histogramBinWidth.has_value());
                if(source.style.histogramBinWidth)sources.emplace_back(series,std::bit_cast<std::uint64_t>(*source.style.histogramBinWidth));
                sources.emplace_back(series,source.style.histogramEdges.size());
                for(double value:source.style.histogramEdges)sources.emplace_back(series,std::bit_cast<std::uint64_t>(value));
                for (auto column : {source.x, source.y, source.z, source.yError, source.xError, source.xErrorPlus, source.yErrorPlus, source.worksheet})
                    if (column) sources.emplace_back(column, p.object(column).revision);
            }
            auto [seen, first] = graphSources.try_emplace(viewId, sources);
            view.dataChanged = !first && seen->second != sources;
            view.dataRevision = p.revision();
            seen->second = std::move(sources);
            for (std::size_t i = 0; i < entries.size(); ++i)
            {
                const auto engineId = std::to_string(entryPlots[i]);
                if (view.visibility.contains(engineId))
                    view.visibility[entries[i].id] = view.visibility.at(engineId);
            }
            std::vector<std::vector<double>> highlightX(plots.size()), highlightY(plots.size());
            for (std::size_t i = 0; i < plots.size(); ++i)
            {
                auto e = p.series(plots[i]);if(plot::IsChart(e.kind) || plot::Is3D(e.kind) || plot::IsGrid(e.kind))continue;
                for (auto point : p.selectedPoints(plots[i]))
                {
                    highlightX[i].push_back(e.data.x[point]);
                    highlightY[i].push_back(e.data.y[point]);
                }
                if (!highlightX[i].empty())
                {
                    plot::SeriesEntryView h{"##selected" + std::to_string(plots[i]),
                                            {highlightX[i].data(), highlightY[i].data(), highlightX[i].size()}};
                    h.kind = plot::SeriesKind::Scatter;
                    h.style.color = {1, 0.6f, 0, 1};
                    h.style.marker = plot::Marker::Circle;
                    h.style.markerSizePt = 6;
                    h.style.legend = false;
                    h.visible = e.visible && (!view.visibility.contains(std::to_string(plots[i])) ||
                                              view.visibility.at(std::to_string(plots[i])));
                    entries.push_back(h);
                }
            }
            for(auto series:plots) {
                const auto& source=std::get<pl::Plot>(p.object(series).data);auto e=p.series(series);if(plot::IsChart(e.kind) || plot::Is3D(e.kind) || plot::IsGrid(e.kind))continue;
                auto& mask=maskPreviews[series];
                if(mask.owner.lock()!=doc.project || mask.revision!=p.revision()+1) {
                    mask.x.clear();mask.y.clear();
                    const auto& sx=std::get<pl::Column>(p.object(source.x ? source.x : source.y).data);const auto& sy=std::get<pl::Column>(p.object(source.y).data);
                    const auto& sheet=std::get<pl::Worksheet>(p.object(source.worksheet).data);
                    if(!sx.masks.empty() || !sy.masks.empty() || !sheet.masks.empty()) for(std::size_t r=0;r<e.data.count;++r) if(p.rowVisible(source.worksheet,r) && ((source.x && p.maskColor(source.x,r)) || p.maskColor(source.y,r))) {mask.x.push_back(e.data.x[r]);mask.y.push_back(e.data.y[r]);}
                    mask.owner=doc.project;mask.revision=p.revision()+1;
                }
                if(!mask.x.empty()) {
                    plot::SeriesEntryView overlay{"##masked"+std::to_string(series),{mask.x.data(),mask.y.data(),mask.x.size()}};
                    overlay.kind=plot::SeriesKind::Scatter;overlay.style.color=e.style.maskedColor;overlay.style.marker=plot::Marker::Cross;overlay.style.markerSizePt=6;overlay.style.legend=false;
                    overlay.visible=e.visible && (!view.visibility.contains(std::to_string(series)) || view.visibility.at(std::to_string(series)));entries.push_back(overlay);
                }
            }
            const auto layout=std::get<pl::Layer>(p.object(layer).data);
            if(layout.sharedX || layout.sharedY) {
                const auto linked=pl::resolveLayerView(p,layer,&state->views);view.viewport=linked.viewport;
                if(layout.sharedX){spec.x.range=std::array<double,2>{linked.viewport->minX,linked.viewport->maxX};spec.x.rescale=plot::RescaleMode::Fixed;}
                if(layout.sharedY){spec.y.range=std::array<double,2>{linked.viewport->minY,linked.viewport->maxY};spec.y.rescale=plot::RescaleMode::Fixed;}
            }
            std::vector<std::array<double,5>> insetX,insetY;insetX.reserve(p.children(id).size());insetY.reserve(p.children(id).size());
            for(auto child:p.children(id))if(std::get<pl::Layer>(p.object(child).data).insetOf==layer && std::none_of(entries.begin(),entries.end(),[](const auto& e){return plot::Is3D(e.kind) || plot::IsGrid(e.kind);})) {
                const auto zoom=pl::resolveLayerView(p,child,&state->views).viewport;if(!zoom)continue;
                insetX.push_back({zoom->minX,zoom->maxX,zoom->maxX,zoom->minX,zoom->minX});insetY.push_back({zoom->minY,zoom->minY,zoom->maxY,zoom->maxY,zoom->minY});
                plot::SeriesEntryView rectangle{"##inset"+std::to_string(child),{insetX.back().data(),insetY.back().data(),5}};rectangle.style.color={.2f,.2f,.2f,1};rectangle.style.legend=false;rectangle.style.lineStyle=plot::LineStyle::Dashed;entries.push_back(rectangle);
            }
            if (!view.fitted)
                spec.autoFit = plot::AutoFit::Once;
            auto publication = plot::PlotPreview{ImGui::GetContentRegionAvail(),metrics};
            publication.metrics.paperRectPx=editor.legendCanvas;
            editor.uiFontSize = ImGui::GetStyle().FontSizeBase;
            editor.keyboardShortcuts = !keymapRegistered;
            editor.leftDragPans = false; // LAP-39: Origin Pointer; the Pan tool or the middle button pans
            BindGraphExport(editor,WorkspaceExportSource(state,id));
            const auto& graphFont=std::get<pl::Graph>(p.object(id).data);
            const float graphFontPx=publication.metrics.ToPixels(float(graphFont.fontSizePt));
            editor.legendFont=[this,layer,family=graphFont.fontFamily](const std::string& requested,bool,float pixels){return legendFonts[layer].Get(requested.empty()?family:requested,"",400,pixels);};
            ImFont* resolvedFont=nullptr;
            try {resolvedFont=graphFonts[id].Get(graphFont.fontFamily,graphFont.fontFile,graphFont.fontWeight,graphFontPx,graphFont.fontFaceIndex);publication.metrics.font=graphFonts[id].Asset();publication.metrics.fontSizePt=float(graphFont.fontSizePt);}
            catch(const std::exception& e){ImGui::TextWrapped("Graph font unavailable: %s",e.what());return;}
            ImGui::PushFont(resolvedFont,graphFontPx);
            spec.customAxes = true;
            const auto sourceEntryCount=entries.size();
            plot::AppendCurveFills(entries);
            const auto fillEntryCount=entries.size()-sourceEntryCount;
            for(std::size_t i=0;i<fillEntryCount;++i) {
                const auto source=entries[i].id.substr(7);
                if(const auto visible=view.visibility.find(source);visible!=view.visibility.end())view.visibility[entries[i].id]=visible->second;
            }
            auto colorbars=pl::groupColorbarOverlays(p,layer);
            const auto readerLayer=doc.ReaderLayer(id);
            editor.pointReaderActive=readerLayer && state->views.at(readerLayer).reader.enabled;
            editor.tool=readerLayer==layer?state->views.at(readerLayer).reader.tool:plot::PlotTool::Pointer;
            editor.endTool=[doc=state->document]{doc->EndReader();};
            editor.pointPickFilter=[&](std::size_t entry,std::size_t row) {
                if(entry<fillEntryCount || entry-fillEntryCount>=entryPlots.size())return false;
                const auto& curve=std::get<pl::Plot>(p.object(entryPlots[entry-fillEntryCount]).data);
                return p.rowVisible(curve.worksheet,row) && !(curve.x && p.maskColor(curve.x,row)) && !p.maskColor(curve.y,row);
            };
            plot::RenderPlot("##graph", spec, entries.data(), entries.size(), view, publication.metrics, publication.size, &editor,[&] {
                if(!editor.pointReaderActive)RangeOverlay(layer,publication.metrics);
                ReaderOverlay(layer);
                if(colorbars.empty())return;
                auto scene=plot::CurrentPlotScene(spec,publication.metrics);scene.overlays=std::move(colorbars);
                plot::PaintCurrentScene(scene,publication.metrics,PlotGeometry::Overlays);
            });
            ImGui::PopFont();
            if (auto* rendered = ImPlot::GetPlot("##graph"); rendered && rendered->PlotRect.Contains(ImGui::GetMousePos()) && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseReleased(1) && !ImGui::IsMouseDragPastThreshold(1) && !plot::IsPlotLegendHovered(editor)) ImGui::OpenPopup("Graph actions");
            if (ImGui::BeginPopup("Graph actions")) {
                // LAP-48 (Origin): Group / Ungroup of the right-clicked curve, else of this layer; Group opens Plot Details on the Group tab.
                pl::Id groupLayer=layer;std::uint64_t groupCurve=0;
                for(auto other:p.children(id))if(const auto found=state->plotEditors.find(other);found!=state->plotEditors.end() && !found->second.contextCurve.empty())
                    try{groupCurve=std::stoull(found->second.contextCurve);groupLayer=other;}catch(const std::logic_error&){}
                plot::RenderCurveGroupMenu(state->plotEditors[groupLayer],groupLayer,groupCurve);ImGui::Separator();
                editor.contextAxis.reset();plot::RenderGridMenu(spec,editor);
                plot::RenderAnnotationMenu(spec,editor);
                // Owner 12-10 #40: quick analysis as gadgets (ROI + live result); X range stays a separate tool below.
                if(ImGui::BeginMenu("Gadgets")){if(ImGui::MenuItem("Fit"))Attempt([&]{AddGadget(layer);});ImGui::EndMenu();}
                if(ImGui::MenuItem("Data Reader",nullptr,editor.pointReaderActive))Attempt([&]{
                    const auto owner=readerLayer?readerLayer:layer;auto& reader=state->views.at(owner).reader;
                    doc.ReaderMode(owner,!reader.enabled,reader.cursor,reader.linkedX);
                });
                if(ImGui::MenuItem("Add X range"))Attempt([&]{AddRange(layer,false);});
                if(ImGui::MenuItem("Export Graph..."))OpenGraphExport(WorkspaceExportSource(state,id));
                if(ImGui::MenuItem("Copy graph to clipboard"))OpenGraphExport(WorkspaceExportSource(state,id),true);
                if (ImGui::MenuItem("Add Plot to Layer...")) BeginGraphDialog(id);
                if(ImGui::MenuItem("Layers / inset..."))layerPopupGraph=id;
                if(ImGui::MenuItem("Series / errors..."))errorPopupGraph=id;
                if (ImGui::MenuItem("Layer Contents...")) BeginGraphDialog(id);
                if (ImGui::MenuItem("Plot Details", "F2")) details();
                if (ImGui::MenuItem("Legend properties")) editor.legendDialog = true;
                if (ImGui::BeginMenu("Axes")) {
                    const char* sides[] = {"Bottom", "Left", "Top", "Right"};
                    for (int side = 0; side < 4; ++side) if (ImGui::MenuItem(sides[side])) editor.axisDialog = static_cast<plot::AxisSide>(side);
                    ImGui::EndMenu();
                }
                ImGui::EndPopup();
            }
            editor.pointPickFilter={};
            if(auto* rendered=ImPlot::GetPlot("##graph")) {
                auto& gesture=viewGestures[layer];const auto& io=ImGui::GetIO();
                // A view gesture is a wheel or a press that started on this plot; a drag-and-drop passing over it (column to graph) is not,
                // otherwise the drop's auto-fit lands as an extra Rescale undo step.
                bool pressedHere=false;for(int button=0;button<ImGuiMouseButton_COUNT;++button)pressedHere|=io.MouseDown[button] && rendered->FrameRect.Contains(io.MouseClickedPos[button]);
                const bool input=rendered->FrameRect.Contains(io.MousePos) && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)
                    && !ImGui::GetDragDropPayload() && (io.MouseWheel!=0 || io.MouseWheelH!=0 || pressedHere);
                if(input){if(!gesture.active)gesture.before=gesture.stable;gesture.active=true;gesture.last=ImGui::GetTime();}
                else if(gesture.active && !ImGui::IsAnyMouseDown() && ImGui::GetTime()-gesture.last>.4) {
                    gesture.active=false; // ponytail: 0.4 s idle closes a wheel burst; slower scrolling makes several undo steps.
                    if(editor.tool==plot::PlotTool::Pointer && editor.pending.empty() && gesture.before && view.viewport && !(*gesture.before==*view.viewport)) {
                        plot::PlotEdit edit;edit.kind=plot::PlotEditKind::Rescale;edit.bounds=*view.viewport;
                        view.viewport=gesture.before; // the undo snapshot keeps the view before the gesture
                        editor.pending.push_back(std::move(edit));
                    }
                }
                if(!gesture.active)gesture.stable=view.viewport;
            }
            ApplyPlotEdits(id,layer);
            for (std::size_t i = 0; i < entryPlots.size(); ++i)
                if (entries[i+fillEntryCount].kind != plot::SeriesKind::ErrorBars || entries[i+fillEntryCount].style.legend)
                    if (view.visibility.contains(entries[i+fillEntryCount].id))
                        view.visibility[std::to_string(entryPlots[i])] = view.visibility[entries[i+fillEntryCount].id];
            if (view.picked && view.picked->series>=fillEntryCount && view.picked->series-fillEntryCount < entryPlots.size())
                Attempt(
                    [&]
                    {
                        const auto series = entryPlots[view.picked->series-fillEntryCount];
                        editor.Select(std::to_string(series),false);editor.detailsLevel=2;editor.detailsNode=series;
                        const auto &source = std::get<pl::Plot>(p.object(series).data);
                        const auto& rows=std::get<pl::Worksheet>(p.object(source.worksheet).data).rows;
                        const auto owner=readerLayer?readerLayer:layer;
                        auto& reader=state->views.at(owner).reader;
                        doc.ReaderPick(owner,series,rows.at(view.picked->point),reader.cursor,!editor.pointReaderActive && ImGui::GetIO().KeyShift);
                        state->sheets.insert(source.worksheet);
                    });
    }
    void WorkspacePanel::BeginInsert(pl::Id sheet,bool rows) {
        insertSheet=sheet;insertRows=rows;insertCount=1;insertAfter=true;
    }
    // kbvs2 / LAP-47: explorer items are the Folder Contents selection, else the folder selected in the tree.
    std::vector<pl::Id> WorkspacePanel::ItemSelection() const {
        const auto& p=*state->document->project;
        if(!contentsSelection.empty())return {contentsSelection.begin(),contentsSelection.end()};
        if(explorerFocused && Exists(p,state->selected,0) && state->selected!=p.root())return {state->selected};
        return {};
    }
    // Window level = the active book, graph or note (a sheet stands for its book).
    pl::Id WorkspacePanel::ActiveWindow() const {
        const auto& p=*state->document->project;
        if(Exists(p,state->selected,1) || Exists(p,state->selected,4) || Exists(p,state->selected,8))return state->selected;
        if(const auto sheet=CurrentSheet())return p.object(sheet).parent;
        return 0;
    }
    void WorkspacePanel::CopyWindows(std::vector<pl::Id> ids) {
        if(ids.empty())throw std::invalid_argument("Select a window or Project Explorer item first.");
        windowClipboard=std::move(ids);shapeClipboard.reset();
        state->status="Copied "+std::to_string(windowClipboard.size())+(windowClipboard.size()==1?" item":" items")+"; Ctrl+V pastes a copy.";
    }
    void WorkspacePanel::ShowCreated(const std::vector<pl::Id>& created) {
        const auto& p=*state->document->project;
        state->status="Created "+std::to_string(created.size())+(created.size()==1?" copy.":" copies.");
        // Explorer lists and their context menus select the copies; a window-level duplicate opens the new window.
        if(contentsFocused || explorerFocused || ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId)) {contentsSelection={created.begin(),created.end()};if(!created.empty())state->selected=created.back();return;}
        for(auto id:created)if(!Exists(p,id,0))state->Show(id);
    }
    void WorkspacePanel::PasteWindows(pl::Id folder) {
        if(windowClipboard.empty())throw std::invalid_argument("Copy a window or Project Explorer item first (Ctrl+C).");
        ShowCreated(state->document->DuplicateObjects(windowClipboard,folder));
    }
    void WorkspacePanel::DuplicateWindows(const std::vector<pl::Id>& ids) {
        if(ids.empty())throw std::invalid_argument("Select a window or Project Explorer item first.");
        ShowCreated(state->document->DuplicateObjects(ids));
    }
    void WorkspacePanel::AddColumnNow(pl::Id sheet) {
        if(!sheet)throw std::invalid_argument("Activate a worksheet first.");
        state->document->WorksheetCommand(pl::WorksheetInsert{sheet,1,false,0});
    }
    void WorkspacePanel::Dialogs()
    {
        SyncProject();
        auto &doc = *state->document;
        const auto dialogProject = doc.project;
        auto &p = *dialogProject;
        PasteSpecialControls();
        if(insertSheet && !Exists(p,insertSheet,2))insertSheet=0;
        const char* insertTitle=insertRows?"Add rows":"Add columns";
        if(insertSheet && !ImGui::IsPopupOpen(insertTitle)) ImGui::OpenPopup(insertTitle);
        ImGui::SetNextWindowSize({330,0},ImGuiCond_Appearing);
        if(ImGui::BeginPopupModal(insertTitle,nullptr,ImGuiWindowFlags_AlwaysAutoResize)) {
            sst::ui::widgets::Int("Count",&insertCount,1,1,10000,"Number to insert (1..10000); Ctrl+click for exact typing.");
            int position=insertAfter?0:1;
            if(sst::ui::widgets::Combo("Insert",&position,"After selection\0At end\0"))insertAfter=position==0;
            const bool enter=ImGui::IsKeyPressed(ImGuiKey_Enter) && !ImGui::GetIO().KeyCtrl;
            if(ImGui::Button("OK") || enter) {
                Attempt([&] {
                    const auto& v=sheetViews[insertSheet];pl::Id after=0;
                    if(insertAfter) {
                        if(insertRows) {const auto& selection=p.selection();if(selection.worksheet==insertSheet && !selection.rows.empty())after=selection.rows.back();}
                        else {for(auto id:p.children(insertSheet))if(v.columns.contains(id))after=id;}
                    }
                    doc.WorksheetCommand(pl::WorksheetInsert{insertSheet,static_cast<std::size_t>(insertCount),insertRows,after});
                    insertSheet=0;ImGui::CloseCurrentPopup();
                });
            }
            ImGui::SameLine();if(ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)){insertSheet=0;ImGui::CloseCurrentPopup();}
            ImGui::EndPopup();
        }
        if (helpDialog) ImGui::OpenPopup("PlotLab Help");
        if (ImGui::BeginPopupModal("PlotLab Help", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted("PlotLab - Semiconductor Studio\nCreate a workbook from the Project Explorer context menu.\nSelect columns, then choose Plot > Line / Scatter / Line + Symbol / Column.\nCtrl+Q: Set Column Values; F4: Properties; Ctrl+D: Add New Column; Ctrl+Alt+D: Add New Columns...\nF2: Plot Details; Ctrl+R: Rescale; double-click an axis to edit it.\nCtrl+click a numeric control for exact entry.");
            if (ImGui::Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape)) { helpDialog = false; ImGui::CloseCurrentPopup(); }
            ImGui::EndPopup();
        }
        if (operationsSheet && Exists(p, operationsSheet, 2)) {
            ImGui::SetNextWindowSize({620, 530}, ImGuiCond_Appearing);
            ImGui::OpenPopup("Worksheet operations");
        }
        if (ImGui::BeginPopupModal("Worksheet operations", nullptr, ImGuiWindowFlags_NoSavedSettings)) {
            if (Exists(p, operationsSheet, 2)) DataOperations(operationsSheet);
            if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) { operationsSheet = 0; ImGui::CloseCurrentPopup(); }
            ImGui::EndPopup();
        }
        if (state->pending != FileAction::None)
            ImGui::OpenPopup("Unsaved changes");
        if (ImGui::BeginPopupModal("Unsaved changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::TextUnformatted("Save project changes before continuing?");
            if (ImGui::Button("Save and continue"))
                Attempt(
                    [&]
                    {
                        if (state->Save())
                        {
                            state->CompleteFile();
                            ImGui::CloseCurrentPopup();
                        }
                    });
            ImGui::SameLine();
            if (ImGui::Button("Discard"))
                Attempt(
                    [&]
                    {
                        state->CompleteFile();
                        ImGui::CloseCurrentPopup();
                    });
            ImGui::SameLine();
            if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape))
            {
                state->pending = FileAction::None;
                ImGui::CloseCurrentPopup();
            }
            ImGui::TextWrapped("%s", state->status.c_str());
            ImGui::EndPopup();
        }
        if (doc.project != dialogProject) { SyncProject(); return; }
        if (rename)
            ImGui::OpenPopup("Rename object");
        if (ImGui::BeginPopupModal("Rename object", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            sst::ui::widgets::Text("Name", &name);
            if (ImGui::Button("Apply"))
                Attempt(
                    [&]
                    {
                        doc.Rename(rename, name);
                        rename = 0;
                        ImGui::CloseCurrentPopup();
                    });
            ImGui::SameLine();
            if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape))
            {
                rename = 0;
                ImGui::CloseCurrentPopup();
            }
            ImGui::TextWrapped("%s", state->status.c_str());
            ImGui::EndPopup();
        }
        if (remove)
            ImGui::OpenPopup("Confirm deletion");
        if (ImGui::BeginPopupModal("Confirm deletion", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::TextUnformatted("Delete these objects and dependents? Undo restores them.");
            std::set<pl::Id> deletion;
            for(auto selected:removeColumns.empty()?std::vector<pl::Id>{remove}:removeColumns)if(p.objects().contains(selected)) {
                const auto ids=doc.RemovalIds(selected);deletion.insert(ids.begin(),ids.end());
            }
            ImGui::Text("%zu objects, including dependents",deletion.size());
            const std::vector<pl::Id> listed(deletion.begin(),deletion.end());
            ImGui::BeginChild("Deletion list",{480,std::min(240.f,std::max(32.f,listed.size()*ImGui::GetTextLineHeightWithSpacing()))},ImGuiChildFlags_Borders);
            ImGuiListClipper clipper;clipper.Begin(static_cast<int>(listed.size()));
            while(clipper.Step())for(int i=clipper.DisplayStart;i<clipper.DisplayEnd;++i) {
                const auto id=listed[i];ImGui::BulletText("%s [ID %llu]",p.object(id).name.c_str(),static_cast<unsigned long long>(id));
            }
            ImGui::EndChild();
            if (ImGui::Button("Delete all listed"))
                Attempt(
                    [&]
                    {
                        doc.DeleteObjects(removeColumns.empty()?std::vector<pl::Id>{remove}:removeColumns);
                        removeColumns.clear();
                        remove = 0;
                        ImGui::CloseCurrentPopup();
                    });
            ImGui::SameLine();
            if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape))
            {
                remove = 0;removeColumns.clear();
                ImGui::CloseCurrentPopup();
            }
            ImGui::TextWrapped("%s", state->status.c_str());
            ImGui::EndPopup();
        }
        if(copySource && !Exists(p,copySource,2))copySource=0;
        if(copySource)ImGui::OpenPopup("Copy Columns to");
        if(ImGui::BeginPopupModal("Copy Columns to",nullptr,ImGuiWindowFlags_AlwaysAutoResize)) {
            if(sst::ui::widgets::BeginCombo("Destination",copyDestination?p.object(copyDestination).name.c_str():"New worksheet")) {
                if(ImGui::Selectable("New worksheet",!copyDestination))copyDestination=0;
                for(const auto& [id,o]:p.objects())if(std::holds_alternative<pl::Worksheet>(o->data)) {
                    const auto label=p.object(o->parent).name+" / "+o->name+"##"+std::to_string(id);
                    if(ImGui::Selectable(label.c_str(),copyDestination==id))copyDestination=id;
                }
                sst::ui::widgets::EndCombo();
            }
            if(!copyDestination)sst::ui::widgets::Text("Worksheet name",&copyName);
            ImGui::TextWrapped("Copies values and metadata; formulas become independent values. Destination rows grow without clearing existing data.");
            if(ImGui::Button("Copy"))Attempt([&]{
                auto group=doc.undo->ScopedGroup("Copy Columns to");
                try {
                    auto target=copyDestination;
                    if(!target){if(copyName.empty())throw std::invalid_argument("Enter a worksheet name");target=doc.Create(p.object(copySource).parent,2,copyName);}
                    pl::ColumnBatch request;request.worksheet=copySource;request.columns=copyColumns;request.action=pl::ColumnBatchAction::Copy;request.destinationWorksheet=target;
                    doc.WorksheetCommand(std::move(request));const auto result=group.Commit();if(!result)throw std::runtime_error(result.Error().technicalDetails);
                    state->Show(target);copySource=0;ImGui::CloseCurrentPopup();
                } catch(...) {(void)group.Cancel();throw;}
            });
            ImGui::SameLine();if(ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)){copySource=0;ImGui::CloseCurrentPopup();}
            ImGui::TextWrapped("%s",state->status.c_str());ImGui::EndPopup();
        }
        if (metadata && !Exists(p, metadata, 3)) metadata = 0;
        const char* columnDialog = valuesDialog ? "Set Values" : formatOnly ? "Format Cells" : "Column Properties";
        if (metadata) {
            ImGui::SetNextWindowSize(valuesDialog ? ImVec2(640, 520) : ImVec2(600, 280), ImGuiCond_Appearing);
            ImGui::SetNextWindowSizeConstraints({560, 260}, {1100, std::max(400.0f, ImGui::GetMainViewport()->WorkSize.y - 40)});
            if(!valuesDialog)ImGui::OpenPopup(columnDialog);
        }
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImGui::GetStyleColorVec4(ImGuiCol_TableHeaderBg));
        bool formulaOpen=true;const bool formulaWindow=valuesDialog && metadata;
        {
        plot::CompactStyle columnStyle(valuesDialog?"Before Formula Scripts (Python)":"Plot designation");
        const bool columnOpen=valuesDialog ? metadata && ImGui::Begin(columnDialog,&formulaOpen,ImGuiWindowFlags_NoSavedSettings) : ImGui::BeginPopupModal(columnDialog,nullptr,ImGuiWindowFlags_NoSavedSettings);
        if (columnOpen) {
            const auto current = p.objects().at(metadata);
            const auto columns = p.children(current->parent);
            ImGui::Text("%s / %s (%zu selected)", p.object(current->parent).name.c_str(), current->name.c_str(),metadataColumns.size());
            const auto close = [&] {
                if(valuesDialog) {
                    doc.CancelPython(previewJob);doc.CancelPython(formulaCode.completionJob);
                    previewJob=0;previewDue=0;formulaCode.completionJob=0;formulaCode.completionDue=0;
                }
                metadata = 0; if(!valuesDialog)ImGui::CloseCurrentPopup();
            };
            if (valuesDialog) {
                const auto& info = p.recomputeInfo(metadata);
                const char* states[] = {"Clean", "Dirty", "Running", "Failed", "Blocked"};
                ImGui::Text("Result: %s%s", states[static_cast<int>(info.state)], info.stale ? " (previous values retained)" : "");
                if (!info.diagnostic.empty()) ImGui::TextWrapped("%s", info.diagnostic.c_str());
                else if(info.state==pl::RecomputeState::Dirty)ImGui::TextWrapped("Waiting for recalculation. Use Recalculate now if automatic calculation is disabled.");
                sst::ui::widgets::Combo("Language",&formulaMode,"Origin col(A)\0Python\0");
                if(formulaMode)PythonFormulaEditor(metadata);
                else CodeEditor("Column formula",formula,formulaCode,current->parent,110);
                if (sst::ui::widgets::BeginCombo("Functions", "Insert function / reference")) {
                    for (const auto* function : {"abs()", "sqrt()", "exp()", "ln()", "log10()", "sin()", "cos()", "tan()", "asin()", "acos()", "atan()", "pow()", "pi", "min()", "max()", "mean()", "sum()", "std()", "diff()", "integ()", "smooth()", "interp()", "ifelse()", "i", "nrows"})
                        if (ImGui::Selectable(function)) formula += function;
                    ImGui::Separator();
                    for (auto column : columns) if (std::get<pl::Column>(p.object(column).data).values().index() == 0) {
                        const auto reference = "col(" + p.object(column).name + ")";
                        if (ImGui::Selectable(reference.c_str())) formula += reference;
                    }
                    sst::ui::widgets::EndCombo();
                }
                sst::ui::widgets::Int("Row (i) From", &rowFrom, 1, 1, 1000000000);
                sst::ui::widgets::Int("Row (i) To (0 = last)", &rowTo, 1, 0, 1000000000);
                sst::ui::widgets::Combo("Recalculate", &recalculate, "None\0Auto\0Manual\0");
                sst::ui::widgets::Checkbox("Exclude filtered rows", &excludeFiltered);
                if(!formulaMode) {
                    if(!beforeScriptEditor)beforeScriptEditor=std::make_unique<sst::ui::CodeEditor>(sst::ui::HistoryMode::Local,sst::ui::CodeLanguage::Python);
                    sst::ui::widgets::CodeText("Before Formula Scripts (Python)", &beforeScript, *beforeScriptEditor, {-1, 80});
                    ImGui::TextDisabled("Scalar assignments; col(stable_id), mean/sum/min/max. No imports or I/O.");
                }
                if (previewLibrary) { ImGui::SetNextItemOpen(true); previewLibrary = false; }
                if (ImGui::TreeNode("Function library / references")) {
                    ImGui::TextWrapped("col(A), col(\"Long Name\"), [Book]Sheet!col(A), col(B)[T], wcol(1). i starts at 1.\n+ - * / ^ > >= < <= == !=; ifelse(condition,a,b). diff(y[,0 forward / 1 central]); integ(y); smooth(y[,0 average / 1 SG quadratic]).");
                    for (auto column : columns) ImGui::BulletText("%s: col(%llu)", p.object(column).name.c_str(), static_cast<unsigned long long>(column));
                    ImGui::TreePop();
                }
                const auto apply = [&] {
                    if (rowFrom < 1 || rowTo < 0 || (rowTo && rowTo < rowFrom)) throw std::invalid_argument("Row range must start at 1 or later and end at or after From.");
                    if(formulaMode){StartPythonFormula(metadata,formula,false);return;}
                    pl::Formula definition; definition.expression = formula; definition.rowFrom = rowFrom; definition.rowTo = rowTo;
                    definition.beforeScript = beforeScript; definition.excludeFiltered = excludeFiltered;
                    definition.excludeMasked = true; definition.recalculate = static_cast<pl::RecalculateMode>(recalculate);
                    auto group=doc.undo->ScopedGroup("Set Column Values");
                    try {for(auto id:metadataColumns)doc.SetColumnValues(id,definition);const auto result=group.Commit();if(!result)throw std::runtime_error(result.Error().technicalDetails);}
                    catch(...) {(void)group.Cancel();throw;}
                };
                if (ImGui::Button("OK") || sst::ui::widgets::DialogAcceptShortcut()) Attempt([&] { apply(); close(); });
                ImGui::SameLine(); if (ImGui::Button("Apply")) Attempt(apply);
                ImGui::SameLine(); if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) close();
                ImGui::SameLine(); if (ImGui::Button("Recalculate now")) Attempt([&]{doc.Recalculate();});
                ImGui::SameLine();
                ImGui::BeginDisabled(!std::get<pl::Column>(current->data).formula.has_value());
                if (ImGui::Button("Detach formula")) Attempt([&] { doc.Execute(p.detach(metadata)); });
                ImGui::EndDisabled();
            } else {
                if(!formatOnly && metadataColumns.size()==1)sst::ui::widgets::Text("Short Name", &name);
                if(!formatOnly) {
                sst::ui::widgets::Text("Long Name", &longName);
                sst::ui::widgets::Text("Units", &units);
                sst::ui::widgets::Text("Comments", &comments);
                sst::ui::widgets::Combo("Plot Designation", &role, "None\0X\0Y\0Z\0yErr\0Label\0xErr\0Disregard\0");
                }
                sst::ui::widgets::Combo("Format", &displayMode, "Numeric: General\0Numeric: Decimal\0Numeric: Significant digits\0Numeric: Scientific\0Numeric: Engineering (SI)\0Text\0Date/time (Unix seconds, UTC)\0Categorical\0");
                sst::ui::widgets::SliderInt("Display digits", &displayDigits, displayMode == 2 ? 1 : 0, 17);
                const auto apply = [&] {
                    auto group=doc.undo->ScopedGroup("Column Properties");
                    try {
                        pl::ColumnSettings settings;settings.display=pl::DisplayFormat{static_cast<pl::DisplayMode>(displayMode),static_cast<unsigned>(displayDigits)};
                        if(!formatOnly){settings.longName=longName;settings.units=units;settings.comments=comments;settings.role=static_cast<pl::Role>(role);}
                        ApplyColumnSettings(metadataColumns,settings);
                        if(!formatOnly && metadataColumns.size()==1 && p.object(metadata).name!=name)doc.Rename(metadata,name);
                        const auto result=group.Commit();if(!result)throw std::runtime_error(result.Error().technicalDetails);
                    } catch(...) {(void)group.Cancel();throw;}

                };
                const auto at = std::find(columns.begin(), columns.end(), metadata);
                ImGui::BeginDisabled(metadataColumns.size()>1 || at == columns.begin());
                if (ImGui::Button("Previous")) Attempt([&] { apply(); EditColumn(*(at - 1)); });
                ImGui::EndDisabled(); ImGui::SameLine(); ImGui::BeginDisabled(metadataColumns.size()>1 || at + 1 == columns.end());
                if (ImGui::Button("Next")) Attempt([&] { apply(); EditColumn(*(at + 1)); });
                ImGui::EndDisabled(); ImGui::SameLine();
                if (ImGui::Button("OK")) Attempt([&] { apply(); close(); });
                ImGui::SameLine(); if (ImGui::Button("Apply")) Attempt(apply);
                ImGui::SameLine(); if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) close();
            }
            ImGui::TextWrapped("%s", state->status.c_str());
            if(!valuesDialog && ImGui::IsMouseClicked(0) && !ImGui::GetCurrentWindow()->Rect().Contains(ImGui::GetMousePos()))close();
            if(!valuesDialog)ImGui::EndPopup();
        }
        if(formulaWindow) {ImGui::End();if(!formulaOpen)metadata=0;}
        }
        ImGui::PopStyleColor(); ImGui::PopStyleVar();
        if (graphDialog) {
            ImGui::SetNextWindowSize({840, 550}, ImGuiCond_Appearing);
            ImGui::SetNextWindowSizeConstraints({680, 420}, {1400, 1000});
            ImGui::OpenPopup("Layer Contents");
        }
        if (ImGui::BeginPopupModal("Layer Contents", nullptr, ImGuiWindowFlags_NoSavedSettings)) {
            if (targetGraph && !Exists(p, targetGraph, 4)) { targetGraph = 0; plottedSeries.clear(); }
            ImGui::TextUnformatted(targetGraph ? p.object(targetGraph).name.c_str() : "New graph");
            const auto label = Exists(p, sheetChoice, 2) ? p.object(sheetChoice).name : "Choose worksheet";
            if (sst::ui::widgets::BeginCombo("Worksheet", label.c_str())) {
                for (const auto& [id, o] : p.objects()) if (std::holds_alternative<pl::Worksheet>(o->data)) {
                    const auto text = p.object(o->parent).name + "." + o->name + " [" + std::to_string(id) + "]";
                    if (ImGui::Selectable(text.c_str(), sheetChoice == id)) { sheetChoice = id; xChoice = errorChoice = 0; availableColumns.clear(); }
                }
                sst::ui::widgets::EndCombo();
            }
            ColumnPicker("X", p, sheetChoice, xChoice, true, targetGraph ? "Row numbers" : "Automatic (designation / row numbers)");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("None uses the nearest designated X column, or row numbers.");
            ColumnPicker("yErr", p, sheetChoice, errorChoice, true);
            if(pendingColumnPlot)ColumnMappingControls();
            sst::ui::widgets::Combo("Plot type", &plotType, "Line\0Scatter\0Line + Symbol\0Column\0Horizontal bar\0Stacked column\0" "100% column\0Stacked bar\0" "100% bar\0Histogram\0Box\0Filled area\0Waterfall\0Error band\0");
            if (ImGui::BeginTable("Contents", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV)) {
                ImGui::TableNextColumn(); ImGui::TextUnformatted("Available columns");
                ImGui::BeginChild("Available", {0, std::max(100.0f, ImGui::GetContentRegionAvail().y - 95)}, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
                if (Exists(p, sheetChoice, 2)) for (auto column : p.children(sheetChoice)) {
                    const auto& o = p.object(column); const auto& c = std::get<pl::Column>(o.data);
                    if (c.values().index() != 0 || c.role == pl::Role::X || c.role == pl::Role::YError || c.role == pl::Role::XError || c.role == pl::Role::Label || c.role == pl::Role::Disregard) continue;
                    const auto text = o.name + (c.longName.empty() ? "" : " â€” " + c.longName) + "##" + std::to_string(column);
                    if (ImGui::Selectable(text.c_str(), availableColumns.contains(column))) {
                        if (!availableColumns.erase(column)) availableColumns.insert(column);
                    }
                }
                ImGui::EndChild();
                ImGui::BeginDisabled(availableColumns.empty());
                if (ImGui::Button("Add Plot to Layer >>")) Attempt([&] { AddAvailablePlots(); });
                ImGui::EndDisabled();
                ImGui::TableNextColumn(); ImGui::TextUnformatted(targetGraph?p.object(pl::activeLayer(p,targetGraph)).name.c_str():"New layer");
                ImGui::BeginChild("Plotted", {0, std::max(100.0f, ImGui::GetContentRegionAvail().y - 95)}, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
                if (targetGraph) for (auto series : p.children(p.children(targetGraph).front())) {
                    const auto& o = p.object(series); const auto& source = std::get<pl::Plot>(o.data);
                    const auto x = source.x ? p.object(source.x).name + "(X)" : "Row numbers";
                    const auto text = p.object(source.worksheet).name + "!" + x + ", " + o.name + "##" + std::to_string(series);
                    if (ImGui::Selectable(text.c_str(), plottedSeries.contains(series))) {
                        if (!plottedSeries.erase(series)) plottedSeries.insert(series);
                    }
                }
                ImGui::EndChild();
                ImGui::BeginDisabled(plottedSeries.empty());
                if (ImGui::Button("<< Remove")) Attempt([&] {
                    doc.Execute(p.change("Remove plots from layer", {}, {plottedSeries.begin(), plottedSeries.end()}));
                    plottedSeries.clear();
                });
                ImGui::EndDisabled(); ImGui::EndTable();
            }
            if (ImGui::Button("OK")) Attempt([&] {
                if (!availableColumns.empty()) AddAvailablePlots();
                graphDialog = false; ImGui::CloseCurrentPopup();
            });
            ImGui::SameLine();
            if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) { graphDialog = false; ImGui::CloseCurrentPopup(); }
            ImGui::TextWrapped("%s", state->status.c_str());
            ImGui::EndPopup();
        }
        if(state->importPanel)state->importPanel->Render();
        if(exportGraph) {
            const auto graph=std::exchange(exportGraph,pl::Id{});
            Attempt([&]{OpenGraphExport(WorkspaceExportSource(state,graph));});
        }
    }
} // namespace SST::Prototypes::PlotLab
