#include "Core/dspch.hpp"
#include "IO/JFMReimport.hpp"
#include "App/JFMCommands.hpp"
#include <algorithm>

namespace SST::Prototypes::JFM {
JFMReimportJob::JFMReimportJob(Ref<EventBus> events, ProjectHandle handle, JFMProjectStateSnapshot state,
    std::vector<CharacteristicId> selected, Path root)
    : bus(std::move(events)), project(handle), snapshot(std::move(state)), ids(std::move(selected)), pythonRoot(std::move(root)) {}

void JFMReimportJob::Execute(JobContext& context) {
    auto plan=CreateRef<JFMReimportPlan>();plan->project=project;plan->revision=snapshot.revision;
    JFMPythonImportBridge importer(pythonRoot);
    struct Source {Path path;JFMImportOptions options;JFMSourceFingerprint stamp;std::vector<JFMCharacteristicRecord> records;};
    std::vector<Source> sources;
    for(const auto& info:snapshot.project.characteristics) {
        if(!ids.empty() && std::find(ids.begin(),ids.end(),info.id)==ids.end())continue;
        context.ThrowIfCancellationRequested();
        try {
            auto source=std::find_if(sources.begin(),sources.end(),[&](const auto& s){return s.path==info.sourcePath && s.options==info.importOptions;});
            if(source==sources.end()) {
                Source loaded{info.sourcePath,info.importOptions,ReadJFMSourceFingerprint(info.sourcePath),{}};
                auto data=importer.ImportFiles({info.sourcePath},info.importOptions,{});
                if(!data)throw std::runtime_error(data.Error().technicalDetails);
                for(auto& c:data->characteristics)loaded.records.push_back({std::move(c.info),CreateRef<const JFMCharacteristicData>(std::move(c.data))});
                if(loaded.stamp!=ReadJFMSourceFingerprint(info.sourcePath))throw std::runtime_error("Source changed during preview; refresh again.");
                sources.push_back(std::move(loaded));source=std::prev(sources.end());
            }
            const auto match=std::find_if(source->records.begin(),source->records.end(),[&](const auto& c){return c.info.sourceRecordKey==info.sourceRecordKey;});
            if(match==source->records.end())throw std::runtime_error("Source curve no longer exists; import the new source separately.");
            JFMReimportItem item{info.id,*match,source->stamp,{}};auto& diff=item.diff;
            for(const auto& field:info.importMetadata)
                if(std::none_of(item.imported.info.importMetadata.begin(),item.imported.info.importMetadata.end(),[&](const auto& imported){return imported.name==field.name;}))
                    item.imported.info.importMetadata.push_back(field);
            diff.schemaChanged=info.columns!=match->info.columns || info.measurement!=match->info.measurement;
            diff.canApply=!diff.schemaChanged;
            if(diff.schemaChanged)diff.notes.push_back("Schema changed; use Import as New.");
            const auto current=snapshot.characteristicData.find(info.id);
            if(current==snapshot.characteristicData.end() || !current->second)throw std::runtime_error("Load the characteristic data before re-import.");
            const auto& before=*current->second;const auto& after=*match->data;
            diff.localEdits=!info.importBaseline || *info.importBaseline!=JFMDataFingerprint(before);
            if(!info.importBaseline)diff.notes.push_back("Legacy project has no import baseline; explicitly review replacement.");
            diff.gridChanged=before.voltage!=after.voltage;
            diff.addedRows=after.voltage.size()>before.voltage.size()?after.voltage.size()-before.voltage.size():0;
            diff.removedRows=before.voltage.size()>after.voltage.size()?before.voltage.size()-after.voltage.size():0;
            const std::vector<double>* a[]={&before.voltage,&before.current,&before.currentDensity};
            const std::vector<double>* b[]={&after.voltage,&after.current,&after.currentDensity};
            for(std::size_t c=0;c<3;++c)for(std::size_t r=0;r<std::max(a[c]->size(),b[c]->size());++r) {
                const auto old=r<a[c]->size()?std::optional<sst::plotlab::CellValue>{a[c]->at(r)}:std::nullopt;
                const auto next=r<b[c]->size()?std::optional<sst::plotlab::CellValue>{b[c]->at(r)}:std::nullopt;
                if(old!=next){++diff.changedCells;if(diff.cells.size()<32)diff.cells.push_back({r,c,old,next});}
            }
            diff.metadataBefore=info.importMetadata;diff.metadataAfter=item.imported.info.importMetadata;
            diff.metadataChanged=diff.metadataBefore!=diff.metadataAfter || info.temperatureK!=match->info.temperatureK;
            diff.localEdits|=info.temperatureSource=="manual" && info.temperatureK!=match->info.temperatureK;
            diff.unchanged=!diff.schemaChanged && !diff.changedCells && !diff.metadataChanged && !diff.localEdits;
            plan->items.push_back(std::move(item));
        }catch(const std::exception& e){context.ThrowIfCancellationRequested();plan->errors.push_back(info.name+": "+e.what());}
    }
    context.ThrowIfCancellationRequested();result=std::move(plan);
    if(bus){JFMReimportCompleted event;event.plan=result;bus->Queue(std::move(event));}
}

namespace {
class ReimportCommand final : public ICommand {
    Ref<JFMWorkspaceStore> store;Ref<const JFMReimportPlan> plan;
    bool replaceLocal,acceptGrid,asNew;Unique<ICommand> edit;
public:
    ReimportCommand(Ref<JFMWorkspaceStore> s,Ref<const JFMReimportPlan> p,bool local,bool grid,bool fresh)
        :store(std::move(s)),plan(std::move(p)),replaceLocal(local),acceptGrid(grid),asNew(fresh) {}
    std::string Description() const override {return "Re-import JFM data";}
    bool IsUndoable() const noexcept override {return edit!=nullptr;}
    Result<void> Execute(CommandContext& ctx) override {
        try {
            if(!plan || !plan->errors.empty() || plan->items.empty())throw std::runtime_error("Validate every source before applying re-import.");
            if(store->GetProjectRevision(plan->project)!=plan->revision)throw std::runtime_error("Project changed since preview; refresh again.");
            bool changed=asNew;
            for(const auto& item:plan->items) {
                if(ReadJFMSourceFingerprint(item.imported.info.sourcePath)!=item.sourceFingerprint)throw std::runtime_error("Source changed since preview; refresh again.");
                if(!asNew && (!item.diff.canApply || (item.diff.localEdits && !replaceLocal) || (item.diff.gridChanged && !acceptGrid)))
                    throw std::runtime_error("Review schema, local edits and grid invalidation before Apply.");
                changed|=!item.diff.unchanged;
            }
            if(!changed)return {};
            edit=CreateJFMProjectEditCommand(store,{plan->project,Description(),[p=plan,fresh=asNew,local=replaceLocal,grid=acceptGrid](JFMWorkspaceStore& target,ProjectHandle handle)->Result<void> {
                if(fresh) {
                    std::vector<JFMCharacteristicRecord> records;
                    for(const auto& item:p->items){auto record=item.imported;record.info.id=0;record.info.sourceFingerprint=item.sourceFingerprint;records.push_back(std::move(record));}
                    const auto series=target.AddSeries(handle,"Re-import");target.AddCharacteristicRecords(handle,std::move(records),series.id);
                }else {
                    auto state=target.CaptureProjectState(handle);
                    for(const auto& item:p->items) {
                        if(item.diff.unchanged)continue;
                        auto& info=*std::find_if(state->project.characteristics.begin(),state->project.characteristics.end(),[&](const auto& c){return c.id==item.id;});
                        info.columns=item.imported.info.columns;info.sweep=item.imported.info.sweep;info.qc=item.imported.info.qc;
                        info.temperatureK=item.imported.info.temperatureK;info.temperatureSource=item.imported.info.temperatureSource;
                        info.importMetadata=item.imported.info.importMetadata;
                        for(const auto& [key,value]:item.imported.info.metadata)info.metadata[key]=value;
                        info.sourceFingerprint=item.sourceFingerprint;info.importBaseline=JFMDataFingerprint(*item.imported.data);info.refreshWarning.clear();
                        // Results refer to the old values; Undo restores the previous analysis and row-dependent range.
                        info.prefit.reset();info.fit.reset();info.monteCarlo.reset();
                        state->prefitCurves.erase(info.id);state->fitCurves.erase(info.id);state->monteCarloResults.erase(info.id);
                        state->characteristicData[info.id]=item.imported.data;
                    }
                    ++state->revision;target.RestoreProjectState(handle,std::move(*state),false);
                }
                JFMRecordedImport record;for(const auto& item:p->items)record.reimportIds.push_back(item.id);
                record.replaceLocal=local;record.acceptGrid=grid;record.asNew=fresh;target.RecordImport(handle,std::move(record));
                return {};
            },{}});
            return edit->Execute(ctx);
        }catch(const std::exception& e){return StructuredError{ErrorCategory::Validation,Severity::Error,"Re-import failed",e.what(),"Refresh preview and review the diff.","JFMReimport","jfm.reimport"};}
    }
    Result<void> Undo(CommandContext& ctx) override {return edit?edit->Undo(ctx):Result<void>{};}
    Result<void> Redo(CommandContext& ctx) override {return edit?edit->Redo(ctx):Result<void>{};}
};
}
Unique<ICommand> CreateJFMReimportCommand(Ref<JFMWorkspaceStore> store,Ref<const JFMReimportPlan> plan,bool local,bool grid,bool fresh) {
    return CreateUnique<ReimportCommand>(std::move(store),std::move(plan),local,grid,fresh);
}
}
