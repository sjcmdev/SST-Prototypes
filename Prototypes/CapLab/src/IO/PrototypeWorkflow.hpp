#pragma once
#include <set>
#include <filesystem>
#include "Core/IO/ImportPreview.hpp"
#include "Core/Layer.hpp"
#include "Core/App/ProjectWorkspace.hpp"
#include "Core/JobSystem/JobSystem.hpp"
#include "Core/JobSystem/JobContext.hpp"
#include "Core/EventSystem/BusEventSystem/EventBus.hpp"
#include "Core/Undo/UndoStack.hpp"
#include "Domain/CapLabImport.hpp"
#include "Domain/CapLabAnalysis.hpp"
#include "Domain/CapLabCV.hpp"
#include "Domain/CapLabBatch.hpp"
#include "Core/Commands/CommandRegistry.hpp"
#include "IO/LabASImporter.hpp"
#include "Storage/ImportDiff.hpp"
#include "Storage/ImportGroups.hpp"
#include "Storage/DataExportResult.hpp"
#include <sst/plotlab/GraphSnapshot.hpp>
#include "Core/Presentation/Panels/WindowWorkspace.hpp"
namespace SST::Prototypes::CapLab
{
    enum class Operation { Preview, PreviewFolder, Open, OpenOrImport, Save, SaveAs, New, Close, Export, Analyze, Plot, Reimport, Relink, SuggestCV, AnalyzeCV, Batch };
    struct DocumentRequested : BusEvent { Operation operation = Operation::Preview; Path target; std::vector<Path> sources; bool recursive = false; };
    struct DocumentChanged : BusEvent { pl::Id project; std::uint64_t revision; };
    class DocumentJob final : public IJob
    {
    public:
        DocumentJob(Operation operation, Project input, Path path = {}) : operation(operation), input(std::move(input)), path(std::move(path)) {}
        std::string GetName() const override { return "CapLab document"; }
        std::string GetType() const override { return "caplab.document"; }
        void Execute(JobContext &context) override;
        Operation operation;
        Project input;
        Path path;
        DataExportResult exportResult;
        ImportSourceDiff sourceDiff;
        std::optional<ImportData> imported;
        std::vector<Path> sources;
        bool recursive = false, sampleOnly = true;
        std::vector<ImportPreviewItem<ImportData>> sourcePreviews;
        Json analysisOptions;
        std::optional<AnalysisSettings> cvSettings;
        std::optional<CVRangeProposal> cvProposal;
        std::optional<BatchPlan> batchPlan;
        BatchRunSettings batchSettings;
        std::optional<BatchRun> batchRun;
        std::optional<sst::ui::plot::PlotViewState> plotView;
        pl::Id measurementId=0;
        std::shared_ptr<const LabASImporter> importer = std::make_shared<LabASImporter>();
        std::optional<Project> opened;
        char decimal = '.';
        MeasurementImportOptions importOptions;
        pl::ImportRecipe measurementProfile;
        bool saveCommitted = false;
        std::optional<ProjectWindowSession> windowSession;
        GraphExportResult graphExport;
        std::shared_ptr<const pl::GraphSnapshot> snapshot;
        std::vector<std::shared_ptr<const pl::GraphSnapshot>> snapshots;
        double dpi = 300;
    };
    class CapLabWorkflow final : public Layer
    {
    public:
        WeakRef<WindowWorkspace> windows;
        std::set<std::filesystem::path> sessionPaths; // documents whose .windows.json this workflow loaded or wrote
        Json pendingCandidate;
        explicit CapLabWorkflow(Ref<JobSystem> jobs, Ref<EventBus> bus = {}, Ref<UndoStack> undo = {})
            : Layer("CapLabWorkflow"), jobs(std::move(jobs)), bus(std::move(bus)), undo(std::move(undo))
        { (void)workspace.Open(CapLabDocument{}); if(this->undo)this->undo->SetLimits(CapLabDocument::UndoSteps,CapLabDocument::UndoBytes); }
        void Start(Operation operation, Path target = {}, std::vector<Path> sources = {}, bool recursive = false);
        Result<void> RequestCV(AnalysisSettings settings,bool suggest);
        Result<void> PreviewCV(std::size_t candidate);
        // Ranking 3: run the accepted rule over the (user-accepted) series plan; results stay a preview until accepted.
        Result<void> RequestBatch(BatchPlan plan,BatchRunSettings settings);
        // Builds one analysis draft from the chosen ready items (one Accept = one Undo step).
        Result<void> DraftBatch(const std::vector<std::size_t>& items);
        void SelectPreview(int index);
        void ClearPreview();
        void OnUpdate(float) override;
        void OnEvent(Event &event) override;
        void Changed(bool inputsChanged = true);
        Project EditSnapshot() const;
        void Select(const Json &request);
        void ReconcileSelection();
        void StoreGraphView(pl::Id graph, const sst::ui::plot::PlotViewState &value);
        void ShowGraph(pl::Id graph);
        sst::ui::plot::PlotViewState GraphView(pl::Id graph) const;
        Json SelectionJson() const;
        std::vector<ImportGroup> ImportGroups(bool includeRows=false) const;
        pl::Id importTargetSample = 0;
        pl::Id sourceMeasurement=0;
        bool metadataConfirmed=false;
        bool sourceMetadataConfirmed=false;
        std::optional<Project> sourceDraft;
        ImportSourceDiff sourceDiff;
        bool sourceReplaceLocal=false,sourceAcceptGrid=false;
        std::optional<ImportData> sourceImported;
        std::uint64_t sourceRevision=0;
        bool sourceRelink=false;
        std::uint64_t profileRevision=0;
        ProjectWorkspace<CapLabDocument> workspace;
        CapLabDocument &Document() { return *workspace.Find(workspace.active); }
        const CapLabDocument &Document() const { return *workspace.Find(workspace.active); }
        bool Activate(std::uint64_t handle);
        bool CloseProject(bool discard = false);
        bool RequestClose(bool application = false);
        void ResolveClose(const std::string &decision, Path target = {});
        bool IsDirty() const;
        bool closeRequested = false, closeApplication = false, closeReady = false;
        std::vector<Path> recent;
        // Lab setting (saved per user config, copied into every new CV result): "" = not chosen, "kT/q" or "none".
        std::string vbiModel;
        Json WorkspaceJson() const;
        void RestoreWorkspace(const Json &value);
        Result<void> WorkspaceRequest(const Json &request);
        Ref<JobSystem> jobs;
        Ref<EventBus> bus;
        Ref<UndoStack> undo;
        std::shared_ptr<const LabASImporter> labImporter = std::make_shared<LabASImporter>();
        JobId activeJob = 0;
        std::string status;
        std::optional<StructuredError> failure;
        Json analysisOptions = Json::object();
        std::optional<AnalysisSettings> cvSettings;
        std::optional<CVRangeProposal> cvProposal;
        std::uint64_t cvProposalRevision=0,cvProposalSelectionRevision=0;
        std::optional<BatchPlan> batchRequest;
        BatchRunSettings batchRequestSettings;
        std::optional<BatchRun> batchRun;
        std::uint64_t batchRevision=0,batchSerial=0;
        PreviewGeneration cvGeneration;
        std::optional<sst::ui::plot::PlotViewState> plotView;
        bool analysisQueued = false;
        DataExportResult exportResult;
        GraphExportResult graphExport;
        std::optional<Project> analysisDraft;
        std::uint64_t analysisRevision = 0;
        Ref<CommandRegistry> commands;
        std::optional<ImportData> preview;
        std::vector<ImportPreviewItem<ImportData>> sourcePreviews;
        std::vector<int> selectedSources;
        std::vector<std::optional<double>> sourceTemperatures;
        int previewSourceIndex = -1;
        bool recursiveImport = false, validateImport = false;
        std::vector<Path> previewInputs;
        bool previewRecursive = false;
        PreviewGeneration previewGeneration;
        std::uint64_t previewRevision = 0;
        std::optional<double> temperature;
        char decimal = '.';
        MeasurementImportOptions importOptions;
        pl::ImportRecipe measurementProfile;
        sst::ui::plot::PlotViewState view;
        std::map<pl::Id, sst::ui::plot::PlotViewState> graphViews;
        std::vector<pl::Id> exportGraphs;
        double exportDpi = 300;
        std::string exportFormat = "png";
    private:
        Ref<DocumentJob> pending;
        std::uint64_t pendingRevision = 0,pendingCVGeneration=0;
        std::uint64_t pendingGeneration = 0;
        std::uint64_t pendingProject = 0;
        std::uint64_t pendingSelectionRevision = 0;
        bool saveBeforeClose = false;
        void ResetProjectUI();
    };
}
