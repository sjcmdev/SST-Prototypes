#include "Domain/CapLabBundleImport.hpp"
#include "Domain/CapLabSourceOperations.hpp"
#include "CapLabCommands.hpp"
#include "sst/plotlab/host/PlotEditing.hpp"
#include "Domain/CapLabIS.hpp"
#include "Domain/CapLabBranchTracking.hpp"
#include "Domain/CapLabProjectTree.hpp"
#include "sst/plotlab/host/GraphExportUi.hpp"
namespace SST::Prototypes::CapLab {
GraphExportSource CapLabGraphExportSource(CapLabWorkflow& state,pl::Id graph) {
    if(state.analysisDraft && !state.Document().project.engine->objects().contains(graph) && state.analysisDraft->engine->objects().contains(graph)) {
        auto source=EngineGraphExportSource(state.analysisDraft->engine,graph);
        // Preview settings must not mutate an engine retained later by Undo.
        source.store={};source.clear={};source.clearView={};source.palette={};source.settingsScope="preview";
        return source;
    }
    const auto require=[owner=&state,handle=state.workspace.active]() -> Project& {
        if(owner->workspace.active!=handle)throw std::invalid_argument("The active project changed; select its graph before exporting");
        return owner->Document().project;
    };
    auto source=EngineGraphExportSource(require().engine,graph);
    source.settings=[require,graph]{return EngineGraphExportSource(require().engine,graph).settings();};
    source.snapshot=[require,graph](std::array<double,2> size){return EngineGraphExportSource(require().engine,graph).snapshot(size);};
    source.validateDestination=[require,graph](const auto& destination){EngineGraphExportSource(require().engine,graph).validateDestination(destination);};
    source.store=[require,owner=&state](const sst::ui::plot::ExportOptions& options){
        auto& p=require();const auto& stored=std::get<pl::Folder>(p.engine->object(p.engine->root()).data).exportOptions;
        if(stored && *stored==options)return;
        if(p.engine.use_count()>1)p.engine=CloneEngine(*p.engine);
        StoreGraphExportSettings(*p.engine,options);owner->Document().Changed();
    };
    source.clear=[require,owner=&state]{
        auto& p=require();if(!std::get<pl::Folder>(p.engine->object(p.engine->root()).data).exportOptions)return;
        if(p.engine.use_count()>1)p.engine=CloneEngine(*p.engine);
        ClearGraphExportSettings(*p.engine);owner->Document().Changed();
    };
    source.clearView=[require,owner=&state]{
        auto& p=require();if(p.engine.use_count()>1)p.engine=CloneEngine(*p.engine);
        ClearPlotViewSettings(*p.engine);owner->view={};owner->graphViews.clear();owner->Document().Changed();
    };
    return source;
}
namespace {
class RequestCommand final : public ICommand {
public:
    RequestCommand(Ref<EventBus> bus, Operation operation) : bus(std::move(bus)), operation(operation) {}
    Result<void> Execute(CommandContext &context) override {
        DocumentRequested event; event.operation = operation;
        if (const auto *path = context.TryGet<Path>("path")) event.target = *path;
        if (const auto *paths = context.TryGet<std::vector<Path>>("paths")) event.sources = *paths;
        if (const auto *recursive = context.TryGet<bool>("recursive")) event.recursive = *recursive;
        bus->Queue(event); return {};
    }
    std::string Description() const override { return "CapLab document operation"; }
private:
    Ref<EventBus> bus;
    Operation operation;
};
class WorkspaceCommand final : public ICommand {
public:
    explicit WorkspaceCommand(CapLabWorkflow &state) : state(state) {}
    Result<void> Execute(CommandContext &context) override {
        const auto *request=context.TryGet<Json>("request");
        if (!request) return StructuredError{ErrorCategory::Validation,Severity::Error,"Missing workspace request","Expected JSON request.","Supply operation.","CapLab","caplab.workspace"};
        return state.WorkspaceRequest(*request);
    }
    std::string Description() const override { return "CapLab workspace"; }
private:
    CapLabWorkflow &state;
};
class CancelCommand final : public ICommand {
public:
    explicit CancelCommand(CapLabWorkflow &state) : state(state) {}
    Result<void> Execute(CommandContext &) override {
        state.cvGeneration.Next();state.cvSettings.reset();
        if (state.activeJob && !state.jobs->RequestCancel(state.activeJob))
            return StructuredError{ErrorCategory::Validation,Severity::Error,"Nothing to cancel","The job has already stopped.","Review or discard its draft.","CapLab","caplab.not_running"};
        state.analysisDraft.reset(); state.cvProposal.reset(); state.sourceDraft.reset(); state.sourceDiff={}; return {};
    }
    std::string Description() const override {return "Cancel CapLab operation/discard draft";}
private:
    CapLabWorkflow &state;
};
// Match ScapsLab's JSON patch Undo pattern: keep only changed domain leaves.
// PlotLab operation snapshots already share immutable engine Objects/column arrays.
std::size_t JsonBytes(const Json &j) {
    std::size_t n=sizeof(Json);
    if (j.is_string()) n+=j.get_ref<const std::string&>().capacity();
    else if (j.is_array()) {n+=j.get_ref<const Json::array_t&>().capacity()*sizeof(Json); for(const auto &v:j)n+=JsonBytes(v);}
    else if (j.is_object()) for(auto it=j.begin();it!=j.end();++it)n+=64+it.key().capacity()+JsonBytes(it.value());
    return n;
}
class ProjectCommand : public ICommand {
protected:
    Project before,after;
    static auto Collections(Project& p) {return std::tie(p.measurements,p.historical,p.imports,p.defects,p.circuits,p.comparisons);}
    std::array<Json,6> forward,backward;
    std::size_t bytes=sizeof(ProjectCommand);
    void Compact() {
        // The Undo DOM is a retained legacy codec; live records stay typed.
        auto oldCollections=Collections(before),newCollections=Collections(after);
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            ([&] {
                auto& old=std::get<I>(oldCollections);auto& next=std::get<I>(newCollections);
                const auto oldDom=RecordFieldJson(old),nextDom=RecordFieldJson(next);
                forward[I]=Json::diff(oldDom,nextDom);backward[I]=Json::diff(nextDom,oldDom);
                old=std::decay_t<decltype(old)>{};next=std::decay_t<decltype(next)>{};
                bytes+=JsonBytes(forward[I])+JsonBytes(backward[I]);
            }(),...);
        }(std::make_index_sequence<6>{});
        for(const auto *p:{&before,&after}) {
            const auto &other=p==&before?after:before;
            bytes+=p->samples.capacity()*sizeof(Sample)+p->sweeps.capacity()*sizeof(FrequencySweep);
            for(const auto &sample:p->samples) {
                bytes+=sample.name.capacity();
                for(const auto* fields:{&sample.metadata,&sample.extensions})for(const auto& [key,value]:*fields)bytes+=64+key.capacity()+value.storedBytes();
            }
            for(const auto& [key,value]:p->extensions)bytes+=64+key.capacity()+value.storedBytes();
            for(const auto& sweep:p->sweeps)for(const auto& [key,value]:sweep.extensions)bytes+=64+key.capacity()+value.storedBytes();
            for(const auto &[id,source]:p->sources) {
                bytes+=sizeof(source)+64+source.rows.capacity()*sizeof(std::size_t);
                if(source.parserOptions)bytes+=source.parserOptions->storedBytes();
                const auto peer=other.sources.find(id);
                if(source.sourceColumns && (peer==other.sources.end() || source.sourceColumns!=peer->second.sourceColumns))bytes+=source.sourceColumns->storedBytes();
                if(source.measurementSourceColumns && source.measurementSourceColumns!=source.sourceColumns && (peer==other.sources.end() || source.measurementSourceColumns!=peer->second.measurementSourceColumns))bytes+=source.measurementSourceColumns->storedBytes();
                if(source.provenance && (peer==other.sources.end() || source.provenance!=peer->second.provenance))bytes+=RecordBytes(*source.provenance);
                for(const auto& column:source.importColumns)if(peer==other.sources.end() || std::find(peer->second.importColumns.begin(),peer->second.importColumns.end(),column)==peer->second.importColumns.end())bytes+=column->capacity()*sizeof(double);
                if(source.encoded && (peer==other.sources.end() || source.encoded!=peer->second.encoded))for(const auto &[key,value]:*source.encoded)bytes+=64+key.capacity()+value.capacity();
            }
            for(const auto& a:p->analyses) {
                const auto peer=std::find_if(other.analyses.begin(),other.analyses.end(),[&](const auto& v){return v.id==a.id;});
                if(peer==other.analyses.end() || *peer!=a)bytes+=RecordBytes(a);
            }
            for(const auto& [id,inputs]:p->analysisInputs) {
                bytes+=64+inputs.capacity()*sizeof(AnalysisMeasurementData);
                const auto peer=other.analysisInputs.find(id);
                for(std::size_t i=0;i<inputs.size();++i) {
                    const auto& input=inputs[i];const auto* previous=peer!=other.analysisInputs.end() && i<peer->second.size()?&peer->second[i]:nullptr;
                    bytes+=RecordBytes(input.metadata);
                    if(input.rowIds && (!previous || input.rowIds!=previous->rowIds))bytes+=input.rowIds->capacity()*sizeof(pl::Id);
                    for(const auto& column:input.columns)if(!previous || std::find(previous->columns.begin(),previous->columns.end(),column)==previous->columns.end())bytes+=column->capacity()*sizeof(double);
                    if(input.sourceColumns && (!previous || input.sourceColumns!=previous->sourceColumns))bytes+=input.sourceColumns->storedBytes();
                }
            }
            for(const auto& [id,data]:p->analysisCircuits) {
                bytes+=sizeof(data)+64;
                const auto peer=other.analysisCircuits.find(id);
                if(data.circuit && (peer==other.analysisCircuits.end() || data.circuit!=peer->second.circuit))bytes+=RecordBytes(*data.circuit);
                if(data.initial && (peer==other.analysisCircuits.end() || data.initial!=peer->second.initial))bytes+=RecordBytes(*data.initial);
            }
            for(const auto &[name,profile]:p->importProfiles)bytes+=128+name.capacity()+profile.options.storedBytes()+(profile.encodedOptions?profile.encodedOptions->capacity():0);
            for(const auto& record:p->importHistory)bytes+=sizeof(record)+record.path.capacity()+record.targetSampleName.capacity()+record.options.storedBytes();
            // Charge changed Objects/arrays; unchanged immutable Objects stay shared with the document.
            for(const auto &[id,object]:p->engine->objects()) {
                bytes+=64; // Snapshot map entry.
                const auto peer=other.engine->objects().find(id);
                if(peer!=other.engine->objects().end() && peer->second==object)continue;
                bytes+=sizeof(pl::Object)+object->name.capacity();
                if(const auto *column=std::get_if<pl::Column>(&object->data))
                    std::visit([&](const auto &values){bytes+=values.capacity()*sizeof(typename std::decay_t<decltype(values)>::value_type);},column->values());
                if(const auto *sheet=std::get_if<pl::Worksheet>(&object->data))bytes+=sheet->rows.capacity()*sizeof(pl::Id);
            }
        }
    }
    void Restore(Project &current,bool redo) const {
        Project next=redo?after:before;
        const auto &patches=redo?forward:backward;
        auto nextCollections=Collections(next),currentCollections=Collections(current);
        // Decode every changed collection before moving unchanged ones (failure atomicity).
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            ([&] {if(!patches[I].empty())ReadRecordField(RecordFieldJson(std::get<I>(currentCollections)).patch(patches[I]),std::get<I>(nextCollections));}(),...);
            ([&] {if(patches[I].empty())std::swap(std::get<I>(nextCollections),std::get<I>(currentCollections));}(),...);
        }(std::make_index_sequence<6>{});
        current=std::move(next);
    }
public:
    std::size_t ByteSize() const noexcept override {return bytes;}
};
class PlotChange final : public ICommand {
public:
    explicit PlotChange(CapLabWorkflow& state) : state(state), document(state.workspace.active) {}
    Result<void> Execute(CommandContext& context) override {
        try {
            const auto* edit=context.TryGet<sst::ui::plot::PlotEdit>("plot.edit");
            const auto* layerId=context.TryGet<pl::Id>("plot.layer");
            if (!edit || !layerId || state.closeRequested) throw std::invalid_argument("Missing typed plot edit or pending close");
            layer=*layerId; gesture=edit->gesture;
            before=state.Document().project.engine; after=CloneEngine(*before);
            auto operation=pl::editPlot(*after,layer,*edit); operation.apply(*after); bytes=operation.storedBytes();
            return Restore(after);
        } catch (const std::exception& e) { return StructuredError{ErrorCategory::Validation,Severity::Error,"Plot edit failed",e.what(),{},"CapLab","plot.edit.invalid"}; }
    }
    Result<void> Undo(CommandContext&) override { return Restore(before); }
    Result<void> Redo(CommandContext&) override { return Restore(after); }
    bool IsUndoable() const noexcept override { return true; }
    std::string Description() const override { return "Edit axes / legend / series"; }
    std::size_t ByteSize() const noexcept override { return sizeof(*this)+bytes+(before->objects().size()+after->objects().size())*64; }
    bool CanMerge(const ICommand& other) const noexcept override {
        const auto* next=dynamic_cast<const PlotChange*>(&other);
        return gesture && next && &state==&next->state && document==next->document && layer==next->layer && gesture==next->gesture;
    }
    Result<void> Merge(std::unique_ptr<ICommand> other) override { auto& next=static_cast<PlotChange&>(*other);after=std::move(next.after);bytes+=next.bytes;return {}; }
private:
    Result<void> Restore(const Ref<pl::Project>& engine) {
        if (document!=state.workspace.active) return StructuredError{ErrorCategory::Validation,Severity::Error,"Activate the figure's project",{}, {},"CapLab","plot.edit.document"};
        state.Document().project.engine=engine;
        const auto graph=engine->object(layer).parent;
        state.graphViews[graph]=std::get<pl::Layer>(engine->object(layer).data).view;
        state.graphViews[graph].visibility.clear();
        if (graph==state.Document().project.graph) state.view=state.graphViews[graph];
        state.Changed(false); return {};
    }
    CapLabWorkflow& state;
    std::uint64_t document, gesture=0;
    pl::Id layer=0;
    std::size_t bytes=0;
    Ref<pl::Project> before,after;
};
class TreeCommand final : public ProjectCommand {
public:
    TreeCommand(CapLabWorkflow &state, bool selection) : state(state), selection(selection) {}
    Result<void> Execute(CommandContext &context) override {
        try {
            const auto *edit=context.TryGet<Json>("edit");
            if (!edit) throw std::runtime_error("Missing tree request.");
            if (selection) {state.Select(*edit); return {};}
            if (state.closeRequested) throw std::runtime_error("Resolve pending close first.");
            before=state.Document().project;
            auto draft=state.EditSnapshot(); EditProjectTree(draft,*edit); after=std::move(draft);
            state.Document().project=after; state.Changed(); Compact(); return {};
        } catch (const std::exception &e) {
            state.status=e.what(); return StructuredError{ErrorCategory::Validation,Severity::Error,"Project tree operation failed",e.what(),"Check stable IDs and metadata.","CapLab",selection ? "caplab.selection" : "caplab.tree"};
        }
    }
    Result<void> Undo(CommandContext &) override {Restore(state.Document().project,false); state.Changed(); return {};}
    Result<void> Redo(CommandContext &) override {Restore(state.Document().project,true); state.Changed(); return {};}
    bool IsUndoable() const noexcept override {return !selection;}
    std::string Description() const override {return selection ? "Select CapLab object" : "Edit CapLab project tree";}
private:
    CapLabWorkflow &state; bool selection; 
};
class AnalysisChange final : public ProjectCommand {
public:
    AnalysisChange(CapLabWorkflow &state, bool area) : state(state), area(area) {}
    Result<void> Execute(CommandContext &context) override {
        try {
            before = state.Document().project;
            if (area) {
                auto draft = state.EditSnapshot();
                const auto *id = context.TryGet<pl::Id>("sample_id"); const auto *value = context.TryGet<double>("area_m2");
                if (!id || !value) throw std::runtime_error("Missing area settings.");
                Optional(Json(*value)); bool found = false;
                for (auto &s : draft.samples) if (s.id == *id) {
                    for (auto &m : draft.measurements) if (m.sample_id==*id &&
                        (!m.metadata.contains("normalization_area_m2") || !m.metadata.normalization_area_m2)) {
                        m.metadata.normalization_area_m2 = s.area_m2.value_or(*value);m.metadata.include("normalization_area_m2");
                    }
                    s.area_m2 = *value; found = true;
                }
                if (!found) throw std::runtime_error("Missing sample.");
                RefreshAnalyses(draft); after = std::move(draft);
            } else {
                if (!state.analysisDraft || state.analysisRevision != state.Document().revision) throw std::runtime_error("Stale analysis discarded.");
                after = *state.analysisDraft; Validate(after);
            }
            state.Document().project = after; state.Changed(area); state.analysisDraft.reset(); state.cvProposal.reset(); Compact(); return {};
        } catch (const std::exception &e) {
            state.status=e.what(); return StructuredError{ErrorCategory::Validation,Severity::Error,"Analysis failed",e.what(),"Check analysis settings.","CapLab","caplab.analysis"};
        }
    }
    Result<void> Undo(CommandContext &) override { Restore(state.Document().project,false); state.Changed(area); return {}; }
    Result<void> Redo(CommandContext &) override { Restore(state.Document().project,true); state.Changed(area); return {}; }
    bool IsUndoable() const noexcept override { return true; }
    std::string Description() const override { return area ? "Change sample area" : "Accept analysis"; }
private:
    CapLabWorkflow &state; bool area; 
};
class DefectChange final : public ProjectCommand {
public:
    DefectChange(CapLabWorkflow &state, bool circuit=false, bool measurement=false, bool branch=false) : state(state), circuit(circuit), measurement(measurement), branch(branch) {}
    Result<void> Execute(CommandContext &context) override {
        try {
            const auto *edit=context.TryGet<Json>("edit");
            const auto* typed=context.TryGet<CircuitEdit>("circuit_edit");
            const auto* approval=context.TryGet<BranchApproval>("branch_approval");
            if (branch && !approval) throw std::runtime_error("Missing branch approval.");
            if (!branch && !edit && !(circuit && typed)) throw std::runtime_error("Missing defect edit.");
            before=state.Document().project;
            auto draft=state.EditSnapshot();
            if (branch) ApproveBranch(draft,*approval); else if (measurement) DeleteMeasurement(draft,edit->at("measurement_id").get<pl::Id>()); else if (circuit) EditCircuit(draft,typed ? *typed : CircuitEditFromJson(*edit)); else EditDefect(draft,*edit); RefreshAnalyses(draft); after=std::move(draft);
            state.Document().project=after; state.Changed(); Compact(); return {};
        } catch (const std::exception &e) {
            state.status=e.what(); return StructuredError{ErrorCategory::Validation,Severity::Error,measurement ? "Measurement removal failed" : circuit ? "Circuit edit failed" : "Defect edit failed",e.what(),"Check input and sample.","CapLab",measurement ? "caplab.measurement" : circuit ? "caplab.circuit" : "caplab.defect"};
        }
    }
    Result<void> Undo(CommandContext &) override {Restore(state.Document().project,false); state.Changed(); return {};}
    Result<void> Redo(CommandContext &) override {Restore(state.Document().project,true); state.Changed(); return {};}
    bool IsUndoable() const noexcept override {return true;}
    std::string Description() const override {return branch ? "Approve Arrhenius branch" : measurement ? "Delete measurement" : circuit ? "Edit circuit" : "Edit defect";}
private:
    CapLabWorkflow &state; bool circuit,measurement,branch; 
};
class ImportCommand final : public ProjectCommand {
public:
    explicit ImportCommand(CapLabWorkflow &state) : state(state) {}
    Result<void> Execute(CommandContext &context) override {
        try {
            if (state.previewRevision != state.Document().revision)
                throw std::runtime_error("Preview is stale; import the file again.");
            before=state.Document().project;
            auto draft=state.EditSnapshot();
            const auto *requestedTarget=context.TryGet<pl::Id>("target_sample_id");
            bool recordedNewSample=false;
            auto target=requestedTarget ? *requestedTarget : state.importTargetSample;
            if (const auto *name=context.TryGet<std::string>("target_sample_name"); name && !name->empty()) {
                if (target) throw std::runtime_error("Choose a target sample ID or a new sample name, not both.");
                EditProjectTree(draft,{{"action","create_sample"},{"name",*name}}); target=draft.samples.back().id;
                const auto options=state.importOptions;
                if (options.areaM2) EditProjectTree(draft,{{"action","sample_metadata"},{"sample_id",target},{"area_m2",*options.areaM2}});
            }
            if (target) FindSample(draft,target);
            auto append = [&](const ImportData &preview, std::optional<double> temperature) {
                if(preview.recipe!=state.measurementProfile)throw std::runtime_error("Metadata profile changed; validate again.");
                if(!preview.fullyValidated) throw std::runtime_error("Sample only; run Validate All before importing.");
                if(!preview.path.empty()) {pl::ImportPlan source;source.path=preview.path;source.fingerprint=preview.fingerprint;source.constituentFiles=preview.constituentFiles;if(!pl::importSourceUnchanged(source))throw std::runtime_error("Source changed since Validate All; validate again.");}
                const auto accepted=ReviewedImport(preview,state.metadataConfirmed);
                RecordedImport record;record.path=preview.path;record.decimal=state.decimal;record.options=state.importOptions;
                if(!preview.bundle)record.options=preview.measurement.parserOptions.value_or(record.options);
                record.recipe=accepted.recipe;record.temperatureK=temperature;record.confirmMetadata=state.metadataConfirmed;record.targetSample=target;
                if(const auto* name=context.TryGet<std::string>("target_sample_name");name && !name->empty() && !recordedNewSample) {
                    record.targetSample=0;record.targetSampleName=*name;recordedNewSample=true;
                }
                std::set<pl::Id> original;
                for (const auto &s:draft.samples) original.insert(s.id);
                if (preview.bundle) { BundleChange change(draft,accepted); }
                else { ImportChange change(draft,accepted.measurement,temperature,CFTemplate{},accepted.recipe!=pl::ImportRecipe{}?std::optional<pl::ImportRecipe>{accepted.recipe}:std::nullopt); }
                if (target) {
                    if (preview.bundle && !preview.metadata.historical.empty())
                        throw std::runtime_error("Historical bundles retain their own samples; move measurements explicitly after import.");
                    std::vector<pl::Id> measurements;
                    for (const auto &m:draft.measurements) if (!original.contains(m.sample_id)) measurements.push_back(m.id);
                    for (const auto &m:draft.sweeps) if (!original.contains(m.sample_id)) measurements.push_back(m.id);
                    if (!measurements.empty()) MoveMeasurements(draft,measurements,target);
                    std::erase_if(draft.samples,[&](const auto &s) {return !original.contains(s.id);});
                }
                if(!record.path.empty())draft.importHistory.push_back(std::move(record));
            };
            if (state.sourcePreviews.empty()) {
                if (!state.preview) throw std::runtime_error("No import preview.");
                append(*state.preview,state.temperature);
            } else {
                if (state.selectedSources.empty()) throw std::runtime_error("Select at least one readable source.");
                for (int index : state.selectedSources) {
                    const auto &item=state.sourcePreviews.at(index);
                    if (!item.value || item.error) throw std::runtime_error("Selected source has a preview error: "+item.source.path.Utf8());
                    append(*item.value,index==state.previewSourceIndex ? state.temperature :
                        index<static_cast<int>(state.sourceTemperatures.size()) ? state.sourceTemperatures[index] :
                        item.value->bundle ? std::nullopt : item.value->measurement.metadata.temperature_K);
                }
            }
            Validate(draft); after=std::move(draft);
            state.Document().project=after; state.Changed(); state.ClearPreview(); state.status="Imported."; state.failure.reset(); Compact();
            return {};
        } catch (const std::exception &e) {
            state.status = e.what();
            state.failure=StructuredError{ErrorCategory::Validation, Severity::Error, "Import failed", e.what(),
                "Check the preview and metadata.", "CapLab", "caplab.import"};
            return *state.failure;
        }
    }
    Result<void> Undo(CommandContext &) override { Restore(state.Document().project,false); state.Changed(); return {}; }
    Result<void> Redo(CommandContext &) override { Restore(state.Document().project,true); state.Changed(); return {}; }
    std::string Description() const override { return "Import measurements"; }
    bool IsUndoable() const noexcept override { return true; }
private:
    CapLabWorkflow &state;
    
};
class SourceCommand final : public ProjectCommand {
public:
    SourceCommand(CapLabWorkflow &state, bool profile) : state(state), profile(profile) {}
    Result<void> Execute(CommandContext &context) override {
        try {
            before=state.Document().project;
            if (profile) {
                const auto *request=context.TryGet<Json>("request");
                if (!request) throw std::runtime_error("Missing profile request.");
                auto draft=state.EditSnapshot(); const std::string name=request->at("name");
                if (request->at("action")=="save") {
                    const auto settings=state.importOptions;
                    ImportProfile options; options.parser.decimal=state.decimal; options.options=settings;
                    options.measurementProfile=state.measurementProfile;
                    draft.importProfiles[name]=std::move(options);
                } else if (request->at("action")=="load") {
                    const auto &options=draft.importProfiles.at(name);
                    state.importOptions=options.options; state.decimal=options.parser.decimal; state.measurementProfile=options.measurementProfile;
                    state.ClearPreview(); return {};
                } else if (request->at("action")=="delete") {
                    if (!draft.importProfiles.erase(name)) throw std::runtime_error("Unknown format profile.");
                } else throw std::runtime_error("Unknown profile action.");
                Validate(draft);
                after=std::move(draft);
            } else {
                if (!state.sourceDraft || state.sourceRevision!=state.Document().revision) throw std::runtime_error("Stale source diff; refresh preview.");
                if(!state.sourceRelink) {
                    const auto& diff=state.sourceDiff.changes;
                    if(!diff.canApply)throw std::runtime_error("Schema changed; import as new.");
                    if(diff.localEdits && !state.sourceReplaceLocal)throw std::runtime_error("Local edits require explicit Replace after review.");
                    if(diff.gridChanged && !state.sourceAcceptGrid)throw std::runtime_error("Grid changed; explicitly accept invalidation after review.");
                    if(diff.unchanged){state.sourceDraft.reset();state.status="Same content - no-op.";return {};}
                }
                after=*state.sourceDraft;
                if (!state.sourceRelink) {
                    const auto& prepared=state.sourceImported.value();
                    if(!prepared.path.empty()){pl::ImportPlan source;source.path=prepared.path;source.fingerprint=prepared.fingerprint;source.constituentFiles=prepared.constituentFiles;if(!pl::importSourceUnchanged(source))throw std::runtime_error("Source changed since diff; refresh again.");}
                    const auto accepted=ReviewedImport(prepared,state.sourceMetadataConfirmed);
                    const auto id=state.sourceDiff.measurementId;
                    if(accepted.recipe!=pl::ImportRecipe{})after.sources[id].measurementProfile=accepted.recipe;
                    const auto origin=SourceMetadata(after,id);const auto block=origin.block_index.value_or(0);
                    auto object=after.engine->object(id);auto& metadata=object.tags;
                    auto reviewed=accepted.samples.at(0).measurements.at(block).metadataFields;
                    for(const auto& field:metadata)if(std::none_of(reviewed.begin(),reviewed.end(),[&](const auto& fresh){return fresh.name==field.name;}))reviewed.push_back(field);
                    metadata=std::move(reviewed);
                    after.engine->change("Record import metadata decision",{std::move(object)}).apply(*after.engine);
                    RecordedImport record;record.path=prepared.path;record.decimal=state.decimal;record.options=state.importOptions;record.recipe=accepted.recipe;
                    record.refreshMeasurement=id;record.replaceLocal=state.sourceReplaceLocal;record.acceptGrid=state.sourceAcceptGrid;record.confirmMetadata=state.sourceMetadataConfirmed;
                    after.importHistory.push_back(std::move(record));
                }
                Validate(after);
            }
            inputChange=!profile && !state.sourceRelink;
            changed=true; state.Document().project=after; state.Changed(inputChange);
            if (profile) ++state.profileRevision;
            if (!profile) {state.sourceDraft.reset(); state.sourceDiff={};}
            Compact();
            return {};
        } catch (const std::exception &e) {
            state.status=e.what(); return StructuredError{ErrorCategory::Validation,Severity::Error,"Source operation failed",e.what(),"Review source settings and diff.","CapLab",profile ? "caplab.profile" : "caplab.source"};
        }
    }
    Result<void> Undo(CommandContext &) override {Restore(state.Document().project,false); state.Changed(inputChange); if (profile) ++state.profileRevision; return {};}
    Result<void> Redo(CommandContext &) override {Restore(state.Document().project,true); state.Changed(inputChange); if (profile) ++state.profileRevision; return {};}
    bool IsUndoable() const noexcept override {return changed;}
    std::string Description() const override {return profile ? "Save import profile" : "Accept source change";}
private:
    CapLabWorkflow &state; bool profile,changed=false,inputChange=false; 
};
}
Result<void> ExecuteCapLabPlotEdit(CapLabWorkflow& state, pl::Id layer, const sst::ui::plot::PlotEdit& edit) {
    if(edit.kind==sst::ui::plot::PlotEditKind::DetailsDefault) return SavePlotDetailsDefault(edit);
    if(edit.kind==sst::ui::plot::PlotEditKind::AxisDefault && edit.axis) return SavePlotAxisDefault(edit.side,*edit.axis);
    CommandContext context; context.Set("plot.layer",layer);context.Set("plot.edit",edit);
    auto result=state.commands->Execute(CommandID{"caplab.plot_edit"},std::move(context));
    return result ? Result<void>{} : Result<void>{result.Error()};
}
void RegisterCommands(Ref<CommandRegistry> registry, Ref<EventBus> bus, CapLabWorkflow &state) {
    registry->SetUndoStack(state.undo); state.commands = registry;
    const auto plot=registry->Register({CommandID{"caplab.plot_edit"},"Edit axes / legend / series","CapLab","",{},CommandFlags::Undoable},[&state](CommandContext&) {return CreateUnique<PlotChange>(state);});
    if (!plot) throw std::runtime_error(plot.Error().technicalDetails);
    for (bool profile:{false,true}) {
        const auto registered=registry->Register({CommandID{profile ? "caplab.profile" : "caplab.accept_source"},profile ? "Format profiles" : "Accept source diff","CapLab","",{},CommandFlags::Undoable},
            [&state,profile](CommandContext &) {return CreateUnique<SourceCommand>(state,profile);});
        if (!registered) throw std::runtime_error(registered.Error().technicalDetails);
    }
    for (bool selection:{false,true}) {
        const auto result=registry->Register({CommandID{selection ? "caplab.select" : "caplab.tree"},selection ? "Select CapLab object" : "Edit project tree","CapLab","",{},selection ? CommandFlags::None : CommandFlags::Undoable},
            [&state,selection](CommandContext &) {return CreateUnique<TreeCommand>(state,selection);});
        if (!result) throw std::runtime_error(result.Error().technicalDetails);
    }
    const auto workspace=registry->Register({CommandID{"caplab.workspace"},"CapLab workspace","CapLab"},
        [&state](CommandContext &) { return CreateUnique<WorkspaceCommand>(state); });
    if (!workspace) throw std::runtime_error(workspace.Error().technicalDetails);
    auto cancel=registry->Register({CommandID{"caplab.cancel"},"Cancel / discard draft","CapLab"},
        [&state](CommandContext &) {return CreateUnique<CancelCommand>(state);});
    if (!cancel) throw std::runtime_error(cancel.Error().technicalDetails);
    auto measurement=registry->Register({CommandID{"caplab.measurement"},"Delete measurement","CapLab","",{},CommandFlags::Undoable},
        [&state](CommandContext &) {return CreateUnique<DefectChange>(state,false,true);});
    if (!measurement) throw std::runtime_error(measurement.Error().technicalDetails);
    auto circuit=registry->Register({CommandID{"caplab.circuit"},"Edit circuit","CapLab","",{},CommandFlags::Undoable},
        [&state](CommandContext &) {return CreateUnique<DefectChange>(state,true);});
    if (!circuit) throw std::runtime_error(circuit.Error().technicalDetails);
    auto defect=registry->Register({CommandID{"caplab.defect"},"Edit defect","CapLab","",{},CommandFlags::Undoable},
        [&state](CommandContext &) {return CreateUnique<DefectChange>(state);});
    if (!defect) throw std::runtime_error(defect.Error().technicalDetails);
    auto approveBranch=registry->Register({CommandID{"caplab.approve_branch"},"Approve Arrhenius branch","CapLab","",{},CommandFlags::Undoable},
        [&state](CommandContext &) {return CreateUnique<DefectChange>(state,false,false,true);});
    if (!approveBranch) throw std::runtime_error(approveBranch.Error().technicalDetails);
    for (const auto &[id, area] : {std::pair{"caplab.accept_analysis",false}, {"caplab.area",true}}) {
        auto r = registry->Register({CommandID{id},area ? "Change sample area" : "Accept analysis","CapLab","",{},CommandFlags::Undoable},
            [&state,area](CommandContext &) { return CreateUnique<AnalysisChange>(state,area); });
        if (!r) throw std::runtime_error(r.Error().technicalDetails);
    }
    for (const auto &[id, name, operation] : {
        std::tuple{"app.open", "Open project or import measurements", Operation::OpenOrImport},
        std::tuple{"caplab.new", "New CapLab project", Operation::New},
        std::tuple{"caplab.close", "Close CapLab project", Operation::Close},
        std::tuple{"caplab.save_as", "Save CapLab project as", Operation::SaveAs},
        std::tuple{"caplab.save", "Save CapLab project", Operation::Save},
        std::tuple{"caplab.analyze", "Analyze CapLab data", Operation::Analyze},
        std::tuple{"caplab.suggest_cv", "Suggest experimental CV ranges", Operation::SuggestCV},
        std::tuple{"caplab.preview_cv", "Preview typed CV analysis", Operation::AnalyzeCV},
        std::tuple{"caplab.batch", "Run an automatic rule over a series", Operation::Batch},
        std::tuple{"caplab.plot", "Compare stored CapLab data", Operation::Plot},
        std::tuple{"caplab.preview", "Import measurements", Operation::Preview},
        std::tuple{"caplab.preview_folder", "Import measurement folders", Operation::PreviewFolder},
        std::tuple{"caplab.reimport", "Preview re-import", Operation::Reimport},
        std::tuple{"caplab.relink", "Relink moved source", Operation::Relink},
        std::tuple{"caplab.open", "Open CapLab project", Operation::Open},
        std::tuple{"caplab.export", "Export CSV / XLSX / PNG / SVG / PDF", Operation::Export}}) {
        auto result = registry->Register({CommandID{id}, name, "CapLab"},
            [bus, operation](CommandContext &) { return CreateUnique<RequestCommand>(bus, operation); });
        if (!result) throw std::runtime_error(result.Error().technicalDetails);
    }
    auto result = registry->Register({CommandID{"caplab.import"}, "Confirm import", "CapLab", "", {}, CommandFlags::Undoable},
        [&state](CommandContext &) { return CreateUnique<ImportCommand>(state); });
    if (!result) throw std::runtime_error(result.Error().technicalDetails);
}
}
