#pragma once
#include "Core/Layer.hpp"
#include "Core/Commands/CommandRegistry.hpp"
#include "Core/JobSystem/JobSystem.hpp"
#include "Core/JobSystem/JobContext.hpp"
#include <nlohmann/json.hpp>
#include "Core/Undo/UndoStack.hpp"
#include <chrono>
#include <deque>
#include <set>
#include <scaps_core/device_project.hpp>
#include <sst/plotlab/PlotEditing.hpp>
#include "Core/ScientificRuntime/PlotExport/NativeGraph.hpp"
#include "Core/Presentation/Panels/WindowWorkspace.hpp"
namespace SST::ScapsLab {
using Json = nlohmann::json;
Json ReadProject(const std::string &path);
scaps_core::DeviceProject Model(const Json &document);
void WriteProject(const Json &document, const std::string &path);
Json NewDefect(bool sheet = false);
const Json &PointAtBias(const Json &sweep,const Json &band,int selected);
void ChangeSheetDistribution(Json &defect,const std::string &shape,const std::string &convention);
class Operation final : public IJob {
public:
    std::optional<ProjectWindowSession> windowSession;
    std::map<std::string,std::map<std::string,NativeGraphState>> plotViews;
    std::map<std::string,sst::ui::plot::ExportOptions> exportSettings;
    Json document, request, output, acResults, workspace;
    Ref<sst::plotlab::Project> plotSettings;
    Operation(Json d, Json r) : document(std::move(d)), request(std::move(r)) {}
    std::string GetName() const override { return "ScapsLab " + request.at("operation").get<std::string>(); }
    std::string GetType() const override { return "scapslab.operation"; }
    void Execute(JobContext &context) override;
};
struct DeviceState {
    std::uint64_t plotGeneration=0;
    std::map<std::string,NativeGraphState> plotViews;
    std::optional<sst::ui::plot::ExportOptions> exportSettings;
    std::string id, name, description, status = "no results";
    Json colour = Json::array({0.25, 0.65, 0.95, 1.0});
    Json document, bandResult = Json::object(), result = Json::object(), acResults = Json::object();
    UndoStack undo;
    bool dirty = false, metadataDirty = false, needsBand = false, needsRecalculate = false;
    double biasVoltage_V = 0;
    int selectedLayer = 0, selectedInterface = -1, selectedBias = 0;
    std::uint64_t plotDataRevision = 0;
    std::chrono::steady_clock::time_point changedAt;
};
struct Project {
    int schema_version = 1;
    std::string name = "Untitled project", active_device;
    std::vector<Ref<DeviceState>> devices;
    std::set<std::string> compare_set;
    Json ui = Json::object();
};
std::filesystem::path ExamplesDirectory();
std::string DocumentHash(const Json &document);
Json PackResults(const Json &value);
Json UnpackResults(const Json &value);
std::string WorkspaceText(const Json &workspace);
class Workflow final : public Layer {
public:
    WeakRef<WindowWorkspace> windows;
    explicit Workflow(Ref<JobSystem> jobs, Ref<CommandRegistry> registry = {});
    ~Workflow() override;
    Workflow(const Workflow &) = delete;
    Workflow &operator=(const Workflow &) = delete;
    Project project;
    DeviceState &Current();
    DeviceState &Device(const std::string &id);
    Json Workspace() const;
    void SetWorkspace(const Json &value);
    Json Snapshot() const;
    void RefreshDirty();
    void StartOperation(const Json &request, const std::string &deviceId);
    Json response;
    std::string status = "Ready", path, pendingDevice;
    Ref<JobSystem> jobs;
    Ref<CommandRegistry> commands;
    JobId active = 0;
    Ref<Operation> pending;
    bool autoRecalculateBand = false, autoRecalculate = false, interacting = false, focusLayers = false;
    bool dirty = false, projectDirty = false, preferProjectUndo = false;
    UndoStack projectUndo;
    Ref<sst::plotlab::Project> plotSettings = CreateRef<sst::plotlab::Project>("ScapsLab axes");
    Ref<CommandRegistry> plotCommands = CreateRef<CommandRegistry>();
    Result<void> EditPlot(sst::plotlab::Id layer, const sst::ui::plot::PlotEdit& edit);
    Result<void> ApplyHistory(bool redo);
    sst::plotlab::Id PlotLayer(const std::string& key);
    std::deque<Json> edits;
    std::deque<std::string> runQueue;
    Json batchResponse;
    std::size_t batchTotal = 0, batchCompleted = 0;
    Json recent = Json::array();
    std::string openRequest, fileAction;
    void Changed();
    Json Dispatch(const Json &request);
    void OnUpdate(float) override;
    bool Busy() const { return active != 0 || !edits.empty() || !runQueue.empty(); }
};
void RegisterPython();
}
