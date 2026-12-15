#pragma once
#include "Core/Commands/CommandRegistry.hpp"
#include "Core/EventSystem/BusEventSystem/EventBus.hpp"
#include "Core/Undo/UndoStack.hpp"
#include <sst/plotlab/Extensions.hpp>
#include <sst/plotlab/PlotEditing.hpp>
#include <sst/ui/Plot/EditorModel.hpp>
#include "ImportWorkflow.hpp"
#include <sst/plotlab/Tags.hpp>
#include <sst/plotlab/FolderContents.hpp>
#include <sst/plotlab/Reader.hpp>
#include "Core/JobSystem/JobSystemTypes.hpp"
#include "Core/JobSystem/JobSystem.hpp"
#include "Core/Utils/Path.hpp"
#include "PlotWorkflowState.hpp"
#include "ProjectFiles.hpp"
#include "Core/Presentation/Panels/WindowWorkspace.hpp"

namespace SST::Prototypes::PlotLab
{
    namespace pl = sst::plotlab;
    namespace plot = sst::ui::plot;
    class OpenJob final : public IJob
    {
    public:
        explicit OpenJob(Path path) : path(std::move(path)) {}
        std::string GetName() const override { return "Open PlotLab file"; }
        std::string GetType() const override { return "plotlab.open"; }
        void Execute(JobContext &) override;
        Path path;
        Ref<pl::Project> project;
        std::optional<pl::Table> table;
        std::optional<ProjectSidecars> sidecars;
    };
    double ParseNumericCell(const std::string &);
    std::vector<double> ParseNumericList(const std::string&);
    struct ModelChanged : BusEvent
    {
        pl::Event change;
    };
    class EngineCommand final : public ICommand
    {
      public:
        EngineCommand(Ref<pl::Project> project, pl::Operation operation, std::uint64_t gesture = 0, pl::Id layer = 0, bool undoable = true, std::function<void()> changed = {})
            : project(std::move(project)), operations{std::move(operation)}, gesture(gesture), layer(layer), undoable(undoable), changed(std::move(changed))
        {
        }
        Result<void> Execute(CommandContext &) override;
        Result<void> Undo(CommandContext &) override;
        std::string Description() const override
        {
            return operations.front().name();
        }
        bool IsUndoable() const noexcept override
        {
            return undoable;
        }
        bool CanMerge(const ICommand&) const noexcept override;
        Result<void> Merge(std::unique_ptr<ICommand>) override;
        std::size_t ByteSize() const noexcept override;

      private:
        Ref<pl::Project> project;
        std::vector<pl::Operation> operations;
        std::uint64_t gesture;
        pl::Id layer;
        bool undoable;
        std::function<void()> changed;
    };
    enum class DataState { Idle, Running, Completed };
    enum class WorksheetError { Validation, Conflict };
    struct DataResult {
        DataState state = DataState::Idle;
        JobId job = 0;
        double elapsedMs = 0;
        std::vector<pl::Id> worksheets;
        std::optional<WorksheetError> error;
        std::string message;
    };
    enum class PythonAction { Script, Console, Formula, Preview, Completion, Parameters };
    enum class PythonErrorCode { None, Execution, Cancelled, Timeout, Conflict };
    struct PythonRequest {
        std::vector<pl::Id> columns;
        PythonAction action = PythonAction::Script;
        std::string source;
        pl::Id worksheet = 0, column = 0;
        pl::Formula formula;
        double timeoutSeconds = 5;
        std::map<std::string,double> parameters;
        std::uint64_t consoleSession=0;
    };
    struct PythonCompletion { std::string insert, signature, documentation; };
    struct ScriptParameter { std::string name; double value=0, minimum=0, maximum=0; bool slider=false; };
    struct PythonResult {
        bool running = true, ok = false;
        std::string output, error;
        int line = 0;
        int row = 0;
        PythonErrorCode errorCode=PythonErrorCode::None;
        std::vector<double> preview;
        std::vector<PythonCompletion> completions;
        std::vector<ScriptParameter> parameters;
    };
    struct TagsPreview;
    class PythonWork;
    class PlotWorkflow;
    class Document final : public pl::Observer
    {
      public:
        WeakRef<WindowWorkspace> windows;
        bool projectSessionRestored = false;
        Document(Ref<CommandRegistry>, Ref<UndoStack>, Ref<EventBus>, Ref<JobSystem> jobs = {});
        ~Document() override;
        void changed(const pl::Event &) noexcept override;
        void Execute(pl::Operation, std::uint64_t gesture = 0, pl::Id layer = 0, bool undoable = true, std::function<void()> changed = {});
        void EditPlot(pl::Id layer, const plot::PlotEdit&, std::function<void()> changed = {});
        void WorksheetCommand(pl::WorksheetEdit);
        std::shared_ptr<const pl::ColumnClipboard> columnClipboard;
        DataResult WorksheetCommand(pl::DataRequest, bool wait = true);
        DataResult DataStatus();
        DataResult TagCommand(pl::TagEdit, bool wait = true);
        std::shared_ptr<TagsPreview> tagsPreview;
        JobId ImportCommand(ImportRequest);
        JobId CommitImport(std::shared_ptr<const ImportResult>, bool replaceLocal = false, bool acceptGrid = false, bool asNew = false);
        JobId RefreshImport(pl::Id worksheet, pl::Id source, std::optional<std::filesystem::path> path = {});
        void RelinkImport(pl::Id worksheet, pl::Id source, const std::filesystem::path&);
        std::shared_ptr<const ImportResult> PollImport();
        std::shared_ptr<const ImportResult> WaitImport();
        void CancelImport();
        void TrustImportRecipe(const pl::ImportRecipe&);
        bool ImportRecipeTrusted(const pl::ImportRecipe&) const;
        std::map<std::string,pl::ImportRecipe> importPresets;
        const ImportRecipes& ImportRecipeHistory() const { return importRecipes; }
        bool importPresetsDirty = false;
        ImportUiState importUi;
        void SetColumnValues(pl::Id column, pl::Formula);
        JobId SubmitPython(PythonRequest);
        const PythonResult& PollPython(JobId,bool observe=true);
        PythonResult WaitPython(JobId);
        void CancelPython(JobId);
        void PollPythonJobs();
        bool PythonTrusted() const { return pythonTrusted; }
        void TrustPython();
        bool HasPython() const;
        PlotWorkflow& Workflow();
        JobContext* ActiveJobContext() const {return importContext;}
        std::map<pl::Id,plot::PlotViewState> graphViews;
        pl::Id readerSourceLayer=0;
        pl::Id ReaderLayer(pl::Id graph=0) const;
        void ReaderMode(pl::Id layer,bool enabled,int cursor=0,bool linkedX=false);
        pl::ReaderPoint ReaderPick(pl::Id layer,pl::Id curve,pl::Id row,int cursor,bool toggle=false);
        pl::ReaderReadout ReaderReadout(pl::Id layer) const;
        void EndReader();
        void SetTool(pl::Id layer,plot::PlotTool tool); // OWN-14: Tools toolbar; ends Data Reader, Esc / EndReader returns to Pointer.
        std::shared_ptr<const pl::GraphSnapshot> SnapshotGraph(pl::Id,std::optional<std::array<double,2>> sizeMm={}) const;
        WorkflowState workflowState;
        bool workflowDirty=false;
        pl::Id activeSheet = 0;
        std::vector<std::string> pythonHistory;
        std::map<pl::Id,std::string> scriptDrafts;
        std::map<pl::Id,std::map<std::string,double>> scriptParameterDrafts;
        void RecordPython(std::string);
        void GrowRows(pl::Id, std::size_t);
        void SetValues(pl::Id, pl::Values);
        JobId Recalculate(bool wait = false);
        void CancelRecalculation();
        void UpdateDerived(pl::Id,const pl::AnalysisRecipe&,std::uint64_t gesture = 0);
        pl::Id Derive(pl::AnalysisRecipe);
        void SetMasks(pl::Id, const std::vector<bool>&);
        pl::Id SaveScript(std::string name, std::string source, pl::Id id=0);
        void BeginPythonGroup(std::string);
        void EndPythonGroup(bool commit);
        void PollDataOperation();
        void New();
        void Open(const std::filesystem::path &);
        void Open(Ref<pl::Project>, const std::filesystem::path &, std::optional<ProjectSidecars> = {});
        void Save(const std::filesystem::path &);
        std::function<void(const Path&)> RecoverySnapshot() const;
        bool recovered = false;
        bool Dirty() const
        {
            return recovered || !undo->IsClean() || !scriptDrafts.empty() || !scriptParameterDrafts.empty() || importPresetsDirty || workflowDirty;
        }
        pl::Id Create(pl::Id parent, int type, std::string name);
        void Rename(pl::Id, std::string);
        std::vector<pl::Id> RemovalIds(pl::Id) const;
        void Delete(pl::Id);
        void RemoveLayer(pl::Id layer);
        void DeleteObjects(const std::vector<pl::Id>&);
        void MoveObjects(const std::vector<pl::Id>&, pl::Id folder);
        // kbvs2 Duplicate / Paste of windows and folders (one undo step per target folder). folder 0 = each item's own folder.
        std::vector<pl::Id> DuplicateObjects(const std::vector<pl::Id>&, pl::Id folder = 0);
        pl::Id SaveTagView(pl::SavedTagView);
        void RemoveTagView(pl::Id);
        void EnterSubproject(pl::Id);
        void SetNote(pl::Id, std::string, std::uint64_t gesture = 0);
        void ResizeRows(pl::Id sheet, std::optional<std::size_t> eraseRow = {});
        pl::Id AddColumn(pl::Id sheet, bool text = false);
        void ClearCells(pl::Id sheet, const std::vector<pl::Id>& columns, const std::vector<pl::Id>& rows = {});
        std::string NextName(std::size_t type, std::string_view prefix, pl::Id parent = 0) const;
        pl::Id AddGraph(pl::Id folder, pl::Id sheet, pl::Id x, pl::Id y, pl::Id error = 0);
        pl::Id AddSeries(pl::Id graph, pl::Id sheet, pl::Id x, pl::Id y, pl::Id error = 0);
        pl::Id AddLayer(pl::Id graph, std::string name, const std::map<pl::Id,plot::PlotViewState>* views = nullptr, pl::LayerAxes axes = pl::LayerAxes::RightY);
        void ToggleOppositeAxis(pl::Id layer, bool top); // Show/hide the top (or right) axis of a layer.
        void ArrangeLayers(pl::Id graph, unsigned columns, bool sharedX, bool sharedY);
        pl::Id PlotColumns(pl::Id sheet, const std::vector<pl::Id>& columns, plot::SeriesKind,
                           pl::Id graph = 0, pl::Id explicitX = 0, pl::Id error = 0,
                           const std::vector<plot::ColumnMapping>& mappings = {});
        pl::Id DropColumns(const pl::ColumnDrop&);
        void SelectRow(pl::Id sheet, std::size_t row, pl::Id sourceView, bool toggle = false, pl::Id series = 0);
        Ref<pl::Project> project;
        Ref<CommandRegistry> commands;
        Ref<UndoStack> undo;
        std::filesystem::path path;

      private:
        friend class PythonWork;
        friend class ImportStartCommand;
        Ref<EventBus> bus;
        pl::Id correlation = 0;
        void Replace(Ref<pl::Project>);
        Ref<JobSystem> dataJobs;
        std::unique_ptr<PlotWorkflow> workflow;
        bool ownsDataJobs = false;
        Ref<IJob> dataWork;
        JobId dataJob = 0, recomputeJob = 0;
        pl::RecomputeJob recomputeWork;
        DataResult dataResult;
        bool pythonTrusted = true;
        std::uint64_t pythonSession=0;
        std::map<JobId,Ref<PythonWork>> pythonWork;
        std::vector<pl::Operation>* recordedOperations = nullptr;
        void RecordOperations(std::vector<pl::Operation>& operations) {
            recordedOperations=&operations;
            project->setOperationRecorder([&operations](pl::Operation operation){operations.push_back(std::move(operation));});
        }
        std::vector<std::size_t> recordingGroups;
        void InstallPythonEvaluator();
        void ResetPython();
        void StartImportItem();
        JobId StartImport(ImportRequest);
        void StopImport();
        void WaitImportItem();
        std::shared_ptr<ImportRun> importRun;
        std::vector<pl::ImportRecipe> trustedImportRecipes;
        std::stop_token importStop;
        JobContext* importContext = nullptr;
        ImportRecipes importRecipes;
    };
    void InstallWorksheetPython(Document* active = nullptr, const std::filesystem::path& pythonRoot = {});
} // namespace SST::Prototypes::PlotLab
