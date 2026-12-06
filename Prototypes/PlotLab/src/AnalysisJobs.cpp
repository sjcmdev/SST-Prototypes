#include "AnalysisJobs.hpp"
#include <sst/plotlab/AnalysisPublication.hpp>
#include "Core/JobSystem/JobContext.hpp"
#include <algorithm>
#include <chrono>
#include <set>
#include <thread>

namespace SST::Prototypes::PlotLab {
namespace {
struct Submission {Ref<JobSystem> jobs;Ref<AnalysisJob> work;JobId id=0;JobContext* context=nullptr;};
class SubmitCommand final : public ICommand {
public:
    explicit SubmitCommand(Ref<Submission> submission):submission(std::move(submission)) {}
    Result<void> Execute(CommandContext&) override {submission->id=submission->context?submission->context->SubmitJob(submission->work):submission->jobs->Submit(submission->work);return {};}
    std::string Description() const override {return "Run scientific analysis";}
private:
    Ref<Submission> submission;
};
const pl::Column& Column(const std::shared_ptr<const pl::Object>& object) {return std::get<pl::Column>(object->data);}
}
pl::AnalysisInput AnalysisSource::View() const {
    pl::AnalysisInput input;
    input.x=std::get<std::vector<double>>(Column(x).values());input.y=std::get<std::vector<double>>(Column(y).values());
    input.xUnits=Column(x).units;input.yUnits=Column(y).units;
    if(sigma) {input.sigma=std::get<std::vector<double>>(Column(sigma).values());input.sigmaUnits=Column(sigma).units;input.sigmaColumn=sigma->id;}
    input.rowIds=std::get<pl::Worksheet>(worksheet->data).rows;input.excluded=excluded;
    input.project=project;input.revision=revision;input.worksheet=worksheet->id;input.xColumn=x->id;input.yColumn=y->id;return input;
}
AnalysisSource CaptureAnalysisSource(const pl::Project& project,const pl::AnalysisRecipe& recipe) {
    if(recipe.id.empty() || recipe.version!=1)throw std::invalid_argument("Expected a stable analysis recipe ID and version 1");
    AnalysisSource source;source.project=project.id();source.revision=project.revision();
    source.worksheet=project.objects().at(recipe.worksheet);
    const auto& sheet=std::get<pl::Worksheet>(source.worksheet->data);
    auto capture=[&](pl::Id id) {
        auto object=project.objects().at(id);
        if(object->parent!=recipe.worksheet || !std::holds_alternative<std::vector<double>>(Column(object).values()) ||
           std::get<std::vector<double>>(Column(object).values()).size()!=sheet.rows.size())
            throw std::invalid_argument("Analysis needs numeric columns from the selected worksheet");
        return object;
    };
    source.x=capture(recipe.xColumn);source.y=capture(recipe.yColumn);
    if(recipe.settings.weights!=pl::WeightSemantics::Unweighted || (recipe.settings.operation==pl::ScientificOperation::Integrate && recipe.settings.methodVersion==2 && recipe.sigmaColumn))source.sigma=capture(recipe.sigmaColumn);
    if(!source.sigma && recipe.settings.operation==pl::ScientificOperation::Integrate && recipe.settings.methodVersion==2 && !recipe.sigmaColumn) {
        pl::Id previousY=0;
        for(auto id:project.children(recipe.worksheet)) {const auto& c=std::get<pl::Column>(project.object(id).data);
            if(c.role==pl::Role::Y)previousY=id;
            if(c.role==pl::Role::YError && (c.errorOf==recipe.yColumn || (!c.errorOf && previousY==recipe.yColumn))){source.sigma=capture(id);break;}
        }
    }
    source.excluded.resize(sheet.rows.size());
    const pl::Plot* curve=recipe.graphCurve?&std::get<pl::Plot>(project.object(recipe.graphCurve).data):nullptr;
    if(curve && (curve->worksheet!=recipe.worksheet || curve->x!=recipe.xColumn || curve->y!=recipe.yColumn))throw std::invalid_argument("Graph curve sources changed");
    std::set<std::size_t> visible;
    if(recipe.excludeFiltered && !sheet.filters.empty())visible.insert(sheet.visibleRows.begin(),sheet.visibleRows.end());
    for(std::size_t i=0;i<sheet.rows.size();++i) {
        const auto row=sheet.rows[i];source.excluded[i]=(curve && !curve->mask.empty() && curve->mask.at(i)) || sheet.masks.contains(row) || Column(source.x).masks.contains(row) ||
            Column(source.y).masks.contains(row) || (source.sigma && Column(source.sigma).masks.contains(row)) ||
            (recipe.excludeFiltered && !sheet.filters.empty() && !visible.contains(i));
    }
    return source;
}
void AnalysisJob::Execute(JobContext& context) {
    const auto cancelled=[&]{return context.IsCancellationRequested() || parentStop.stop_requested();};
    const auto checkCancellation=[&]{if(cancelled())throw JobCancelledException();};
    // Release immutable column owners when work ends, even while Core keeps job metadata.
    auto inputs=std::move(items);
    if(inputs.empty())throw std::invalid_argument("Resubmit analysis with a fresh source snapshot");
    auto output=std::make_shared<AnalysisJobResult>();
    output->project=inputs.front().source.project;output->revision=inputs.front().source.revision;
    const auto start=std::chrono::steady_clock::now();
    auto model=userModel;
    if(globalRecipe) {
        std::vector<pl::GlobalAnalysisItem> datasets;
        for(const auto& item:inputs){output->maskCopiedBytes+=item.source.excluded.size();datasets.push_back({item.id,item.source.View(),item.recipe.settings.parameters});output->recipes.push_back(*globalRecipe);}
        auto computed=pl::analyzeGlobal(datasets,*globalRecipe,{cancelled,[&](double progress){context.SetProgress(static_cast<float>(progress),1);}},model);
        if(computed.fit.error==pl::AnalysisError::Cancelled)checkCancellation();
        output->items=std::move(computed.items);
        output->items.push_back({globalRecipe->id+".global",globalRecipe->id,std::make_shared<const pl::ScientificResult>(std::move(computed.fit))});
        output->recipes.resize(output->items.size(),*globalRecipe);
        context.SetProgress(1,1);
    } else
    for(auto& item:inputs) {
        checkCancellation();output->maskCopiedBytes+=item.source.excluded.size();
        auto computed=pl::analyze(item.source.View(),item.recipe.settings,{cancelled,[&](double progress){context.SetProgress(static_cast<float>(output->items.size()+progress),static_cast<float>(inputs.size()));}},model);
        if(computed.error==pl::AnalysisError::Cancelled)checkCancellation();
        output->items.push_back({std::move(item.id),item.recipe.id,std::make_shared<const pl::ScientificResult>(std::move(computed))});
        output->recipes.push_back(std::move(item.recipe));
        context.SetProgress(static_cast<float>(output->items.size()),static_cast<float>(inputs.size()));
        item.source={};
    }
    checkCancellation();
    output->elapsedMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();result=std::move(output);
}
AnalysisController::AnalysisController(Document& doc,Ref<JobSystem> pool):document(doc),jobs(std::move(pool)) {
    if(!jobs)throw std::invalid_argument("Pass the shared Core JobSystem to analysis");
    if(!document.commands->HasCommand(CommandID{"plotlab.analysis.run"})) {
        auto registered=document.commands->Register({CommandID{"plotlab.analysis.run"},"Run scientific analysis","PlotLab","",{},CommandFlags::AsyncCapable},
            [](CommandContext& context)->Unique<ICommand> {
                const auto* submission=context.TryGet<Ref<Submission>>("analysis.submission");
                return submission?CreateUnique<SubmitCommand>(*submission):nullptr;
            });
        if(!registered)throw std::runtime_error(registered.Error().technicalDetails);
    }
}
AnalysisController::~AnalysisController() {if(work)(void)jobs->RequestCancel(status.job);}
JobId AnalysisController::Submit(pl::AnalysisRecipe recipe,pl::UserAnalysisModel model,bool preview) {
    const auto id=recipe.id;std::vector<std::pair<std::string,pl::AnalysisRecipe>> batch;batch.emplace_back(id,std::move(recipe));
    if(!batch.front().second.globalInputs.empty()) {
        auto global=batch.front().second;
        for(const auto& input:global.globalInputs) {
            auto local=global;local.globalInputs.clear();local.worksheet=input.worksheet;local.xColumn=input.xColumn;local.yColumn=input.yColumn;local.sigmaColumn=input.sigmaColumn;
            if(!input.parameters.empty())local.settings.parameters=input.parameters;
            batch.emplace_back(input.id,std::move(local));
        }
        batch.front().second.globalInputs.clear();
        if(preview)global.settings.tolerance=std::max(global.settings.tolerance,1e-5);
        return SubmitBatch(std::move(batch),std::move(model),preview,std::move(global));
    }
    return SubmitBatch(std::move(batch),std::move(model),preview);
}
JobId AnalysisController::SubmitBatch(std::vector<std::pair<std::string,pl::AnalysisRecipe>> recipes,pl::UserAnalysisModel model,bool preview,std::optional<pl::AnalysisRecipe> global) {
    Cancel();status.preview.reset();status.stage=AnalysisStage::Failed;status.error=pl::AnalysisError::InvalidInput;
    status.message="Analysis request rejected; correct settings and recalculate";
    if(recipes.empty())throw std::invalid_argument("Select at least one analysis source");
    const auto sourceProject=document.project;
    auto next=CreateRef<AnalysisJob>();next->globalRecipe=std::move(global);std::set<std::string> ids;
    for(auto& [id,recipe]:recipes) {
        if(id.empty() || !ids.insert(id).second)throw std::invalid_argument("Analysis batch item IDs must be nonempty and unique");
        if(!recipe.globalInputs.empty())throw std::invalid_argument("Submit global recipes individually, not as independent batch items");
        if(pl::usesUserAnalysisModel(recipe.settings) && !document.PythonTrusted())
            throw pl::AnalysisException(pl::AnalysisError::Trust,"Trust this project before executing its user model");
        auto source=CaptureAnalysisSource(*sourceProject,recipe);
        if(source.sigma)recipe.sigmaColumn=source.sigma->id;
        if(preview)recipe.settings.tolerance=std::max(recipe.settings.tolerance,1e-5);
        next->items.push_back({std::move(id),std::move(recipe),std::move(source)});
    }
    if(std::any_of(next->items.begin(),next->items.end(),[](const auto& item){return pl::usesUserAnalysisModel(item.recipe.settings);}))next->userModel=std::move(model);
    auto submission=CreateRef<Submission>();submission->jobs=jobs;submission->work=next;
    submission->context=document.ActiveJobContext();if(submission->context)next->parentStop=submission->context->GetStopToken();
    CommandContext context;context.Set("analysis.submission",submission);
    const auto outcome=document.commands->Execute(CommandID{"plotlab.analysis.run"},std::move(context));
    if(!outcome)throw std::runtime_error(outcome.Error().technicalDetails);
    base=sourceProject;coarsePreview=preview;work=std::move(next);status.progress=0;
    status.job=submission->id;status.exact=!preview;status.stage=AnalysisStage::Running;status.error=pl::AnalysisError::None;status.message="Computing analysis";return status.job;
}
void AnalysisController::Cancel() {
    if(work) {(void)jobs->RequestCancel(status.job);work.reset();status.stage=AnalysisStage::Cancelled;status.error=pl::AnalysisError::Cancelled;status.message="Analysis cancelled";}
}
const AnalysisStatus& AnalysisController::Poll() {
    if(!work) {
        if(status.stage==AnalysisStage::Accepted && std::any_of(status.outputWorksheets.begin(),status.outputWorksheets.end(),[&](auto id){return document.project->objects().contains(id) && std::get<pl::Worksheet>(document.project->object(id).data).analysisOutdated;})) {
            status.stage=AnalysisStage::Stale;status.error=pl::AnalysisError::Stale;status.message="Source changed; recalculate analysis";
        }
        if(status.stage==AnalysisStage::PreviewReady && (base.lock()!=document.project || resultRevision!=document.project->revision())) {
            status.stage=AnalysisStage::Stale;status.error=pl::AnalysisError::Stale;status.message="Source changed; recalculate analysis";
        }
        return status;
    }
    const auto job=jobs->GetJob(status.job);
    if(job)status.progress=job->totalWork>0?std::clamp(job->completedWork/job->totalWork,0.f,1.f):0;
    if(!job || job->status==JobStatus::Queued || job->status==JobStatus::Running)return status;
    auto finished=std::move(work);
    if(job->status==JobStatus::Cancelled || job->cancellationRequested) {status.stage=AnalysisStage::Cancelled;status.error=pl::AnalysisError::Cancelled;status.message="Analysis cancelled";return status;}
    if(base.lock()!=document.project || (finished->result && finished->result->revision!=document.project->revision())) {status.stage=AnalysisStage::Stale;status.error=pl::AnalysisError::Stale;status.message="Source changed; recalculate analysis";return status;}
    if(job->status==JobStatus::Failed || !finished->result) {status.stage=AnalysisStage::Failed;status.error=pl::AnalysisError::Model;status.message=job->errorMessage.empty()?"Analysis failed without diagnostic details.":job->errorMessage;return status;}
    const auto& items=finished->result->items;
    const auto ok=std::count_if(items.begin(),items.end(),[](const auto& item){return item.result->ok();});
    if(!ok) {status.stage=AnalysisStage::Failed;status.error=items.front().result->error;status.message=items.front().result->message.empty()?"Analysis failed without diagnostic details.":items.front().result->message;return status;}
    resultRevision=document.project->revision();status.preview=std::move(finished->result);status.stage=AnalysisStage::PreviewReady;status.error=pl::AnalysisError::None;
    status.message=coarsePreview?"Live preview; release control for exact result":"Exact result ready to accept";if(!coarsePreview)UpdateReports();return status;
}
const AnalysisStatus& AnalysisController::Wait() {if(work && document.ActiveJobContext())(void)document.ActiveJobContext()->WaitForJob(status.job);while(Poll().stage==AnalysisStage::Running)std::this_thread::sleep_for(std::chrono::milliseconds(1));return status;}
void AnalysisController::UpdateReports() {
    std::vector<pl::Object> updates;auto& project=*document.project;
    for(const auto& item:status.preview->items){const auto& r=*item.result;if(!r.ok())continue;
        for(const auto& [id,object]:project.objects()){const auto* sheet=std::get_if<pl::Worksheet>(&object->data);if(!sheet || object->name!="Fit report")continue;
            const auto recipe=sheet->source.find("analysis.recipe_id"),dataset=sheet->source.find("analysis.item_id");if(recipe==sheet->source.end() || dataset==sheet->source.end() || recipe->second!=item.recipeId || dataset->second!=item.id)continue;
            for(auto columnId:project.children(id)){const auto& old=project.object(columnId);if(!std::holds_alternative<pl::Column>(old.data))continue;std::optional<double> value;
                for(std::size_t j=0;j<r.parameters.size();++j){if(old.name==r.parameterDefinitions[j].name)value=r.parameters[j];if(old.name==r.parameterDefinitions[j].name+" standard error")value=r.standardErrors[j];}
                if(old.name=="Objective" || old.name=="Global objective")value=r.objective;if(old.name=="R squared")value=r.rSquared;
                if(old.name=="Degrees of freedom" || old.name=="Global degrees of freedom")value=r.degreesOfFreedom;
                if(old.name=="Used points")value=static_cast<double>(r.usedPoints);if(old.name=="Excluded points")value=static_cast<double>(r.excludedPoints);
                if(old.name=="Skipped points (masks/gaps)")value=static_cast<double>(r.skippedPoints);
                if(old.name=="X-intercept (fit coordinates)")value=pl::linearXIntercept(r).value_or(std::numeric_limits<double>::quiet_NaN());
                if(old.name=="Find X (first crossing)")value=r.foundX.value.value_or(std::numeric_limits<double>::quiet_NaN());if(old.name=="Find Y")value=r.foundY.value.value_or(std::numeric_limits<double>::quiet_NaN());
                if(old.name=="Find X at Y")value=r.settings.findXAtY.value_or(std::numeric_limits<double>::quiet_NaN());if(old.name=="Find Y at X")value=r.settings.findYAtX.value_or(std::numeric_limits<double>::quiet_NaN());
                if(old.name=="Find X status" || old.name=="Find Y status"){auto updated=old;std::get<pl::Column>(updated.data).values()=std::vector<std::string>{old.name=="Find X status"?r.foundX.message:r.foundY.message};updates.push_back(std::move(updated));}
                if(value){auto updated=old;std::get<pl::Column>(updated.data).values()=std::vector<double>{*value};updates.push_back(std::move(updated));}
            }
        }
    }
    if(!updates.empty()){document.Execute(project.change("Recalculate fit report",std::move(updates)));resultRevision=project.revision();}
}
void AnalysisController::Accept(pl::Id folder) {
    Poll();
    if(coarsePreview || status.stage!=AnalysisStage::PreviewReady || !status.preview)throw std::invalid_argument("Wait for an exact successful result before accepting");
    if(base.lock()!=document.project || resultRevision!=document.project->revision())throw std::invalid_argument("Source changed; recalculate analysis");
    auto publication=pl::publishAnalysis(*document.project,status.preview->items,status.preview->recipes,folder);
    document.Execute(std::move(publication.operation));
    document.workflowState.acceptedRecipes.insert(publication.recipes.begin(),publication.recipes.end());
    status.accepted=status.preview;status.outputWorksheets=std::move(publication.worksheets);status.publishedCopiedBytes=publication.copiedBytes;status.stage=AnalysisStage::Accepted;status.message="Analysis accepted";
}
}
