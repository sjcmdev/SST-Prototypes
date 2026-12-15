#include "TagPanel.hpp"
#include "VariablesPanel.hpp"
#pragma once
struct ImGuiPayload;
#include <sst/ui/Plot/Editor.hpp>
#include <sst/ui/Plot/RangeSelector.hpp>
#include <sst/ui/CodeEditor.hpp>
#include "Core/JobSystem/JobSystem.hpp"
#include "Core/Layer.hpp"
#include "Core/Presentation/Panels/HostedWindows.hpp"
#include "PlotLabDocument.hpp"
#include "PlotLabExport.hpp"
#include "ImportPanel.hpp"
#include <set>
#include <sst/ui/Worksheet/ColumnMenu.hpp>
#include <imgui.h>
#include <sst/plotlab/host/PlotFont.hpp>
#include <sst/plotlab/PlotEditing.hpp>
#include <sst/plotlab/CurveTools.hpp>
#include <optional>

namespace SST::Prototypes::PlotLab
{
    class PlotWorkflowPanel;
    enum class FileAction
    {
        None,
        New,
        Open,
        Close
    };
    struct Session
    {
        Session(Ref<Document> document, Ref<JobSystem> jobs, std::filesystem::path pythonRoot)
            : document(std::move(document)), jobs(std::move(jobs)), pythonRoot(std::move(pythonRoot)),views(this->document->graphViews)
        {
        }
        std::function<std::optional<plot::Color>(ImVec2)> sampleColor;
        Ref<Document> document;
        Ref<JobSystem> jobs;
        std::filesystem::path pythonRoot, examplesRoot;
        std::set<pl::Id> sheets, graphs, notes;
        pl::Id activate = 0;
        std::vector<std::pair<CommandID, Path>> uiRequests;
        std::vector<std::filesystem::path> recentFiles;
        std::map<pl::Id, plot::PlotViewState>& views;
        std::map<pl::Id, plot::PlotEditorState> plotEditors;
        Ref<ImportPanel> importPanel;
        Ref<PlotWorkflowPanel> workflowPanel;
        WeakRef<pl::Project> importProject;
        pl::Id selected = 0;
        std::string status = "Create a Workbook and Worksheet, or import CSV/TXT.";
        FileAction pending = FileAction::None;
        JobId exporting = 0;
        bool allowClose = false;
        bool Save(bool saveAs = false);
        void File(FileAction, Path path = {});
        Path pendingPath;
        Ref<OpenJob> opening;
        JobId openJob = 0;
        Ref<pl::Project> openingBase;
        std::uint64_t openingRevision = 0;
        void CompleteFile();
        void Show(pl::Id);
        void RefreshWindows();
        void EnterSubproject(pl::Id);
    };
    class WorkspaceLayer final : public Layer
    {
      public:
        WorkspaceLayer(Ref<Session> session, bool smoke)
            : Layer("PlotLab workspace"), state(std::move(session)), smoke(smoke)
        {
        }
        void OnUpdate(float) override;
        void OnEvent(Event&) override;

      private:
        Ref<Session> state;
        bool smoke;
        bool runtimeChecked = false;
        int frames = 0;
    };
    const char* FolderItemIcon(pl::FolderItemKind); // Icon-font glyph for tree and Folder Contents rows (OWN-04).
    struct CurveToolResults {std::vector<pl::CurveCrossing> crossings;pl::CurveAreaResult area;pl::CurveTangent tangent;};
        // View-only inputs of the range's Curve tools, plus the last result and the key it was computed for.
        struct CurveToolView {
            double tangentAt=0,halfWidth=1;bool tangentDefaulted=false;
            pl::Id curveA=0,curveB=0,tangentCurve=0; // Owner 12-10: chosen among the range's curves; 0 or a removed curve = default order.
            pl::Id analysisCurve=0; // Owner 12-10 #40: curve that Open in Analysis takes (view state).
            struct Key {std::vector<pl::Id> curves;std::size_t rowFrom=0,rowTo=0;double lower=0,upper=0,tangentAt=0,halfWidth=0;std::uint64_t revision=0;bool operator==(const Key&) const=default;};
            std::optional<Key> key;
            CurveToolResults results;
        };
    class WorkspacePanel final : public IPanel
    {
      public:
        explicit WorkspacePanel(Ref<Session> session, pl::Id previewColumn = 0, int dataPreview = 0)
            : IPanel("Project Explorer"), state(std::move(session)), previewColumn(previewColumn), previewData(dataPreview != 0), dataAction(dataPreview) { RegisterCommands(); }
        Ref<IPanel> Clone() const override
        {
            auto copy = CreateRef<WorkspacePanel>(state);
            copy->windows.UseInstanceIdentity();
            return copy;
        }
        void Render() override;
        // Component entry points also used by backend-free ImGui validation.
        void WorksheetContents(pl::Id);
        void GraphContents(pl::Id);
        void GraphLayer(pl::Id,pl::Id,const sst::ui::plot::PreviewMetrics&);
        void ApplyPlotEdits(pl::Id,pl::Id);
        pl::Id layerPopupGraph=0,errorPopupGraph=0,mergePopupGraph=0,removeLayer=0;
        // OWN1210-47: one ImPlot view gesture (wheel zoom, drag pan, box zoom, double-click fit) = one undoable Rescale step. View state only.
        struct ViewGesture { std::optional<sst::ui::plot::Bounds> stable, before; double last = 0; bool active = false; };
        std::map<pl::Id,ViewGesture> viewGestures;
        std::optional<plot::Annotation> shapeClipboard; // OWN1210-44: Ctrl+C of a graph object (text, line, arrow, box); Ctrl+V pastes into any graph.
        std::vector<pl::Id> windowClipboard; // kbvs2: Ctrl+C with nothing finer selected copies the window (or explorer items); Ctrl+V pastes copies.
        bool explorerFocused = false;
        void Dialogs();
        void ResetLayout() { SetVisible(true); layoutReady = false; resetLayoutRequested = true; }
        void RegisterCommands(Ref<KeymapResolver> keymap = {});
        void RenderMenus(bool helpOnly = false);
        void RenderToolbar();
        void RenderExamples();
        void PythonWindows(bool hosted=false);
        void PythonFormulaEditor(pl::Id);
        void PythonTrustBanner();
        void FolderContents();
        void NoteWindows();

      private:
        friend struct WorkspaceTestAccess;
        HostedWindows windows;
        bool layoutReady = false, layoutRebuilt = false, resetLayoutRequested = false;
        ImGuiID explorerDock = 0, contentDock = 0, objectDock = 0, plotToolbarDock = 0, contentsPanelDock = 0, toolsDock = 0;
        bool objectManagerOpen = true, plotToolbarOpen = true, contentsPanelOpen = true, toolsToolbarOpen = true;
        pl::Id objectGraph = 0;
        Ref<TagPanel> tagPanel;
        Ref<VariablesPanel> variablesPanel;
        pl::Id contentsFolder = 0, contentsView = 0, contentsAnchor = 0, moveFolder = 0;
        std::set<pl::Id> contentsSelection;
        std::vector<pl::FolderItem> contentsRows;
        std::uint64_t contentsRevision = 0;
        pl::Id cachedFolder = 0, cachedView = 0, cachedScope = 0;
        bool moveDialog = false, viewDialog = false, contentsFocused = false;
        pl::SavedTagView viewDraft;
        std::string filterValue;
        bool filterNumeric = false;
        double filterNumber = 0;
        std::map<pl::Id,std::uint64_t> noteGestures;
        std::uint64_t noteGesture = 1;
        void OpenContentsItem(pl::Id);
        void SelectContentsItem(pl::Id, bool extend, bool toggle);
        void ContentsMenu();
        // kbvs2 / LAP-47: copy, paste and duplicate of windows and explorer items (Origin Duplicate = Ctrl+D / Ctrl+\, Ctrl+D).
        std::vector<pl::Id> ItemSelection() const;
        pl::Id ActiveWindow() const;
        void CopyWindows(std::vector<pl::Id>);
        void PasteWindows(pl::Id folder);
        void DuplicateWindows(const std::vector<pl::Id>&);
        void ShowCreated(const std::vector<pl::Id>&);
        void AcceptFolderDrop(pl::Id);
        void FolderDialogs();
        void ObjectManager();
        void AddRange(pl::Id layer,bool quickFit);
        void RangeTools(pl::Id layer);
        void AddGadget(pl::Id layer);                          // Gadgets > Fit: a new Fit gadget (ROI + fit) on the layer
        void GadgetsWindow(pl::Id layer);
        void SidebarGadgets(pl::Id layer);                    // OWN1210-46: N sidebar Gadgets tab (settings; results stay in the Gadgets window)
        void RangeInspector(pl::Id layer,pl::GraphRange range); // settings + result of one range / gadget instance
        pl::Id gadgetShown=0;   // instance the Gadgets window showed last frame
        int gadgetLayout=-1;    // -1 not loaded yet, 0 tab per gadget, 1 tab per type (app preference file)
        void RangeOverlay(pl::Id layer,const plot::PreviewMetrics&);
        void ReaderTools(pl::Id graph);
        void ReaderOverlay(pl::Id layer);
        struct RangeCurvePreview {std::weak_ptr<const pl::ScientificResult> source;std::vector<double> x,y;};
        struct RangeGesture {plot::RangeSelectorState selector;std::uint64_t token=0,controlToken=0;double submitted=0;bool pending=false,restored=false;std::map<pl::Id,RangeCurvePreview> curves;};
        std::map<pl::Id,RangeGesture> rangeGestures;
        std::uint64_t rangeGestureToken=1;
        std::map<pl::Id,CurveToolView> curveTools;
        void PlotTypeStrip(pl::Id owner,ImVec2 origin,ImVec2 size); // OWN-28 overlay strips (children of the graph / worksheet window).
        void ToolsStrip(pl::Id graph,ImVec2 origin);
        struct StripRect {ImVec2 min{},max{};bool Contains(ImVec2 p) const {return p.x>=min.x && p.y>=min.y && p.x<=max.x && p.y<=max.y;}};
        StripRect toolsStripRect,plotStripRect;float plotStripHeight=40;
        const char* PlotTypeDisabledReason(plot::SeriesKind) const;
        void PrepareLayout();
        void Activate(pl::Id);
        void ProcessCommands();
        void RunAction(const std::string&, const Path& = {});
        bool ActionEnabled(const std::string&) const;
        pl::Id CurrentSheet() const;
        bool keymapRegistered = false, helpDialog = false;
        Ref<Session> state;
        std::weak_ptr<pl::Project> viewProject;
        bool projectSeen = false;
        void SyncProject();
        pl::Id rename = 0, remove = 0, metadata = 0, exportGraph = 0;
        pl::Id previewColumn = 0;
        bool previewData = false;
        bool previewLibrary = false;
        pl::Id targetGraph = 0, sheetChoice = 0, xChoice = 0, errorChoice = 0;
        std::set<pl::Id> availableColumns, plottedSeries;
        int plotType = 2;
        void BeginGraphDialog(pl::Id graph = 0, pl::Id sheet = 0);
        void AddAvailablePlots();
        struct PendingColumnPlot {
            pl::Id sheet=0,graph=0,layer=0;
            std::vector<pl::Id> columns;
            plot::SeriesKind kind=plot::SeriesKind::LineScatter;
            std::vector<plot::ColumnMapping> mappings;
            std::vector<pl::ColumnPairingIssue> issues;
            std::optional<pl::ColumnDrop> drop;
        };
        std::optional<PendingColumnPlot> pendingColumnPlot;
        pl::Id rescaleNoticeLayer = 0; // OWN1211_66: a drop put data outside a manual-axis layer; non-modal notice until Rescale or dismiss.
        pl::Id PlotResolved(pl::Id,const std::vector<pl::Id>&,plot::SeriesKind,pl::Id graph=0,pl::Id layer=0,
                            const std::vector<plot::ColumnMapping>& mappings={});
        void ColumnMappingControls();
        void ColumnDragSource(pl::Id column=0);
        void AcceptColumnDrop(const ImGuiPayload&,pl::ColumnDropTarget,pl::Id graph=0,pl::Id layer=0);
        void ColumnDropButton(const char*,pl::ColumnDropTarget,pl::Id graph=0);
        void FitColumnWidths(pl::Id sheet,std::vector<pl::Id> columns);
        std::string name, units, longName, formula, comments, parameterName, cellText;
        bool fillDragging=false;
        int cellFocusFrames=0;
        pl::Id fillColumn=0;
        std::size_t fillRow=0;
        int displayMode = 0, displayDigits = 6;
        int rowFrom = 1, rowTo = 0, recalculate = 1;
        int formulaMode = 0;
        struct CodeState {
            int cursor=0, first=0, last=0, jumpLine=0;
            bool refocus=false;
            JobId completionJob=0;
            double completionDue=0;
            std::string completionSource;
            std::vector<PythonCompletion> completions;
            std::unique_ptr<sst::ui::CodeEditor> editor; // created on first render; reset with the state
        };
        CodeState formulaCode, scriptCode, consoleCode;
        std::map<pl::Id,std::string> headerDrafts;
        std::map<pl::Id,CodeState> headerCodes;
        bool PythonHeader(pl::Id);
        bool CodeEditor(const char*,std::string&,CodeState&,pl::Id,float editorHeight);
        void OpenScript(pl::Id id=0, const std::string& source={});
        void StartPythonFormula(pl::Id, const std::string&, bool preview);
        bool scriptWindow=false, consoleWindow=false, historyWindow=false;
        pl::Id scriptId=0;
        std::string scriptSource, scriptName="Script1", consoleSource, pythonOutput, lastPreviewSource;
        std::vector<ScriptParameter> scriptParameters;
        JobId pythonRun=0, previewJob=0, parameterJob=0;
        PythonResult formulaPreview;
        pl::Id headerPreviewColumn=0;
        double previewDue=0;
        std::string beforeScript;
        std::unique_ptr<sst::ui::CodeEditor> beforeScriptEditor; // created on first render
        int role = 0, format = 0;
        std::array<float,3> exportBackground{1,1,1};
        bool graphDialog = false;
        struct MaskPreview { std::weak_ptr<pl::Project> owner; std::uint64_t revision=0; std::vector<double> x,y; };
        std::map<pl::Id,MaskPreview> maskPreviews;
        std::map<pl::Id,PlotFont> graphFonts,legendFonts;
        std::map<pl::Id, std::vector<std::pair<pl::Id, std::uint64_t>>> graphSources;
        struct SheetView {
            std::set<pl::Id> columns;
            pl::Id anchorColumn = 0, column = 0, anchorRow = 0, row = 0;
            float zoom = 1;
            // Last frame's screen geometry of the Origin-style column selection (x1,y1,x2,y2): outlines, corner handle, mini toolbar.
            std::vector<ImVec4> outlines;
            ImVec4 corner{}, toolbar{};
            // Widths last pushed into the ImGui table per column; a model width change is applied once, then ImGui owns the drag.
            std::map<pl::Id, double> appliedWidths;
        };
        std::map<pl::Id, SheetView> sheetViews;
        std::map<pl::Id, pl::Id> activeSheets, renderedSheets;
        void NewWorkbook(pl::Id folder);
        void NewWorksheet(pl::Id book);
        pl::Id contextColumn = 0, operationsSheet = 0;
        bool valuesDialog = false;
        pl::Id insertSheet = 0;
        bool insertRows = false, insertAfter = true;
        int insertCount = 1;
        void BeginInsert(pl::Id, bool);
        void AddColumnNow(pl::Id);
        void SelectColumn(pl::Id, pl::Id, bool extend, bool toggle);
        void SelectCell(pl::Id, pl::Id, pl::Id, bool extend);
        void ColumnMenu(pl::Id);
        void LinkMenu(pl::Id);
        void ColumnAction(pl::Id, sst::ui::worksheet::ColumnMenuResult);
        void ChangeDecimals(pl::Id,int);
        void SetSelectedRole(pl::Role);
        void ColumnSelectionControls(pl::Id);
        void ColumnToolbar(pl::Id);
        void ApplyColumnSettings(const std::vector<pl::Id>&, pl::ColumnSettings);
        std::vector<pl::Id> metadataColumns, removeColumns, copyColumns;
        bool formatOnly = false;
        pl::Id copySource = 0, copyDestination = 0;
        std::string copyName = "Copied columns";
        void HeaderMenu(pl::Id);
        void MaskSelection(pl::Id, bool);
        void FillSelection(pl::Id, bool);
        bool pasteSpecialOpen = false;
        pl::PasteSpecial columnPaste;
        std::uint64_t pastePreviewRevision = ~std::uint64_t{};
        std::string pastePreview, pasteError;
        void BeginPasteSpecial();
        void PasteSpecialControls();
        void CopySelection(pl::Id);
        void PasteSelection(pl::Id, const char*);
        void PlotSelection(pl::Id, plot::SeriesKind);
        double width = 80, height = 60;
        int dpi = 300;
        void Tree(pl::Id);
        void Worksheet(pl::Id);
        void DataOperations(pl::Id);
        int dataAction=0, filterKind=0, dataColumn=0, dataSecondColumn=0, everyN=2, topN=10, operationMode=0, maskFirst=0, maskEnd=1;
        bool descending=false, columnOnly=false, maskRows=false, confirmBreak=false, excludeFiltered=false;
        double filterMinimum=0,filterMaximum=10, replaceNumber=0, normalizationX=0;
        pl::Id joinSheet=0;
        std::vector<std::pair<pl::Id,bool>> nestedKeys;
        std::set<pl::Id> operationColumns;
        ImVec4 maskTint{1,.35f,.35f,.6f};
        std::string filterText, replacement, operationName="Result";
        void Graph(pl::Id);
        void EditColumn(pl::Id);
        void BeginImport();
        template <class F> void Attempt(F &&operation)
        {
            try
            {
                operation();
                state->status = "Ready.";
            }
            catch (const std::exception &e)
            {
                state->status = e.what();
            }
        }
    };
} // namespace SST::Prototypes::PlotLab
