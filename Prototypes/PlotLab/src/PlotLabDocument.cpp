#include <sst/plotlab/edges/GroupRulesJson.hpp>
#include "PlotLabDocument.hpp"
#include "PlotPythonHistory.hpp"
#include "WorksheetPython.hpp"
#include "TagsPython.hpp"
#include "FolderPython.hpp"
#include "PlotWorkflow.hpp"
#include "ProjectFiles.hpp"
#include <sst/plotlab/AnalysisPublication.hpp>
#include <sst/plotlab/host/PlotEditing.hpp>
#include <sst/plotlab/edges/CommandJson.hpp>
#include "Core/IO/TextFileIO.hpp"
#include "Core/JobSystem/JobContext.hpp"
#include <cctype>
#include <cmath>
#include <algorithm>
#include <charconv>
#include <limits>
#include <set>
#include <chrono>
#include <thread>
#include <stdexcept>
#include <nlohmann/json.hpp>
#include "Core/ScientificRuntime/Python/PythonInterpreter.hpp"
#include <sst/ui/Theme/ScientificPlotPreset.hpp>
#if DS_PYTHON_CAPI_AVAILABLE
#include <nanobind/nanobind.h>
#include "sst/plotlab/host/PlotEditingPython.hpp"
#include <nanobind/stl/string.h>
#include <nanobind/stl/map.h>
#include <nanobind/stl/vector.h>
#include <nanobind/stl/optional.h>
#endif
namespace SST::Prototypes::PlotLab
{
    namespace
    {
        class DataJob final : public IJob {
        public:
            std::unique_ptr<pl::Project> snapshot;
            pl::DataRequest request;
            std::optional<pl::TagEdit> tagEdit;
            std::optional<pl::Operation> operation;
            Ref<pl::Project> base;
            std::uint64_t revision = 0;
            double elapsedMs = 0;
            std::string GetName() const override {return "PlotLab data operation";}
            std::string GetType() const override {return "plotlab.data";}
            void Execute(JobContext& context) override {
                context.ThrowIfCancellationRequested();
                // shortcut: published jobs need a fresh owner-thread snapshot; resubmit commands before supporting Core Retry.
                if(!snapshot) throw std::invalid_argument("Resubmit the worksheet command to retry with a fresh snapshot");
                const auto start=std::chrono::steady_clock::now();
                operation=tagEdit?pl::editTags(*snapshot,*tagEdit):snapshot->dataOperation(request);
                snapshot->prepareOperation(*operation);
                elapsedMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
                context.ThrowIfCancellationRequested();context.SetProgress(1,1);
            }
        };
        void StopWorker(pl::Project& project) {
#if DS_PYTHON_CAPI_AVAILABLE
            std::optional<nanobind::gil_scoped_release> release;
            if(PythonInterpreter::IsRuntimeInitialized() && PyGILState_Check()) release.emplace();
#endif
            // A Python caller may own the GIL while the cancelled worker is acquiring it.
            project.setBeforeFormulaRunner({});
        }
        StructuredError Error(const std::exception &e)
        {
            return {ErrorCategory::Validation,
                    Severity::Error,
                    "PlotLab operation failed",
                    e.what(),
                    "Check the data and referenced objects.",
                    "PlotLab",
                    "plotlab.operation"};
        }
    } // namespace
    void OpenJob::Execute(JobContext &context)
    {
        context.ThrowIfCancellationRequested();
        auto extension = path.Native().extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return std::tolower(c); });
        if (extension == ".plotlab") {
            ProjectFilesLock lock(path.Native());
            project=CreateRef<pl::Project>(pl::Project::load(path.Native()));
            sidecars=LoadProjectSidecars(path.Native());
        }
        else if (extension == ".csv" || extension == ".txt" || extension == ".dat") {
            std::string text, error;
            if (!TextFileIO::Load(path, text, error)) throw std::runtime_error(error);
            table = pl::CsvImporter{}.read(text);
            table->source["path"] = path.Utf8();
        } else throw std::invalid_argument("Expected .plotlab, .csv, .txt or .dat");
    }
    double ParseNumericCell(const std::string &text)
    {
        if (text.empty())
            return std::numeric_limits<double>::quiet_NaN();
        double value;
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
        if (error != std::errc{} || end != text.data() + text.size())
            throw std::invalid_argument("Use a number with decimal point, or leave the cell blank");
        return value;
    }
    std::vector<double> ParseNumericList(const std::string& text) {
        std::vector<double> values;if(text.empty())return values;
        for(std::size_t first=0;;) {
            auto end=text.find(',',first);auto token=text.substr(first,end==std::string::npos?end:end-first);
            const auto begin=token.find_first_not_of(" \t\r\n"),last=token.find_last_not_of(" \t\r\n");
            if(begin==std::string::npos)throw std::invalid_argument("Expected comma-separated numbers");
            values.push_back(ParseNumericCell(token.substr(begin,last-begin+1)));
            if(end==std::string::npos)return values;first=end+1;
        }
    }
    Result<void> EngineCommand::Execute(CommandContext &)
    {
        try
        {
            for(auto& operation:operations)operation.apply(*project);
            if(changed)changed();
            return {};
        }
        catch (const std::exception &e)
        {
            return Error(e);
        }
    }
    Result<void> EngineCommand::Undo(CommandContext &)
    {
        try
        {
            for(auto i=operations.rbegin();i!=operations.rend();++i)i->undo(*project);
            if(changed)changed();
            return {};
        }
        catch (const std::exception &e)
        {
            return Error(e);
        }
    }
    bool EngineCommand::CanMerge(const ICommand& other) const noexcept {
        const auto* next=dynamic_cast<const EngineCommand*>(&other);
        return gesture && next && project==next->project && layer==next->layer && gesture==next->gesture;
    }
    Result<void> EngineCommand::Merge(std::unique_ptr<ICommand> other) {
        auto& next=static_cast<EngineCommand&>(*other);
        for(auto& operation:next.operations)operations.push_back(std::move(operation));
        return {};
    }
    std::size_t EngineCommand::ByteSize() const noexcept {
        std::size_t bytes=sizeof(*this);for(const auto& operation:operations)bytes+=operation.storedBytes();return bytes;
    }
    Document::Document(Ref<CommandRegistry> registry, Ref<UndoStack> history, Ref<EventBus> events, Ref<JobSystem> jobs)
        : commands(std::move(registry)), undo(std::move(history)), bus(std::move(events)), dataJobs(std::move(jobs))
    {
        commands->SetUndoStack(undo);
        if (!commands->HasCommand(CommandID{"plotlab.edit"}))
        {
            auto registered = commands->Register(
                {CommandID{"plotlab.edit"}, "Edit PlotLab project", "PlotLab", "", {}, CommandFlags::Undoable},
                [](CommandContext &context) -> Unique<ICommand>
                {
                    auto *p = context.TryGet<Ref<pl::Project>>("project");
                    auto *op = context.TryGet<pl::Operation>("operation");
                    if (!p || !op)
                        return {};
                    const auto* gesture=context.TryGet<std::uint64_t>("gesture");const auto* layer=context.TryGet<pl::Id>("layer");
                    const auto* undoable=context.TryGet<bool>("undoable");
                    const auto* changed=context.TryGet<std::function<void()>>("changed");
                    return CreateUnique<EngineCommand>(*p, *op,gesture?*gesture:0,layer?*layer:0,undoable?*undoable:true,changed?*changed:std::function<void()>{});
                });
            if (!registered)
                throw std::runtime_error(registered.Error().technicalDetails);
        }
        Replace(CreateRef<pl::Project>("Untitled"));
    }
    Document::~Document()
    {
        CancelRecalculation();
        workflow.reset();
        try{StopImport();}catch(...){}
        if(ownsDataJobs) {
#if DS_PYTHON_CAPI_AVAILABLE
            std::optional<nanobind::gil_scoped_release> release;
            if(PythonInterpreter::IsRuntimeInitialized() && PyGILState_Check())release.emplace();
#endif
            dataJobs->Shutdown(true);
        }
        else if(dataJob) (void)dataJobs->RequestCancel(dataJob);
        try {ResetPython();} catch(...) {}
        StopWorker(*project);
        project->unsubscribe(*this);
    }
    void Document::changed(const pl::Event &e) noexcept
    {
        // Observers cannot throw into an already committed engine transaction.
        try
        {
            ModelChanged event;
            event.change = e;
            bus->Queue(event);
        }
        catch (...)
        {
        }
    }
    void Document::Replace(Ref<pl::Project> next)
    {
        CancelRecalculation();
        recovered=false;
        workflow.reset();workflowState={};workflowDirty=false;graphViews.clear();readerSourceLayer=0;
        StopImport();trustedImportRecipes.clear();importPresets.clear();importRecipes.clear();importPresetsDirty=false;importUi={};
        ResetPython();
        if (project)
        {
            project->setRecomputePublisher({});
            StopWorker(*project);
            project->unsubscribe(*this);
        }
        undo->Clear();
        project = std::move(next);columnClipboard.reset();
        project->setBeforeFormulaRunner([](const std::string& script,const pl::Project::FormulaInputs& data) {
#if DS_PYTHON_CAPI_AVAILABLE
            if(!PythonInterpreter::IsRuntimeInitialized()) throw std::runtime_error("Embedded Python is unavailable");
            nanobind::gil_scoped_acquire gil;
            nanobind::dict inputs;
            for(const auto& [id,values]:data) {
                nanobind::list column;
                for(double value:values) {if(std::isfinite(value))column.append(value);else column.append(nanobind::none());}
                inputs[nanobind::str(std::to_string(id).c_str())]=std::move(column);
            }
            return nanobind::cast<std::map<std::string,double>>(nanobind::module_::import_("sst_plotlab.formula_script").attr("run_typed")(script,inputs));
#else
            (void)script; (void)data;
            throw std::runtime_error("Built without embedded Python (DS_PYTHON_CAPI_AVAILABLE=0): run scripts\\Windows\\Setup.bat, regenerate, rebuild");
            return std::map<std::string,double>{};
#endif
        });
        project->setRecomputePublisher([this](pl::Operation operation){Execute(std::move(operation));});
        project->subscribe(*this);
        activeSheet=0;pythonHistory=std::get<pl::Folder>(project->object(project->root()).data).pythonHistory;scriptDrafts.clear();scriptParameterDrafts.clear();pythonTrusted=true;
        InstallPythonEvaluator();
        undo->MarkClean();
    }
    void Document::Execute(pl::Operation operation, std::uint64_t gesture, pl::Id layer, bool undoable, std::function<void()> changed)
    {
        CommandContext context;
        context.Set("project", project);
        context.Set("gesture",gesture);context.Set("layer",layer);context.Set("undoable",undoable);
        context.Set("changed",std::move(changed));
        context.Set("operation", std::move(operation));
        auto result = commands->Execute(CommandID{"plotlab.edit"}, std::move(context));
        if (!result)
            throw std::runtime_error(result.Error().technicalDetails);
    }
    void Document::EditPlot(pl::Id layer,const plot::PlotEdit& edit,std::function<void()> changed) {
        const auto revision=project->revision();
        const auto script=recordedOperations?std::string{}:PlotHistory(*project,layer,edit);
        const auto result=ExecutePlotEdit(*commands,project,layer,edit,{},[&](pl::Operation operation){
            Execute(std::move(operation),edit.gesture,layer,edit.kind!=plot::PlotEditKind::SelectLayer,changed);
        });
        if(!result)throw std::invalid_argument(result.Error().technicalDetails);
        if(project->revision()!=revision && !script.empty())RecordPython(script);
    }
    void Document::New()
    {
        projectSessionRestored = false;
        if (auto owner = windows.lock()) owner->BindProjectSession({});
        Replace(CreateRef<pl::Project>("Untitled"));
        path.clear();
    }
    void Document::Open(const std::filesystem::path &source)
    {
        Open({},source);
    }
    void Document::Open(Ref<pl::Project> next, const std::filesystem::path &source, std::optional<ProjectSidecars> sidecars)
    {
        if (auto owner = windows.lock()) owner->BindProjectSession({}); // Never write the old project's sidecar during the swap.
        std::unique_ptr<ProjectFilesLock> lock;
        if(!sidecars) {
            lock=std::make_unique<ProjectFilesLock>(source);
            if(!next || lock->Recovered())next=CreateRef<pl::Project>(pl::Project::load(source));
            sidecars=LoadProjectSidecars(source);
        }
        Replace(std::move(next));
        workflowState=std::move(sidecars->workflow);
        path = source;
        importPresets=std::move(sidecars->presets);importRecipes=std::move(sidecars->recipes);importUi=std::move(sidecars->ui);
        std::vector<std::pair<pl::Id,std::shared_ptr<const pl::ImportRecipe>>> legacyImports;
        for(const auto& [id,o]:project->objects())if(const auto* sheet=std::get_if<pl::Worksheet>(&o->data);sheet && sheet->importLinks.empty() && sheet->source.contains("recipe_fingerprint") && sheet->source.contains("path") && sheet->source.contains("fingerprint")) {
            if(auto saved=importRecipes.find(sheet->source.at("recipe_fingerprint"));saved!=importRecipes.end())legacyImports.emplace_back(id,saved->second);
        }
        for(const auto& [sheet,recipe]:legacyImports)Execute(pl::migrateImportLink(*project,sheet,*recipe));
        auto analysisMigration=pl::migrateAnalysisInputs(*project,workflowState.acceptedRecipes);const bool migratedAnalysis=!analysisMigration.empty();
        if(migratedAnalysis)Execute(std::move(analysisMigration));
        if(!legacyImports.empty() || migratedAnalysis)undo->Clear();
        pythonTrusted=!HasPython();
#if DS_PYTHON_CAPI_AVAILABLE
        if(HasPython() && !source.empty()) {
            try {pythonTrusted=PythonBinding::TrustedFile(source);}
            catch(const std::exception&){pythonTrusted=false;}
        }
#endif
        InstallPythonEvaluator();
        // The GUI has no manual-recalculation mode. Older builds wrote recovery files from operation snapshots (auto off);
        // reopening them left every Auto formula Dirty for good (owner test 2026-12-06). Untrusted Python formulas stay Blocked.
        if(!project->autoRecompute())project->setAutoRecompute(true);
        projectSessionRestored = false;
        for(const auto& [id,object]:project->objects())if(const auto* layer=std::get_if<pl::Layer>(&object->data)) {
            const auto& reader=layer->view.reader;
            if(reader.enabled || reader.tool!=plot::PlotTool::Pointer || reader.Points()[0] || reader.Points()[1]) {
                graphViews.emplace(id,layer->view);
                if(!readerSourceLayer || reader.enabled)readerSourceLayer=id;
            }
        }
        if(readerSourceLayer) {
            const auto readout=ReaderReadout(readerSourceLayer);
            const auto& point=graphViews.at(readerSourceLayer).reader.cursor?readout.second:readout.first;
            if(point.status==pl::ReaderStatus::Ready)SelectRow(point.worksheet,point.rowIndex,readerSourceLayer,false,point.curve);
        }
        if (auto owner = windows.lock()) {
            const auto result = owner->LoadProjectSession(source);
            if (!result) throw std::runtime_error(result.Error().userMessage + ": " + result.Error().technicalDetails);
            auto session = source; session += L".windows.json";
            projectSessionRestored = std::filesystem::exists(session);
            owner->BindProjectSession(source);
        }
    }
    namespace {
    void StoreGraphViews(pl::Project& project,const std::map<pl::Id,plot::PlotViewState>& graphViews) {
        std::vector<pl::Object> views;
        for(const auto& [id,view]:graphViews)if(project.objects().contains(id)) {
            pl::Id layerId=id;if(!std::holds_alternative<pl::Layer>(project.object(id).data)){const auto layers=project.children(id);if(layers.empty())continue;layerId=layers.front();}auto layer=project.object(layerId);
            if(!plot::StoredViewEqual(std::get<pl::Layer>(layer.data).view,view)){std::get<pl::Layer>(layer.data).view=CapturePublicationView(view);views.push_back(std::move(layer));}
        }
        if(!views.empty())project.change("Graph view",std::move(views)).apply(project);
    }
    }
    std::function<void(const Path&)> Document::RecoverySnapshot() const
    {
        Ref<pl::Project> snapshot=project->operationSnapshot();
        StoreGraphViews(*snapshot,graphViews);
        std::vector<pl::Object> updates;
        for (const auto& [id,source]:scriptDrafts) if(snapshot->objects().contains(id)) {
            auto object=snapshot->object(id); std::get<pl::Script>(object.data).source=source; updates.push_back(std::move(object));
        }
        if(!updates.empty()) snapshot->change("Recover script drafts",std::move(updates)).apply(*snapshot);
        updates.clear();
        for (const auto& [id,parameters]:scriptParameterDrafts) if(snapshot->objects().contains(id)) {
            auto object=snapshot->object(id); std::get<pl::Script>(object.data).parameters=parameters; updates.push_back(std::move(object));
        }
        auto root=snapshot->object(snapshot->root()); std::get<pl::Folder>(root.data).pythonHistory=pythonHistory; updates.push_back(std::move(root));
        snapshot->change("Recover Python workspace",std::move(updates)).apply(*snapshot);
        ProjectSidecars sidecars{workflowState,importPresets,importRecipes,importUi};
        if(workflow) {
            sidecars.workflow.recipe=workflow->panel.Recipe();sidecars.workflow.analysisOpen=workflow->panel.open;
            sidecars.workflow.previewView=CapturePublicationView(workflow->panel.previewView);
            sidecars.workflow.residualView=CapturePublicationView(workflow->panel.residualView);
        }
        std::erase_if(sidecars.workflow.acceptedRecipes,[&](const auto& item){return !snapshot->objects().contains(item.first);});
        std::erase_if(sidecars.workflow.batches,[&](const auto& item){return !BatchStateCurrent(*snapshot,item.first);});
        return [snapshot=std::move(snapshot),sidecars=std::move(sidecars),automatic=project->autoRecompute()](const Path& target) {
            SaveProjectFiles(target.Native(),[&](const auto& staged) {
                snapshot->stageSave(target.Native(),staged,automatic);
                SaveWorkflowState(staged,sidecars.workflow);
                auto imports=staged;imports+=".imports.json";SaveImportPresets(imports,sidecars.presets,&sidecars.ui,&sidecars.recipes);
                return true;
            });
        };
    }
    void Document::Save(const std::filesystem::path &destination)
    {
        if(workflow)workflow->StoreState();
        std::erase_if(workflowState.acceptedRecipes,[&](const auto& item){return !project->objects().contains(item.first);});
        std::erase_if(workflowState.batches,[&](const auto& item){return !BatchStateCurrent(*project,item.first);});
        for(const auto& [id,source]:scriptDrafts)if(project->objects().contains(id) && std::get<pl::Script>(project->object(id).data).source!=source)SaveScript(project->object(id).name,source,id);
        scriptDrafts.clear();
        std::vector<pl::Object> updates;
        for(const auto& [id,parameters]:scriptParameterDrafts)if(project->objects().contains(id) && std::get<pl::Script>(project->object(id).data).parameters!=parameters){auto object=project->object(id);std::get<pl::Script>(object.data).parameters=parameters;updates.push_back(std::move(object));}
        scriptParameterDrafts.clear();
        if(!updates.empty())Execute(project->change("Save Python workspace",std::move(updates)));
        // View and history persistence must not change revisions underneath existing undo commands.
        auto snapshot=project->operationSnapshot();
        StoreGraphViews(*snapshot,graphViews);
        auto root=snapshot->object(snapshot->root());auto& history=std::get<pl::Folder>(root.data).pythonHistory;
        if(history!=pythonHistory){history=pythonHistory;snapshot->change("Save Python history",{std::move(root)}).apply(*snapshot);}
        auto presets=destination;presets+=".imports.json";
        const bool saveImports=!importPresets.empty() || !importRecipes.empty() || importUi.open || std::filesystem::exists(presets);
        SaveProjectFiles(destination,[&](const auto& staged) {
            snapshot->stageSave(destination,staged,project->autoRecompute());
            SaveWorkflowState(staged,workflowState);
            if(saveImports){auto imports=staged;imports+=".imports.json";SaveImportPresets(imports,importPresets,&importUi,&importRecipes);}
            return saveImports;
        });
        workflowDirty=false;
        if (auto owner = windows.lock()) {
            const auto result = owner->SaveProjectSession(destination, owner->CaptureProjectSession());
            if (!result) throw std::runtime_error(result.Error().userMessage + ": " + result.Error().technicalDetails);
            owner->BindProjectSession(destination);
        }
        importPresetsDirty=false;
        path = destination;
        recovered=false;
        undo->MarkClean();
        if(pythonTrusted && HasPython()) {
#if DS_PYTHON_CAPI_AVAILABLE
            if(PythonInterpreter::IsRuntimeInitialized())PythonBinding::RememberTrustedFile(path);
#endif
        }
    }
    PlotWorkflow& Document::Workflow() {
        if(!dataJobs){dataJobs=CreateRef<JobSystem>(bus,1);ownsDataJobs=true;}
        if(!workflow)workflow=std::make_unique<PlotWorkflow>(*this,dataJobs);
        return *workflow;
    }
    std::shared_ptr<const pl::GraphSnapshot> Document::SnapshotGraph(pl::Id graph,std::optional<std::array<double,2>> sizeMm) const {
        auto found=graphViews.find(project->children(graph).front());if(found==graphViews.end())found=graphViews.find(graph);return PublicationSnapshot(*project,graph,found==graphViews.end()?nullptr:&found->second,sizeMm,&graphViews);
    }
    pl::Id Document::Create(pl::Id parent, int type, std::string name)
    {
        if(name.find_first_not_of(" \t\r\n")==name.npos)throw std::invalid_argument("folder.name: a name is required");
        auto id = project->reserveId();
        pl::Object object{id, parent, std::move(name)};
        switch (type)
        {
        case 0:
            object.data = pl::Folder{};
            break;
        case 1:
            object.data = pl::Workbook{};
            break;
        case 2:
            object.data = pl::Worksheet{};
            break;
        case 8:
            object.data = pl::Note{};
            break;
        default:
            throw std::invalid_argument("Unsupported explorer object");
        }
        Execute(project->change("Create object", {std::move(object)}));
        return id;
    }
    void Document::Rename(pl::Id id, std::string name)
    {
        if(name.find_first_not_of(" \t\r\n")==name.npos)throw std::invalid_argument("folder.name: a name is required");
        auto object = project->object(id);
        const bool plotObject=object.data.index()>=4 && object.data.index()<=6;
        object.name = std::move(name);
        Execute(project->change("Rename object", {std::move(object)}));
        if(plotObject)RecordPython("project.by_id("+std::to_string(id)+").name = "+PythonString(project->object(id).name));
    }
    std::vector<pl::Id> Document::RemovalIds(pl::Id id) const
    {
        if (id == project->root())
            throw std::invalid_argument("The project root cannot be deleted");
        (void)project->object(id);
        std::set<pl::Id> remove{id};
        bool changed = true;
        while (changed)
        {
            changed = false;
            for (const auto &[key, o] : project->objects())
            {
                bool dependent = remove.contains(o->parent);
                if (const auto *p = std::get_if<pl::Plot>(&o->data))
                    for (auto input : {p->worksheet, p->x, p->y, p->z, p->yError, p->label, p->xError, p->xErrorPlus, p->yErrorPlus})
                        dependent |= input && remove.contains(input);
                if (const auto *c = std::get_if<pl::Column>(&o->data))
                {
                    if(c->producer) {
                        for(auto input:c->producer->inputs)dependent|=remove.contains(input);
                        for(const auto& out:c->producer->outputs)dependent|=remove.contains(out.column);
                        dependent|=remove.contains(c->producer->recipe.graphCurve);
                    }
                    dependent |= c->errorOf && remove.contains(c->errorOf);
                    if (c->formula) {
                        for (const auto &[name, input] : c->formula->bindings) dependent |= remove.contains(input);
                        for (auto input:c->formula->scriptInputs) dependent |= remove.contains(input);
                    }
                    for(const auto& [row,formula]:c->cellFormulas)for(const auto& [token,input]:formula.bindings)dependent |= remove.contains(input);
                }
                if (dependent)
                    changed |= remove.insert(key).second;
            }
        }
        return {remove.begin(), remove.end()};
    }
    void Document::Delete(pl::Id id)
    {
        if(std::holds_alternative<pl::Layer>(project->object(id).data)){RemoveLayer(id);return;}
        const auto& object=project->object(id);const auto line=std::holds_alternative<pl::Column>(object.data)?"del project.by_id("+std::to_string(object.parent)+")["+PythonString(object.name)+"]":object.data.index()>=4 && object.data.index()<=6?"project.by_id("+std::to_string(id)+").remove()":"";
        DeleteObjects({id});
        if(!line.empty())RecordPython(line);
    }
    // OWN1210-10: removing a layer keeps the graph consistent: the last layer stays, links to the removed layer are cut,
    // and another layer becomes active; one undo step, same path for GUI and Python (Layer.remove).
    void Document::RemoveLayer(pl::Id layer) {
        const auto graph=project->object(layer).parent;const auto siblings=project->children(graph);
        if(siblings.size()<2)throw std::invalid_argument("A graph keeps at least one layer; delete the graph instead.");
        if(std::get<pl::Graph>(project->object(graph).data).layoutLocked)throw std::invalid_argument("plot.layout.locked: unlock the layout to remove a layer.");
        bool activate=std::get<pl::Layer>(project->object(layer).data).active;
        std::vector<pl::Object> updates;
        for(auto id:siblings)if(id!=layer) {
            auto object=project->object(id);auto& l=std::get<pl::Layer>(object.data);bool changed=false;
            for(auto* link:{&l.sharedX,&l.sharedY,&l.insetOf})if(*link==layer){*link=0;changed=true;}
            if(activate){l.active=true;activate=false;changed=true;}
            if(changed)updates.push_back(std::move(object));
        }
        Execute(project->change("Remove layer",std::move(updates),RemovalIds(layer)));
        RecordPython("project.by_id("+std::to_string(layer)+").remove()");
    }
    void Document::DeleteObjects(const std::vector<pl::Id>& objects) {
        if(objects.empty())return;
        std::set<pl::Id> deletion;
        for(auto id:objects){const auto ids=RemovalIds(id);deletion.insert(ids.begin(),ids.end());}
        Execute(project->change("Delete objects and confirmed dependents",{},{deletion.begin(),deletion.end()}));
    }
    std::vector<pl::Id> Document::DuplicateObjects(const std::vector<pl::Id>& ids,pl::Id folder) {
        std::map<pl::Id,std::vector<pl::Id>> targets;
        for(auto id:ids) {
            if(!project->objects().contains(id))throw std::invalid_argument("The copied item no longer exists");
            targets[folder?folder:project->object(id).parent].push_back(id);
        }
        std::vector<pl::Id> created;
        for(const auto& [target,sources]:targets)Execute(pl::duplicateObjects(*project,sources,target,&created));
        return created;
    }
    void Document::MoveObjects(const std::vector<pl::Id>& ids,pl::Id folder) {
        if(!std::holds_alternative<pl::Folder>(project->object(folder).data))throw std::invalid_argument("folder.move: destination must be a folder");
        std::set<pl::Id> selected(ids.begin(),ids.end());std::vector<pl::Object> updates;
        for(auto id:selected) {
            const auto& object=project->object(id);
            if(id==project->root() || !std::holds_alternative<pl::Folder>(project->object(object.parent).data) || pl::inFolder(*project,folder,id))
                throw std::invalid_argument("folder.move: invalid source or folder cycle");
            bool nested=false;for(auto parent=object.parent;parent;parent=project->object(parent).parent)nested|=selected.contains(parent);
            if(!nested && object.parent!=folder){auto moved=object;moved.parent=folder;updates.push_back(std::move(moved));}
        }
        if(!updates.empty())Execute(project->change("Move selected objects",std::move(updates)));
    }
    pl::Id Document::SaveTagView(pl::SavedTagView view) {
        const auto id=view.id;Execute(pl::saveTagView(*project,std::move(view)));
        return id?id:pl::savedTagViews(*project).back().id;
    }
    void Document::RemoveTagView(pl::Id id) {Execute(pl::removeTagView(*project,id));}
    void Document::EnterSubproject(pl::Id id) {Execute(pl::enterSubproject(*project,id));}
    void Document::SetNote(pl::Id id,std::string text,std::uint64_t gesture) {
        auto object=project->object(id);auto& note=std::get<pl::Note>(object.data);
        if(note.text==text)return;note.text=std::move(text);
        Execute(project->change("Edit note",{std::move(object)}),gesture,id);
    }
    void Document::ResizeRows(pl::Id id, std::optional<std::size_t> eraseRow)
    {
        auto sheet = project->object(id);
        auto &rows = std::get<pl::Worksheet>(sheet.data).rows;
        if (eraseRow)
        {
            if (*eraseRow >= rows.size())
                throw std::out_of_range("Select a row to delete");
            rows.erase(rows.begin() + *eraseRow);
        }
        else
            rows.push_back(project->reserveId());
        std::vector<pl::Object> updates{sheet};
        for (auto column : project->children(id))
        {
            auto o = project->object(column);
            auto &c = std::get<pl::Column>(o.data);
            if(eraseRow)c.cellFormulas.erase(std::get<pl::Worksheet>(project->object(id).data).rows[*eraseRow]);
            std::visit(
                [&](auto &values)
                {
                    if (eraseRow)
                        values.erase(values.begin() + *eraseRow);
                    else
                    {
                        using T = typename std::decay_t<decltype(values)>::value_type;
                        if constexpr (std::is_same_v<T, double>)
                            values.push_back(std::numeric_limits<double>::quiet_NaN());
                        else
                            values.emplace_back();
                    }
                },
                c.values());
            updates.push_back(std::move(o));
        }
        Execute(project->change(eraseRow ? "Delete row" : "Add row", std::move(updates)));
    }
    pl::Id Document::AddColumn(pl::Id sheet, bool text)
    {
        const auto count = std::get<pl::Worksheet>(project->object(sheet).data).rows.size();
        pl::Column column;
        if (text)
            column.values() = std::vector<std::string>(count);
        else
            column.values() = std::vector<double>(count, std::numeric_limits<double>::quiet_NaN());
        column.role=text?pl::Role::Label:pl::Role::Y;
        const auto id = project->reserveId();
        Execute(project->change("Add column", {{id, sheet, "C" + std::to_string(id), 0, std::move(column), id}}));
        RecordPython("project.by_id("+std::to_string(sheet)+").add_column('C"+std::to_string(id)+"')");
        return id;
    }
    pl::Id Document::AddGraph(pl::Id folder, pl::Id sheet, pl::Id x, pl::Id y, pl::Id error)
    {
        const auto graph = project->reserveId(), layer = project->reserveId(), series = project->reserveId();
        pl::Layer l;
        l.spec.x.label = x ? project->object(x).name : "Row";
        l.spec.y.label = project->object(y).name;
        l.spec.autoFit = plot::AutoFit::Once;
        l.spec.legend.outside = false; l.spec.legend.position = plot::LegendPosition::TopRight;
        pl::Plot p{sheet, x, y, 0, error};
        p.kind = plot::SeriesKind::LineScatter;
        p.style.marker = plot::Marker::Circle;
        Execute(project->change("Create graph", {{graph, folder, NextName(4, "Graph"), 0, pl::Graph{}},
                                                 {layer, graph, "Layer1", 0, l},
                                                 {series, layer, project->object(y).name, 0, p}}));
        return graph;
    }
    void Document::ClearCells(pl::Id sheet, const std::vector<pl::Id>& columns, const std::vector<pl::Id>& rowIds) {
        auto& p = *project; const auto& rows = std::get<pl::Worksheet>(p.object(sheet).data).rows;
        if (columns.empty()) throw std::invalid_argument("Select cells or columns first.");
        for (auto column : columns) if (p.object(column).parent != sheet || !std::holds_alternative<pl::Column>(p.object(column).data)) throw std::invalid_argument("Selected column belongs to another worksheet.");
        const std::set<pl::Id> selectedRows(rowIds.begin(), rowIds.end());
        std::vector<std::pair<std::size_t,std::size_t>> runs;
        std::size_t found = 0;
        for (std::size_t row = 0; row < rows.size(); ++row) if (rowIds.empty() || selectedRows.contains(rows[row])) {
            ++found;
            if (p.rowVisible(sheet, row)) { if (runs.empty() || runs.back().second != row) runs.emplace_back(row, row + 1); else ++runs.back().second; }
        }
        if (!rowIds.empty() && found != selectedRows.size()) throw std::invalid_argument("Unknown worksheet row ID.");
        auto group = undo->ScopedGroup("Clear cells");
        try {
            for (auto column : columns) for (const auto& [first,end] : runs) {
                const auto& c = std::get<pl::Column>(p.object(column).data);
                Execute(p.setCells(column, first, c.values().index() == 0 ? pl::Values{std::vector<double>(end-first, std::numeric_limits<double>::quiet_NaN())} : pl::Values{std::vector<std::string>(end-first)}));
            }
            const auto result = group.Commit(); if (!result) throw std::runtime_error(result.Error().technicalDetails);
        } catch (...) { (void)group.Cancel(); throw; }
    }
    std::string Document::NextName(std::size_t type, std::string_view prefix, pl::Id parent) const {
        for (unsigned i = 1;; ++i) {
            auto name = std::string(prefix) + std::to_string(i);
            if (std::none_of(project->objects().begin(), project->objects().end(), [&](const auto& entry) {
                const auto& o = *entry.second; return o.data.index() == type && (!parent || o.parent == parent) && o.name == name;
            })) return name;
        }
    }
    pl::Id Document::AddSeries(pl::Id graph, pl::Id sheet, pl::Id x, pl::Id y, pl::Id error)
    {
        const auto layer = pl::activeLayer(*project,graph);
        pl::Plot p{sheet, x, y, 0, error};
        p.kind = plot::SeriesKind::LineScatter;
        const auto id = project->reserveId();
        Execute(project->change("Add series", {{id, layer, project->object(y).name, 0, p}}));
        return id;
    }
    static const char* LayerAxesName(pl::LayerAxes axes) {
        static constexpr const char* names[]{"right_y","top_x","top_x_right_y","offset_left_y","offset_right_y","bottom_x_right_y"};
        return names[static_cast<int>(axes)];
    }
    static pl::LayerAxes ParseLayerAxes(std::string_view name) {
        for(int i=0;i<6;++i)if(name==LayerAxesName(static_cast<pl::LayerAxes>(i)))return static_cast<pl::LayerAxes>(i);
        throw std::invalid_argument("plot.layer.axes: expected right_y, top_x, top_x_right_y, offset_left_y, offset_right_y or bottom_x_right_y");
    }
    pl::Id Document::AddLayer(pl::Id graph,std::string name,const std::map<pl::Id,plot::PlotViewState>* views,pl::LayerAxes axes) {
        const auto before=project->children(graph);
        Execute(pl::createOverlayLayer(*project,graph,name,views?views:&graphViews,axes));
        for(auto id:project->children(graph))if(std::find(before.begin(),before.end(),id)==before.end()) {
            RecordPython("project.by_id("+std::to_string(graph)+").layers.new("+PythonString(name)+(axes==pl::LayerAxes::RightY?std::string():std::string(", axes='")+LayerAxesName(axes)+"'")+")");
            return id;
        }
        throw std::logic_error("Add layer did not create a layer");
    }
    void Document::ToggleOppositeAxis(pl::Id layer,bool top) {
        auto object=project->object(layer);auto& spec=std::get<pl::Layer>(object.data).spec;auto& axis=top?spec.top:spec.right;
        if(axis)axis->visible=!axis->visible;
        else {axis=top?spec.x:spec.y;axis->visible=true;axis->grid=axis->minorGrid=false;axis->labelsVisible=false;axis->title.show=false;}
        spec.customAxes=true;
        Execute(project->change(top?"Toggle top axis":"Toggle right axis",{std::move(object)}));
        RecordPython("project.by_id("+std::to_string(layer)+").toggle_axis("+(top?"'top'":"'right'")+")");
    }
    void Document::ArrangeLayers(pl::Id graph,unsigned columns,bool sharedX,bool sharedY) {
        Execute(pl::arrangeLayers(*project,graph,columns,sharedX,sharedY));
        RecordPython("project.by_id("+std::to_string(graph)+").arrange_layers("+std::to_string(columns)+", shared_x="+(sharedX?"True":"False")+", shared_y="+(sharedY?"True":"False")+")");
    }
    pl::Id Document::PlotColumns(pl::Id sheet, const std::vector<pl::Id>& selected, plot::SeriesKind kind,
                                 pl::Id graph, pl::Id explicitX, pl::Id error, const std::vector<plot::ColumnMapping>& mappings)
    {
        if (kind != plot::SeriesKind::Line && kind != plot::SeriesKind::Scatter && kind != plot::SeriesKind::LineScatter && kind != plot::SeriesKind::Column && !plot::IsChart(kind))
            throw std::invalid_argument("Choose a 2D plot type; use the X/Y/Z gallery for spatial data");
        auto& p = *project;
        auto overrides=mappings;
        for(auto column:selected) if(explicitX || error) {
            auto found=std::find_if(overrides.begin(),overrides.end(),[&](const auto& m){return m.y==column;});
            if(found==overrides.end()){overrides.push_back({column});found=std::prev(overrides.end());}
            if(explicitX && !found->x)found->x=explicitX;
            if(error && !found->yError)found->yError=error;
        }
        const auto pairing=pl::resolvePlotColumns(p,sheet,selected,kind,overrides);
        if(!pairing.valid())throw std::invalid_argument("plot.columns.mapping: "+pairing.issues.front().message);
        auto group = undo->ScopedGroup(graph ? "Add Plot to Layer" : "Plot selected columns");
        bool historyHasGraph=graph!=0;
        bool added = false;
        try {
            for (const auto& source:pairing.series) {
                const auto column=source.y,x=source.x,error=source.yError;
                const auto& c=std::get<pl::Column>(p.object(column).data);
                pl::Id addedSeries = 0;
                if (!graph) graph = AddGraph(p.object(p.object(sheet).parent).parent, sheet, x, column, error);
                else addedSeries = AddSeries(graph, sheet, x, column, error);
                const auto layer = addedSeries?p.object(addedSeries).parent:pl::activeLayer(p,graph);
                auto o = p.object(addedSeries ? addedSeries : p.children(layer).front()); auto& series = std::get<pl::Plot>(o.data);
                series.kind = kind;series.xError=source.xError;series.label=source.label;
                const auto colorIndex = p.children(layer).size() - 1;
                series.style.color = plot::ResolveColor(series.style.color, series.style.colorRole, std::get<pl::Layer>(p.object(layer).data).spec.palette, colorIndex);
                if (series.style.color[3] < 0) series.style.color = plot::ScientificColor(colorIndex);
                series.style.marker = kind == plot::SeriesKind::Line || kind == plot::SeriesKind::Column || kind >= plot::SeriesKind::HorizontalStep ? plot::Marker::None : plot::Marker::Circle;
                series.style.markerAuto = false; series.group = "Worksheet selection";
                if(kind==plot::SeriesKind::Box)series.style.offsetX=static_cast<double>(p.children(layer).size()-1);
                if(kind==plot::SeriesKind::Waterfall) {const auto& values=std::get<std::vector<double>>(c.values());double lo=0,hi=0;for(double value:values)if(std::isfinite(value)){lo=std::min(lo,value);hi=std::max(hi,value);}series.style.offsetY=(hi>lo?hi-lo:1)*.2*(p.children(layer).size()-1);}
                Execute(p.change("Plot type", {std::move(o)})); added = true;
                // Adding curves preserves the layer's edited axes and linked-axis units.
                if(!addedSeries) {
                auto settings=p.object(layer);auto& spec=std::get<pl::Layer>(settings.data).spec;
                spec.x.unit=x?std::get<pl::Column>(p.object(x).data).units:"";spec.y.unit=c.units;
                if(plot::IsHorizontalBar(kind)){spec.y.label=x?p.object(x).name:"Category";spec.x.label=p.object(column).name;std::swap(spec.x.unit,spec.y.unit);}
                if(kind==plot::SeriesKind::PercentBar || kind==plot::SeriesKind::PercentColumn)(plot::IsHorizontalBar(kind)?spec.x:spec.y).unit="%";
                if(kind==plot::SeriesKind::Histogram){spec.x.label=p.object(column).name;spec.x.unit=c.units;spec.y.label="Count";spec.y.unit="";}
                if(kind==plot::SeriesKind::Box){spec.x.label="Series";spec.x.unit="";}
                Execute(p.change("Plot axes",{std::move(settings)}));
                }
            }
            if (!added) throw std::invalid_argument("Select at least one numeric Y column first.");
            const auto result = group.Commit(); if (!result) throw std::runtime_error(result.Error().technicalDetails);
            for(const auto& source:pairing.series) {
                const auto column=source.y,x=source.x,error=source.yError;
                const char* names[]={"line","scatter","line+symbol","error","surface","scatter3d","line3d","heatmap","column","bar","stacked-column","percent-column","stacked-bar","percent-bar","histogram","box","area","waterfall","error-band","horizontal-step","vertical-step","spline"};const char* name=names[static_cast<int>(kind)];
                const auto object=[](pl::Id id){return id?"project.by_id("+std::to_string(id)+")":std::string("None");};
                RecordPython((historyHasGraph?object(pl::activeLayer(p,graph))+".curves.add(":"plot(")+object(x)+", "+object(column)+", kind='"+name+"', y_error="+object(error)+", x_error="+object(source.xError)+", label="+object(source.label)+")");
                historyHasGraph=true;
            }
            return graph;
        } catch (...) { (void)group.Cancel(); throw; }
    }
    pl::Id Document::DropColumns(const pl::ColumnDrop& request) {
        auto result=pl::dropColumns(*project,request);
        Execute(std::move(result.operation));
        std::string script="import _sst_plotlab as _pl\n_drop = _pl.ColumnDrop()\n_drop.project_id = project._native.project_id\n_drop.column_ids = [";
        for(auto id:request.columns)script+=std::to_string(id)+",";
        const char* targets[]={"ExistingLayer","NewLayer","NewGraph"};
        script+="]\n_drop.target = _pl.ColumnDropTarget."+std::string(targets[static_cast<int>(request.target)])+"\n_drop.graph_id = "+std::to_string(request.graph)+"\n_drop.layer_id = "+std::to_string(request.layer)+"\n_drop_mappings = []\n";
        for(const auto& mapping:request.mappings) {
            script+="_m = _pl.ColumnMapping()\n_m.y = "+std::to_string(mapping.y)+"\n";
            for(const auto& [key,value]:{std::pair{"x",mapping.x},{"y_error",mapping.yError},{"x_error",mapping.xError},{"label",mapping.label},{"z",mapping.z}})
                if(value)script+="_m."+std::string(key)+" = "+std::to_string(*value)+"\n";
            script+="_drop_mappings.append(_m)\n";
        }
        RecordPython(script+"_drop.mappings = _drop_mappings\nproject._native.drop_columns(_drop)");
        return result.graph;
    }
    void Document::SelectRow(pl::Id sheet, std::size_t row, pl::Id view, bool toggle, pl::Id series)
    {
        const auto &rows = std::get<pl::Worksheet>(project->object(sheet).data).rows;
        auto selected = project->selection();
        if (!toggle || selected.worksheet != sheet)
            selected.rows.clear();
        const auto id = rows.at(row);
        const auto it = std::find(selected.rows.begin(), selected.rows.end(), id);
        if (it == selected.rows.end())
            selected.rows.push_back(id);
        else
            selected.rows.erase(it);
        selected.worksheet = sheet;
        selected.plot = series;
        selected.sourceView = view;
        selected.correlation = ++correlation;
        project->select(std::move(selected));
    }

    void Document::EndReader() {
        for(auto& [id,view]:graphViews){view.reader.enabled=false;view.reader.tool=plot::PlotTool::Pointer;}
        // LAP-44: the ended tool no longer pins its layer. The next tool went to the layer of the previous one (Arrow drawn on Layer1
        // after Layer2 was made active); ReaderLayer now falls back to a layer that still shows reader points, else the active layer.
        readerSourceLayer=0;
    }
    void Document::SetTool(pl::Id layer,plot::PlotTool tool) {
        const auto& source=std::get<pl::Layer>(project->object(layer).data);
        EndReader();
        graphViews.try_emplace(layer,source.view).first->second.reader.tool=tool;readerSourceLayer=layer;
    }
    pl::Id Document::ReaderLayer(pl::Id graph) const {
        const auto valid=[&](pl::Id id) {return project->objects().contains(id) && graphViews.contains(id) &&
            std::holds_alternative<pl::Layer>(project->object(id).data) && (!graph || project->object(id).parent==graph);};
        if(valid(readerSourceLayer))return readerSourceLayer;
        for(const auto& [id,view]:graphViews)if(valid(id) && (view.reader.enabled || view.reader.tool!=plot::PlotTool::Pointer || view.reader.Points()[0] || view.reader.Points()[1]))return id;
        return 0;
    }
    void Document::ReaderMode(pl::Id layer,bool enabled,int cursor,bool linkedX) {
        if(cursor<0 || cursor>1)throw std::invalid_argument("Reader cursor must be 0 (A) or 1 (B)");
        const auto& source=std::get<pl::Layer>(project->object(layer).data);
        if(enabled)EndReader();
        auto& state=graphViews.try_emplace(layer,source.view).first->second.reader;
        state.enabled=enabled;state.cursor=cursor;state.linkedX=linkedX;readerSourceLayer=layer;
    }
    pl::ReaderPoint Document::ReaderPick(pl::Id layer,pl::Id curve,pl::Id row,int cursor,bool toggle) {
        if(cursor<0 || cursor>1)throw std::invalid_argument("Reader cursor must be 0 (A) or 1 (B)");
        const auto& source=std::get<pl::Layer>(project->object(layer).data);
        if(project->object(project->object(curve).parent).parent!=project->object(layer).parent)throw std::invalid_argument("Reader curve belongs to another graph");
        const auto point=pl::readPoint(*project,plot::PointReference{curve,row},&graphViews);
        if(point.status!=pl::ReaderStatus::Ready)throw std::invalid_argument(pl::readerStatusText(point.status));
        auto& state=graphViews.try_emplace(layer,source.view).first->second.reader;
        state.SetPoint(cursor,plot::PointReference{curve,row,point.rowIndex});state.cursor=cursor;readerSourceLayer=layer;
        SelectRow(point.worksheet,point.rowIndex,layer,toggle,curve);
        return point;
    }
    pl::ReaderReadout Document::ReaderReadout(pl::Id layer) const {
        const auto it=graphViews.find(layer);
        return pl::readPoints(*project,it!=graphViews.end()?it->second.reader:std::get<pl::Layer>(project->object(layer).data).view.reader,&graphViews);
    }

    void Document::PollDataOperation() {
        (void)PollImport();
        PollPythonJobs();
        if(workflow)(void)workflow->templateJobs.Poll(); // publishes template replay / fit recalculation jobs
        if(!dataJob) return;
        const auto status=dataJobs->GetJob(dataJob);
        if(!status || status->status==JobStatus::Queued || status->status==JobStatus::Running) return;
        auto work=std::static_pointer_cast<DataJob>(dataWork);
        try {
            if(status->status!=JobStatus::Completed) throw std::runtime_error(status->errorMessage);
            if(project!=work->base || project->revision()!=work->revision) throw std::runtime_error("Project changed while data job was running; retry operation");
            std::vector<pl::Id> created;
            const auto parent=work->tagEdit?project->root():project->object(work->request.worksheet).parent;
            const auto before=project->children(parent);
            project->acceptOperationSnapshot(*work->snapshot);
            Execute(std::move(*work->operation));
            if(!work->tagEdit && work->request.action==pl::DataAction::Sort && work->request.keys.size()==1 && !work->request.columnOnly) {
                const auto [column,descending]=work->request.keys.front();RecordPython("project.by_id("+std::to_string(work->request.worksheet)+").sort(project.by_id("+std::to_string(column)+"), descending="+(descending?"True":"False")+")");
            }
            for(auto id:project->children(parent)) if(std::find(before.begin(),before.end(),id)==before.end()) created.push_back(id);
            dataResult={DataState::Completed,dataJob,work->elapsedMs,std::move(created)};
        } catch(const std::exception& e) {dataResult={};dataResult.error=status->status==JobStatus::Completed?WorksheetError::Conflict:WorksheetError::Validation;dataResult.message=e.what();}
        work->operation.reset();work->snapshot.reset();work->base.reset();work->request={};
        dataJob=0;dataWork.reset();
    }
    void Document::SetColumnValues(pl::Id column, pl::Formula definition) {
        WorksheetCommand(pl::SetColumnValues{column, std::move(definition)});
    }
    DataResult Document::DataStatus() {
        PollDataOperation();return dataJob?DataResult{DataState::Running,dataJob}:dataResult;
    }
    DataResult Document::WorksheetCommand(pl::DataRequest request,bool wait) {
        PollDataOperation();if(dataJob)throw std::invalid_argument("A data operation is running");
        if(!dataJobs){dataJobs=CreateRef<JobSystem>(bus,1);ownsDataJobs=true;}
        auto work=CreateRef<DataJob>();work->snapshot=project->operationSnapshot();work->base=project;work->revision=project->revision();work->request=std::move(request);
        dataWork=work;dataResult={};dataJob=dataJobs->Submit(work);
        if(!dataJob){dataWork.reset();throw std::runtime_error("Could not submit data job");}
        if(!wait)return {DataState::Running,dataJob};
        while(dataJob){PollDataOperation();if(dataJob)std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        return dataResult;
    }
    DataResult Document::TagCommand(pl::TagEdit edit,bool wait) {
        PollDataOperation();if(dataJob)throw std::invalid_argument("A data operation is running");
        if(!dataJobs){dataJobs=CreateRef<JobSystem>(bus,1);ownsDataJobs=true;}
        auto work=CreateRef<DataJob>();work->snapshot=project->operationSnapshot();work->base=project;work->revision=project->revision();work->tagEdit=std::move(edit);
        dataWork=work;dataResult={};dataJob=importContext?importContext->SubmitJob(work):dataJobs->Submit(work);
        if(!dataJob){dataWork.reset();throw std::runtime_error("Could not submit tag job");}
        if(!wait)return {DataState::Running,dataJob};
        if(importContext)(void)importContext->WaitForJob(dataJob);
        while(dataJob){PollDataOperation();if(dataJob)std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        return dataResult;
    }
    void Document::WorksheetCommand(pl::WorksheetEdit request) {
        if(auto* values=std::get_if<pl::SetColumnValues>(&request)) {
            if(values->formula.language==pl::FormulaLanguage::Python) {
                PythonRequest python;python.action=PythonAction::Formula;python.column=values->column;python.worksheet=project->object(values->column).parent;python.source=values->formula.expression;python.formula=values->formula;
                const auto result=WaitPython(SubmitPython(std::move(python)));if(!result.ok)throw std::runtime_error(result.error);return;
            }
            auto& f=values->formula;f.variables.clear();f.scriptInputs.clear();
            const auto& previous=std::get<pl::Column>(project->object(values->column).data).formula;
            if(f.scriptBindings.empty() && previous)f.scriptBindings=previous->scriptBindings;
            if(!f.beforeScript.empty()) {
#if DS_PYTHON_CAPI_AVAILABLE
                if(!PythonInterpreter::IsRuntimeInitialized())throw std::invalid_argument("Embedded Python is unavailable");
                nanobind::gil_scoped_acquire gil;
                auto validator=nanobind::module_::import_("sst_plotlab.formula_script");
                f.variables=nanobind::cast<std::vector<std::string>>(validator.attr("declared")(f.beforeScript));
                f.scriptInputs=nanobind::cast<std::vector<pl::Id>>(validator.attr("inputs")(f.beforeScript));
                std::erase_if(f.scriptBindings,[&](const auto& binding){return std::find(f.scriptInputs.begin(),f.scriptInputs.end(),binding.first)==f.scriptInputs.end();});
                for(auto& id:f.scriptInputs)if(const auto binding=f.scriptBindings.find(id);binding!=f.scriptBindings.end())id=binding->second;
#else
                throw std::invalid_argument("Built without embedded Python (DS_PYTHON_CAPI_AVAILABLE=0): run scripts\\Windows\\Setup.bat, regenerate, rebuild");
#endif
            } else f.scriptBindings.clear();
        }
        Execute(project->worksheetEdit(request));
        if(const auto* values=std::get_if<pl::SetColumnValues>(&request))RecordPython("project.by_id("+std::to_string(values->column)+").set_values("+PythonString(values->formula.expression)+", mode='origin')");
    }
    namespace PythonBinding {
    nlohmann::json DataResponse(const DataResult& r) {
        using Json=nlohmann::json;
        if(r.error)return Json{{"ok",false},{"error",{{"type",*r.error==WorksheetError::Conflict?"conflict":"validation"},{"message",r.message}}}};
        const char* states[]={"idle","running","completed"};Json result={{"state",states[static_cast<unsigned>(r.state)]}};
        if(r.state!=DataState::Idle)result["job_id"]=r.job;
        if(r.state==DataState::Completed){result["elapsed_ms"]=r.elapsedMs;result["worksheet_ids"]=r.worksheets;}
        return Json{{"ok",true},{"result",std::move(result)}};
    }
    std::string WorksheetCommandJson(Document& doc,const std::string& requestJson)
    {
        using Json = nlohmann::json;
        auto& project=doc.project;auto& undo=doc.undo;
        try {
            auto request = Json::parse(requestJson);
            const auto action = request.at("action").get<std::string>();
            for(const auto* key : {"column_id","worksheet_id","parameter_id"}) if(request.contains(key)) {
                const auto& id=request.at(key);
                if(!(id.is_number_unsigned() ? id.get<std::uint64_t>()>0 : id.is_number_integer() && id.get<std::int64_t>()>0))
                    throw std::invalid_argument("Expected positive integer ID");
            }
            Json result = Json::object();
            if(action=="data_status")return DataResponse(doc.DataStatus()).dump();
            if(std::find(std::begin(pl::dataActionNames),std::end(pl::dataActionNames),action)!=std::end(pl::dataActionNames))
                return DataResponse(doc.WorksheetCommand(pl::edges::dataRequest(request),request.value("wait",true))).dump();
            if(action=="analysis_column") {
                const auto id=request.at("column_id").get<pl::Id>();
                result["values_column_units"]=project->analysisValues(id,request.value("exclude_filtered",false));
                const auto& o=project->object(id);result["units"]=std::get<pl::Column>(o.data).units;
                result["row_ids"]=std::get<pl::Worksheet>(project->object(o.parent).data).rows;
            } else if (action == "snapshot") result = Json::parse(project->toJson());
            else if (action == "load_project") doc.Open(CreateRef<pl::Project>(pl::Project::fromJson(request.at("project").dump())), {});
            else if (action == "undo" || action == "redo") {
                auto changed = action == "undo" ? undo->Undo() : undo->Redo();
                if (!changed) throw std::runtime_error(changed.Error().technicalDetails);
            } else if (action == "clear_cells") {
                const auto ids = [&](const char* key) {
                    std::vector<pl::Id> values;
                    if (!request.contains(key) && std::string_view(key) == "row_ids") return values;
                    const auto& input = request.at(key); if (!input.is_array()) throw std::invalid_argument("Expected ID array");
                    for (const auto& value : input) values.push_back(pl::edges::id(value));
                    return values;
                };
                doc.ClearCells(pl::edges::id(request.at("worksheet_id")), ids("column_ids"), ids("row_ids"));
            } else if (action == "paired_x") result["column_id"] = project->pairedX(request.at("column_id").get<pl::Id>());
            else if (action == "render_cell" || action == "copy_cell") {
                const auto& c = std::get<pl::Column>(project->object(request.at("column_id").get<pl::Id>()).data);
                const auto& index = request.at("row_index");
                if (!index.is_number_unsigned() && !(index.is_number_integer() && index.get<std::int64_t>() >= 0)) throw std::invalid_argument("Expected nonnegative row_index");
                const auto row = index.get<std::size_t>();
                if (const auto* values = std::get_if<std::vector<double>>(&c.values()))
                    result["text"] = action == "copy_cell" ? pl::fullPrecision(values->at(row)) : pl::formatValue(values->at(row), c.display);
                else result["text"] = std::get<std::vector<std::string>>(c.values()).at(row);
            } else if(action=="set_column_values") {
                doc.WorksheetCommand(pl::edges::worksheetEdit(request));
            } else if(action=="recompute") {
#if DS_PYTHON_CAPI_AVAILABLE
                std::optional<nanobind::gil_scoped_release> release;
                if(PythonInterpreter::IsRuntimeInitialized() && PyGILState_Check()) release.emplace();
#endif
                doc.Recalculate(request.value("wait",true));
            } else if(action=="recompute_status") {
                const auto& info=project->recomputeInfo(request.at("column_id").get<pl::Id>());
                const char* states[]={"Clean","Dirty","Running","Failed","Blocked"};
                result={{"state",states[static_cast<int>(info.state)]},{"stale",info.stale},{"diagnostic",info.diagnostic},{"runs",info.runs}};
            } else doc.WorksheetCommand(pl::edges::worksheetEdit(request));
            return Json{{"ok",true},{"result",result}}.dump();
        } catch (const std::out_of_range& e) {
            return Json{{"ok",false},{"error",{{"type","not_found"},{"message",e.what()}}}}.dump();
        } catch (const std::exception& e) {
            std::string message=e.what(), type="validation";
            if(message.find("Missing column")!=std::string::npos) type="missing_column";
            else if(message.find("Formula dependency cycle")!=std::string::npos) type="cycle";
            else if(message.find("Domain error at row")!=std::string::npos) type="domain";
            else if(message.find("Recompute column")!=std::string::npos) type="recompute";
            return Json{{"ok",false},{"error",{{"type",type},{"message",message}}}}.dump();
        }
    }
    } // namespace PythonBinding
    void InstallWorksheetPython(Document* active, const std::filesystem::path& pythonRoot)
    {
#if DS_PYTHON_CAPI_AVAILABLE
        namespace nb = nanobind;
        if (!PythonInterpreter::IsRuntimeInitialized()) throw std::runtime_error("Embedded Python is unavailable");
        nb::gil_scoped_acquire gil;
        auto sys=nb::module_::import_("sys");
        auto paths=sys.attr("path");
        const auto raw=(pythonRoot.empty()?std::filesystem::path(SST_PLOTLAB_PYTHON_ROOT):pythonRoot).u8string();
        const auto path=nb::str(reinterpret_cast<const char*>(raw.c_str()));
        if(!nb::cast<bool>(paths.attr("__contains__")(path))) paths.attr("append")(path);
        auto module = nb::module_::import_("_sst_plotlab");
        if (active) module.attr("active_document") = nb::cast(active, nb::rv_policy::reference);
        else if(!nb::hasattr(module,"active_document"))module.attr("active_document")=module.attr("WorksheetSession")();
#else
        (void)active; (void)pythonRoot;
        throw std::runtime_error("Rebuild with embedded Python");
#endif
    }
} // namespace SST::Prototypes::PlotLab

#if DS_PYTHON_CAPI_AVAILABLE
NB_MODULE(_sst_plotlab, module)
{
    using namespace SST;
    using namespace SST::Prototypes::PlotLab;
    SST::PlotEditingPython::Bind<Document>(module);
    auto session=nanobind::class_<Document>(module, "WorksheetSession");
    using namespace nanobind::literals;
    nanobind::enum_<pl::ReaderStatus>(module,"ReaderStatus")
        .value("Empty",pl::ReaderStatus::Empty).value("Ready",pl::ReaderStatus::Ready)
        .value("Missing",pl::ReaderStatus::Missing).value("Hidden",pl::ReaderStatus::Hidden)
        .value("Masked",pl::ReaderStatus::Masked).value("Gap",pl::ReaderStatus::Gap)
        .value("Domain",pl::ReaderStatus::Domain).value("Unsupported",pl::ReaderStatus::Unsupported);
    nanobind::class_<pl::ReaderPoint>(module,"ReaderPoint")
        .def_ro("status",&pl::ReaderPoint::status).def_ro("curve_id",&pl::ReaderPoint::curve)
        .def_ro("row_id",&pl::ReaderPoint::row).def_ro("row_index",&pl::ReaderPoint::rowIndex)
        .def_ro("worksheet_id",&pl::ReaderPoint::worksheet).def_ro("layer_id",&pl::ReaderPoint::layer)
        .def_ro("name",&pl::ReaderPoint::name).def_ro("x",&pl::ReaderPoint::x).def_ro("y",&pl::ReaderPoint::y)
        .def_ro("x_units",&pl::ReaderPoint::xUnits).def_ro("y_units",&pl::ReaderPoint::yUnits);
    nanobind::class_<pl::ReaderReadout>(module,"ReaderReadout")
        .def_ro("first",&pl::ReaderReadout::first).def_ro("second",&pl::ReaderReadout::second)
        .def_ro("delta_x",&pl::ReaderReadout::deltaX).def_ro("delta_y",&pl::ReaderReadout::deltaY);
    session.def("reader_mode",&Document::ReaderMode,"layer_id"_a,"enabled"_a,"cursor"_a=0,"linked_x"_a=false)
        .def("reader_pick",&Document::ReaderPick,"layer_id"_a,"curve_id"_a,"row_id"_a,"cursor"_a=0,"toggle"_a=false)
        .def("reader_readout",&Document::ReaderReadout,"layer_id"_a)
        .def("reader_axes_compatible",[](Document& doc,pl::Id curve,pl::Id layer) {return pl::readerAxesCompatible(*doc.project,curve,layer,&doc.graphViews);},"curve_id"_a,"layer_id"_a)
        .def("reader_end",&Document::EndReader);
    PythonBinding::BindWorksheetRuntime(module,session);
    PythonBinding::BindPlotWorkflow(module,session);
    PythonBinding::BindTags(session);
    PythonBinding::BindFolders(module,session);
    nanobind::class_<plot::ColumnMapping>(module,"ColumnMapping")
        .def(nanobind::init<>()).def_rw("y",&plot::ColumnMapping::y)
        .def_rw("x",&plot::ColumnMapping::x).def_rw("y_error",&plot::ColumnMapping::yError)
        .def_rw("x_error",&plot::ColumnMapping::xError).def_rw("label",&plot::ColumnMapping::label)
        .def_rw("z",&plot::ColumnMapping::z);
    nanobind::enum_<pl::ColumnDropTarget>(module,"ColumnDropTarget")
        .value("ExistingLayer",pl::ColumnDropTarget::ExistingLayer).value("NewLayer",pl::ColumnDropTarget::NewLayer).value("NewGraph",pl::ColumnDropTarget::NewGraph);
    nanobind::class_<pl::ColumnDrop>(module,"ColumnDrop")
        .def(nanobind::init<>()).def_rw("project_id",&pl::ColumnDrop::project).def_rw("column_ids",&pl::ColumnDrop::columns)
        .def_rw("target",&pl::ColumnDrop::target).def_rw("graph_id",&pl::ColumnDrop::graph).def_rw("layer_id",&pl::ColumnDrop::layer)
        .def_rw("mappings",&pl::ColumnDrop::mappings);
    session.def("drop_columns",&Document::DropColumns,nanobind::arg("request"));
    session.def("add_columns",[](Document& doc,pl::Id layer,pl::Id sheet,const std::vector<pl::Id>& columns,const std::vector<plot::ColumnMapping>& mappings) {
        plot::PlotEdit edit;edit.kind=plot::PlotEditKind::AddColumns;edit.worksheet=sheet;edit.columns=columns;edit.columnMappings=mappings;
        doc.EditPlot(layer,edit);
    },nanobind::arg("layer_id"),nanobind::arg("worksheet_id"),nanobind::arg("column_ids"),nanobind::arg("mappings")=std::vector<plot::ColumnMapping>{});
    session
        .def("__init__", [](Document* self) {
            new (self) Document(CreateRef<CommandRegistry>(), CreateRef<UndoStack>(), CreateRef<EventBus>());
        })
        .def("command_json", [](Document& doc,const std::string& request){return PythonBinding::WorksheetCommandJson(doc,request);})
        .def("plot_columns", [](Document& doc, pl::Id sheet, const std::vector<pl::Id>& columns, int kind, pl::Id graph, pl::Id x, pl::Id error, const std::vector<plot::ColumnMapping>& mappings) {
            nanobind::dict response;
            try {
                const auto result=doc.PlotColumns(sheet,columns,static_cast<plot::SeriesKind>(kind),graph,x,error,mappings);
                response["ok"]=true;response["graph_id"]=result;response["error"]=nanobind::none();
            } catch(const std::exception& e) {
                nanobind::dict failure;failure["code"]="plot.columns";failure["message"]=e.what();
                response["ok"]=false;response["error"]=failure;
            }
            return response;
        }, nanobind::arg("worksheet_id"), nanobind::arg("column_ids"), nanobind::arg("kind") = 2,
           nanobind::arg("graph_id") = 0, nanobind::arg("x_column_id") = 0, nanobind::arg("y_error_column_id") = 0,
           nanobind::arg("mappings") = std::vector<plot::ColumnMapping>{})
        .def("group_command", [](Document& doc, pl::Id layer, nanobind::dict request) {
            using Json=nlohmann::json;
            try {
                const auto input=SST::PlotEditingPython::Request(request);const auto action=input.at("action").get<std::string>();
                const auto& target=std::get<pl::Layer>(doc.project->object(layer).data);
                if(action=="state") {
                    Json result={{"rules",pl::edges::groupRules(target.groupRules)},{"series",Json::array()},{"colorbars",Json::array()}};
                    for(auto id:doc.project->children(layer)) {const auto& plot=std::get<pl::Plot>(doc.project->object(id).data);const auto style=pl::resolveGroupStyle(*doc.project,id);
                        result["series"].push_back({{"series_id",id},{"group",plot.group},{"metadata",pl::edges::seriesMetadata(plot.metadata)},{"overrides",pl::edges::groupOverrides(plot.groupOverrides)},{"color",style.color},{"symbol",pl::edges::groupSymbols[static_cast<unsigned>(style.marker)]},{"line",pl::edges::groupLines[static_cast<unsigned>(style.lineStyle)]}});
                    }
                    for(const auto& bar:pl::groupColorbars(*doc.project,layer))result["colorbars"].push_back({{"group",bar.group},{"key",bar.key},{"unit",bar.unit},{"minimum_metadata_units",bar.minimum},{"maximum_metadata_units",bar.maximum},{"colors",bar.colors}});
                    return SST::PlotEditingPython::Response(Json{{"ok",true},{"result",std::move(result)},{"error",nullptr}});
                }
                if(action=="rules") {
                    std::optional<pl::GroupRules> rules;if(!input.at("rules").is_null())rules=pl::edges::groupRules(input.at("rules"));
                    doc.Execute(pl::setGroupRules(*doc.project,layer,input.at("group").get<std::string>(),std::move(rules)));
                } else {
                    const auto id=pl::edges::id(input.at("series_id"));if(doc.project->object(id).parent!=layer)throw std::invalid_argument("plot.group.target: series belongs to another layer");
                    if(action=="metadata")doc.Execute(pl::setSeriesMetadata(*doc.project,id,pl::edges::seriesMetadata(input.at("metadata"))));
                    else if(action=="overrides")doc.Execute(pl::setGroupOverrides(*doc.project,id,pl::edges::groupOverrides(input.at("overrides"))));
                    else throw std::invalid_argument("plot.group.action: expected rules, metadata, overrides or state");
                }
                return SST::PlotEditingPython::Response(Json{{"ok",true},{"error",nullptr}});
            } catch(const std::exception& e) {
                const std::string message=e.what();const auto end=message.find(':');const auto code=message.starts_with("plot.group.")?message.substr(0,end):"plot.group.invalid";
                return SST::PlotEditingPython::Response(Json{{"ok",false},{"error",{{"code",code},{"message",message}}}});
            }
        },nanobind::arg("layer_id"),nanobind::arg("request"))
        .def("object_command", [](Document& doc,const std::string& action,nanobind::list objects,nanobind::object layerObject,nanobind::object beforeObject,bool visible,const std::string& kind,nanobind::object group,const std::string& name) {
            namespace nb=nanobind;
            const auto identity=[&](nb::handle object)->pl::Id {
                if(!nb::hasattr(object,"id") || !nb::hasattr(object,"_project") || nb::cast<Document*>(object.attr("_project").attr("_native"))!=&doc)
                    throw std::invalid_argument("plot.object.project: use an object from this document");
                const auto id=nb::cast<pl::Id>(object.attr("id"));(void)doc.project->object(id);return id;
            };
            if(nanobind::len(objects)==0)throw std::invalid_argument("plot.target: select at least one object");
            std::vector<pl::Id> ids;for(auto object:objects)ids.push_back(identity(object));
            plot::PlotEdit edit;pl::Id layer=0;pl::Id created=0;
            const auto& first=doc.project->object(ids.front());
            if(action=="add_layer") {
                if(ids.size()!=1 || !std::holds_alternative<pl::Graph>(first.data))throw std::invalid_argument("plot.target: add_layer requires one graph");
                created=doc.AddLayer(first.id,name.empty()?doc.NextName(5,"Layer",first.id):name,nullptr,kind.empty()?pl::LayerAxes::RightY:ParseLayerAxes(kind));
            } else if(action=="toggle_axis") {
                if(ids.size()!=1 || !std::holds_alternative<pl::Layer>(first.data) || (kind!="top" && kind!="right"))throw std::invalid_argument("plot.target: toggle_axis requires one layer and side 'top' or 'right'");
                doc.ToggleOppositeAxis(first.id,kind=="top");
            } else if(action=="visibility") {
                std::vector<pl::Id> curves;std::function<void(pl::Id)> collect=[&](pl::Id id) {
                    const auto& object=doc.project->object(id);
                    if(std::holds_alternative<pl::Plot>(object.data)){curves.push_back(id);return;}
                    if(!std::holds_alternative<pl::Graph>(object.data) && !std::holds_alternative<pl::Layer>(object.data))throw std::invalid_argument("plot.target: expected graph, layer or curve");
                    for(auto child:doc.project->children(id))collect(child);
                };
                for(auto id:ids)collect(id);std::sort(curves.begin(),curves.end());curves.erase(std::unique(curves.begin(),curves.end()),curves.end());
                edit.kind=plot::PlotEditKind::Details;
                for(auto id:curves) {
                    const auto& object=doc.project->object(id);const auto& curve=std::get<pl::Plot>(object.data);
                    const auto current=plot::PlotAppearance{curve.kind,curve.style,curve.visible,object.name,curve.legendNameOverridden};auto after=current;after.visible=visible;
                    edit.details.push_back({id,current,after});if(!layer)layer=object.parent;
                }
                if(layer)doc.EditPlot(layer,edit);
            } else {
                (void)std::get<pl::Plot>(first.data);layer=first.parent;
                for(auto id:ids){if(doc.project->object(id).parent!=layer || !std::holds_alternative<pl::Plot>(doc.project->object(id).data))throw std::invalid_argument("plot.target: curves must belong to one layer");edit.series.push_back(std::to_string(id));}
                if(action=="move") {
                    edit.kind=plot::PlotEditKind::Place;edit.targetLayer=layerObject.is_none()?layer:identity(layerObject);
                    edit.beforeSeries=beforeObject.is_none()?0:identity(beforeObject);
                    if(!group.is_none())edit.targetGroup=nb::cast<std::string>(group);
                } else if(action=="kind") {
                    const auto type=std::find_if(std::begin(plot::PlotTypeCommands),std::end(plot::PlotTypeCommands),[&](const auto& type){return kind==type.action || kind==plot::SeriesNames[static_cast<unsigned>(type.kind)];});
                    if(type==std::end(plot::PlotTypeCommands))throw std::invalid_argument("plot.kind: unknown 2D plot type");
                    edit.kind=plot::PlotEditKind::Kind;edit.seriesKind=type->kind;
                } else if(action=="group") {edit.kind=plot::PlotEditKind::Group;edit.text=group.is_none()?"":nb::cast<std::string>(group);}
                else if(action=="remove")edit.kind=plot::PlotEditKind::Remove;
                else if(action=="rename"){edit.kind=plot::PlotEditKind::Rename;edit.text=name;}
                else throw std::invalid_argument("plot.action: expected visibility, move, kind, group, remove, rename, add_layer or toggle_axis");
                doc.EditPlot(layer,edit);
            }
            nb::dict result;result["ok"]=true;result["object_id"]=created;return result;
        },nanobind::arg("action"),nanobind::arg("objects"),nanobind::arg("layer")=nanobind::none(),nanobind::arg("before")=nanobind::none(),nanobind::arg("visible")=true,nanobind::arg("kind")="",nanobind::arg("group")=nanobind::none(),nanobind::arg("name")="")
        .def("plot_edit", [](Document& doc, pl::Id layer, nanobind::dict request) {
            auto edit=SST::PlotEditingPython::Decode(SST::PlotEditingPython::Request(request),*doc.project,layer);
            try {doc.EditPlot(layer,edit);return SST::PlotEditingPython::Response(nlohmann::json{{"ok",true},{"error",nullptr}});}
            catch(const std::exception& e){return SST::PlotEditingPython::Response(nlohmann::json{{"ok",false},{"error",{{"code","plot.edit.invalid"},{"message",e.what()}}}});}
        })
        .def_prop_ro("python_history", [](Document& doc){return doc.pythonHistory;})
        .def("plot_format", [](Document& doc,pl::Id id){return SST::PlotEditingPython::Response(pl::edges::plotFormat(pl::getFormat(*doc.project,id)));})
        .def_prop_ro("plot_operations", [](Document&) {
            nanobind::list result;
            for(const auto& item:PlotPythonOperations) {nanobind::dict row;row["operation"]=item.operation;row["gui"]=item.gui;row["python"]=item.python;row["ui_only"]=item.uiOnly;result.append(row);}
            for(const auto& item:PlotPythonObjectOperations) {nanobind::dict row;row["operation"]=item.operation;row["gui"]=item.gui;row["python"]=item.python;row["ui_only"]=item.uiOnly;result.append(row);}
            return result;
        })
        .def("plot_info", [](Document& doc, pl::Id id) {
            using Json=nlohmann::json;
            const auto& object=doc.project->object(id);Json result;
            if(const auto* graph=std::get_if<pl::Graph>(&object.data))
                result={{"width_mm",graph->widthMm},{"height_mm",graph->heightMm}};
            else if(const auto* layer=std::get_if<pl::Layer>(&object.data)) {
                const auto& s=layer->spec;
                result["axes"]={{"bottom",plot::EncodeAxis(s.x)},{"left",plot::EncodeAxis(s.y)},
                    {"top",plot::EncodeAxis(s.top.value_or(s.x))},{"right",plot::EncodeAxis(s.right.value_or(s.y))}};
                const auto& legend=s.legend;
                result["legend"]={{"visible",legend.visible},{"position",legend.position},{"text",legend.text},{"reverse",legend.reverse},{"horizontal",legend.horizontal}};
            } else if(const auto* curve=std::get_if<pl::Plot>(&object.data)) {
                const auto style=pl::resolveGroupStyle(*doc.project,id);
                result={{"color",style.color},{"line_style",style.lineStyle},{"marker",style.marker},{"connect",style.connect},
                    {"kind",curve->kind},{"visible",curve->visible}};
            } else throw std::invalid_argument("plot.target: expected a graph, layer or curve");
            return SST::PlotEditingPython::Response(result);
        },nanobind::arg("object_id"));
}
namespace {
    const bool worksheetModuleRegistered = [] {
        if(PyImport_AppendInittab("_sst_plotlab", PyInit__sst_plotlab)!=0) std::terminate();
        return true;
    }();
}
#endif
