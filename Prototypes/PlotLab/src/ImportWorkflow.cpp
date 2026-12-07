#include "ImportWorkflow.hpp"
#include "FolderImport.hpp"
#include "PlotLabDocument.hpp"
#include "Core/JobSystem/JobContext.hpp"
#include "Core/IO/ImportPreview.hpp"
#include <algorithm>
#include <cmath>
#include <chrono>
#include <thread>
#include <cctype>

namespace SST::Prototypes::PlotLab {
using ImportWorker = MeasurementImportJob;
class ImportRun {
public:
    ImportRequest request;
    Ref<ImportWorker> worker;
    JobId current = 0;
    Ref<pl::Project> base;
    std::uint64_t revision = 0;
    std::shared_ptr<const ImportResult> result;
    bool cancelRequested = false;
};
class ImportStartCommand final : public ICommand {
    Document& document;
    ImportRequest request;
public:
    ImportStartCommand(Document& d,ImportRequest r):document(d),request(std::move(r)){}
    Result<void> Execute(CommandContext&) override {
        try{document.StartImport(std::move(request));return {};}
        catch(const std::exception& e){return StructuredError{ErrorCategory::Validation,Severity::Error,"Import request failed",e.what(),"Preview the input and check mapping/units.","PlotLab","plotlab.import.validation"};}
    }
    std::string Description() const override {return "Plan / import PlotLab inputs";}
};
JobId Document::ImportCommand(ImportRequest request) {
    const CommandID id{"plotlab.import"};
    if(!commands->HasCommand(id)) {
        auto registered=commands->Register({id,"Import files","PlotLab","",{},CommandFlags::None},[](CommandContext& context)->Unique<ICommand> {
            auto* doc=context.TryGet<Document*>("document");auto* request=context.TryGet<ImportRequest>("request");
            if(!doc || !request)return {};return CreateUnique<ImportStartCommand>(**doc,std::move(*request));
        });
        if(!registered)throw std::runtime_error(registered.Error().technicalDetails);
    }
    CommandContext context;context.Set("document",this);context.Set("request",std::move(request));
    auto result=commands->Execute(id,std::move(context));if(!result)throw std::invalid_argument(result.Error().technicalDetails);
    return importRun->result->job;
}
JobId Document::StartImport(ImportRequest request) {
    if(importRun && importRun->result->running)throw std::invalid_argument("An import is running; cancel it before starting another");
    if(request.paths.empty())throw std::invalid_argument("Select at least one import source");
    for(auto& path:request.paths){path=std::filesystem::absolute(path).lexically_normal();if(std::filesystem::is_directory(path) && std::find(request.folderRoots.begin(),request.folderRoots.end(),path)==request.folderRoots.end())request.folderRoots.push_back(path);}
    for(auto& root:request.folderRoots)root=std::filesystem::absolute(root).lexically_normal();
    auto roots=std::move(request.folderRoots);request.folderRoots.clear();
    std::sort(roots.begin(),roots.end(),[](const auto& a,const auto& b){return a.native().size()<b.native().size();});
    for(auto& root:roots)if(std::none_of(request.folderRoots.begin(),request.folderRoots.end(),[&](const auto& parent){auto relative=root.lexically_relative(parent);return !relative.empty() && *relative.begin()!="..";}))request.folderRoots.push_back(std::move(root));
    if(!request.folderRoots.empty())request.recursive=true;
    if(auto known=importRecipes.find(pl::importRecipeFingerprint(request.recipe));known!=importRecipes.end() && !(*known->second==request.recipe))throw std::invalid_argument("Import recipe fingerprint collision");
    if(request.publish && (request.previewProject!=project->id() || request.previewRevision!=project->revision()))throw std::invalid_argument("Project changed since preview; preview again");
    for(const auto& plan:request.accepted)if(!plan || !(plan->recipe==request.recipe) || std::find(request.paths.begin(),request.paths.end(),std::filesystem::u8path(plan->path))==request.paths.end())throw std::invalid_argument("Preview settings changed; preview again");
    if(!dataJobs){dataJobs=CreateRef<JobSystem>(bus,1);ownsDataJobs=true;}
    importRun=std::make_shared<ImportRun>();importRun->request=std::move(request);importRun->base=project;importRun->revision=project->revision();
    auto result=std::make_shared<ImportResult>();result->total=importRun->request.paths.size();result->project=project->id();result->revision=project->revision();result->generation=importRun->request.generation;result->folderRoots=importRun->request.folderRoots;result->placement=importRun->request.placement;result->refreshWorksheet=importRun->request.refreshWorksheet;result->refreshSource=importRun->request.refreshSource;importRun->result=std::move(result);
    StartImportItem();return importRun->result->job;
}
void Document::StartImportItem() {
    auto& run=*importRun;auto worker=FolderImportWorker(run.request);worker->request=run.request;worker->parentStop=importStop;
    worker->trusted=ImportRecipeTrusted(run.request.recipe);if(worker->trusted)worker->hooks=PythonImportHooks(run.request.recipe);worker->snapshot=project->operationSnapshot();
    run.worker=worker;run.current=importContext?importContext->SubmitJob(worker):dataJobs->Submit(worker);
    if(!run.current)throw std::runtime_error("Could not submit import job");
    auto result=std::make_shared<ImportResult>(*run.result);result->job=run.current;run.result=std::move(result);
}
std::shared_ptr<const ImportResult> Document::PollImport() {
    if(!importRun)return {};
    auto& run=*importRun;if(!run.result->running)return run.result;
    const auto status=dataJobs->GetJob(run.current);
    if(!status || status->status==JobStatus::Queued || status->status==JobStatus::Running)return run.result;
    auto result=std::make_shared<ImportResult>(*run.result);result->items=std::move(run.worker->items);result->total=result->items.size();
    result->cancelled=run.cancelRequested || status->status==JobStatus::Cancelled || importStop.stop_requested();
    const bool stale=project!=run.base || project->revision()!=run.revision;
    if(result->items.empty())result->items.emplace_back();
    if(status->status!=JobStatus::Completed || result->cancelled || stale) {
        for(auto& item:result->items){item.workbook=0;item.worksheet=0;}
        result->items.front().diagnostics.push_back({result->cancelled?pl::ImportError::Cancelled:pl::ImportError::Conflict,stale?"Project changed during import; preview again":status->errorMessage.empty()?"Import cancelled":status->errorMessage});
    } else if(!run.worker->operations.empty())try {
        for(const auto& item:result->items)if(item.worksheet && item.plan && !pl::importSourceUnchanged(*item.plan))throw std::invalid_argument("Source/config changed before publication; preview again");
        project->acceptScriptSnapshot(*run.worker->snapshot);
        auto group=undo->ScopedGroup("Import folder");const auto automatic=project->autoRecompute();project->setAutoRecompute(false);
        try{for(auto& operation:run.worker->operations)Execute(std::move(operation));auto committed=group.Commit();if(!committed)throw std::runtime_error(committed.Error().technicalDetails);}
        catch(...){(void)group.Cancel();project->setAutoRecompute(automatic);throw;}
        project->setAutoRecompute(automatic);
        const auto fingerprint=pl::importRecipeFingerprint(run.request.recipe);
        if(!importRecipes.contains(fingerprint)){importRecipes.emplace(fingerprint,std::make_shared<const pl::ImportRecipe>(run.request.recipe));importPresetsDirty=true;}
    } catch(const std::exception& e){for(auto& item:result->items){item.workbook=item.worksheet=0;}result->items.front().diagnostics.push_back({pl::ImportError::Conflict,e.what()});}
    else if(run.worker->operation && !run.worker->operation->empty())try {
        for(const auto& item:result->items)if(item.plan && !pl::importSourceUnchanged(*item.plan))throw std::invalid_argument("Source changed before publication; refresh preview");
        project->acceptOperationSnapshot(*run.worker->snapshot);Execute(std::move(*run.worker->operation));
        const auto fingerprint=pl::importRecipeFingerprint(run.request.recipe);
        if(!importRecipes.contains(fingerprint)){importRecipes.emplace(fingerprint,std::make_shared<const pl::ImportRecipe>(run.request.recipe));importPresetsDirty=true;}
        if(run.request.recipe.name!=pl::hzbImportRecipe().name && !importPresets.contains(run.request.recipe.name)){importPresets.emplace(run.request.recipe.name,run.request.recipe);importPresetsDirty=true;}
    } catch(const std::exception& e){result->items.front().diagnostics.push_back({pl::ImportError::Conflict,e.what()});}
    const bool failed=result->cancelled || stale || std::any_of(result->items.begin(),result->items.end(),[](const auto& item){return !item.plan || !item.plan->ready() || !item.diagnostics.empty();});
    if(failed && result->folderRoots.empty())for(auto& item:result->items){item.workbook=0;item.worksheet=0;}
    result->validated=(!failed || (!result->folderRoots.empty() && !result->cancelled && !stale && std::any_of(result->items.begin(),result->items.end(),[](const auto& item){return item.plan && item.plan->ready() && item.plan->fullyValidated && item.diagnostics.empty();}))) && std::all_of(result->items.begin(),result->items.end(),[](const auto& item){return item.plan && (item.plan->fullyValidated || !item.plan->ready());});
    result->running=false;run.worker.reset();run.request={};run.base.reset();run.result=std::move(result);return run.result;
}
void Document::CancelImport() {
    if(importRun && importRun->result->running){importRun->cancelRequested=true;(void)dataJobs->RequestCancel(importRun->current);}
}
void Document::WaitImportItem() {
    if(importContext && importRun && importRun->result->running)(void)importContext->WaitForJob(importRun->current);
}
JobId Document::CommitImport(std::shared_ptr<const ImportResult> preview,bool replaceLocal,bool acceptGrid,bool asNew) {
    if(!preview || preview->running || preview->cancelled || preview->items.size()!=preview->total)throw std::invalid_argument("Wait for a complete preview before Import");
    ImportRequest request;request.folderRoots=preview->folderRoots;request.publish=true;request.previewRevision=preview->revision;request.previewProject=preview->project;
    if(!asNew){request.placement=preview->placement;request.refreshWorksheet=preview->refreshWorksheet;request.refreshSource=preview->refreshSource;}
    request.replaceLocal=replaceLocal;request.acceptGrid=acceptGrid;
    for(const auto& item:preview->items) {
        if(!item.plan)throw std::invalid_argument("Preview failed; preview again");
        if(request.paths.empty())request.recipe=item.plan->recipe;
        request.paths.push_back(std::filesystem::u8path(item.plan->path));
        if(item.diagnostics.empty())request.accepted.push_back(item.plan);
        else {auto rejected=std::make_shared<pl::ImportPlan>(*item.plan);rejected->diagnostics.insert(rejected->diagnostics.end(),item.diagnostics.begin(),item.diagnostics.end());request.accepted.push_back(std::move(rejected));}
    }
    return ImportCommand(std::move(request));
}
JobId Document::RefreshImport(pl::Id worksheet,pl::Id source,std::optional<std::filesystem::path> path) {
    const auto& link=pl::importLink(*project,worksheet,source);
    const auto recipe=importRecipes.find(link.recipeFingerprint);
    if(recipe==importRecipes.end())throw std::invalid_argument("Saved import profile missing; use Import as New with explicit settings");
    ImportRequest request;request.recipe=*recipe->second;request.validate=true;request.refreshWorksheet=worksheet;request.refreshSource=source;
    request.paths={path.value_or(std::filesystem::u8path(link.path))};return ImportCommand(std::move(request));
}
void Document::RelinkImport(pl::Id worksheet,pl::Id source,const std::filesystem::path& path) {
    Execute(pl::relinkImportSource(*project,worksheet,source,path));
}
bool Document::ImportRecipeTrusted(const pl::ImportRecipe& recipe) const {
    return !pl::hasImportHooks(recipe) || (pythonTrusted && std::find(trustedImportRecipes.begin(),trustedImportRecipes.end(),recipe)!=trustedImportRecipes.end());
}
void Document::TrustImportRecipe(const pl::ImportRecipe& recipe) {
    TrustPython();
    if(std::find(trustedImportRecipes.begin(),trustedImportRecipes.end(),recipe)==trustedImportRecipes.end())trustedImportRecipes.push_back(recipe);
}
}
