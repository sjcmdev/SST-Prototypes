#include "PlotWorkflow.hpp"
#include "Core/JobSystem/JobContext.hpp"

namespace SST::Prototypes::PlotLab {
namespace {
class RecomputeWait final : public IJob {
public:
    pl::RecomputeJob work;
    std::string GetName() const override {return "Recalculate linked columns";}
    std::string GetType() const override {return "plotlab.recalculate";}
    void Execute(JobContext& context) override {
        context.SetStage("Recompute DAG");
        if(!work.waitReady(context.GetStopToken())){work.cancel();throw JobCancelledException();}
        context.ThrowIfCancellationRequested();context.SetProgress(1,1);
    }
};
class RecalculateCommand final : public ICommand {
public:
    std::function<void()> run;
    Result<void> Execute(CommandContext&) override {run();return {};}
    std::string Description() const override {return "Recalculate linked columns";}
};
}
JobId Document::Recalculate(bool wait) {
    CancelRecalculation();
    if(!dataJobs){dataJobs=CreateRef<JobSystem>(bus,1);ownsDataJobs=true;}
    const CommandID command{"plotlab.recalculate"};
    if(!commands->HasCommand(command)) {
        auto registered=commands->Register({command,"Recalculate linked columns","PlotLab","",{},CommandFlags::AsyncCapable},[](CommandContext& context)->Unique<ICommand> {
            auto run=context.TryGet<std::function<void()>>("recalculate");if(!run)return {};
            auto command=CreateUnique<RecalculateCommand>();command->run=*run;return command;
        });
        if(!registered)throw std::runtime_error(registered.Error().technicalDetails);
    }
    CommandContext context;context.Set("recalculate",std::function<void()>{[&] {
        recomputeWork=project->recompute();auto work=CreateRef<RecomputeWait>();work->work=recomputeWork;
        recomputeJob=importContext?importContext->SubmitJob(work):dataJobs->Submit(work);
        if(!recomputeJob){recomputeWork.cancel();throw std::runtime_error("Could not submit recalculation job");}
    }});
    const auto result=commands->Execute(command,std::move(context));if(!result)throw std::runtime_error(result.Error().technicalDetails);
    if(wait)recomputeWork.wait();return recomputeJob;
}
void Document::CancelRecalculation() {
    if(recomputeJob && dataJobs)(void)dataJobs->RequestCancel(recomputeJob);
    if(recomputeJob)recomputeWork.cancel();recomputeJob=0;
}
void Document::UpdateDerived(pl::Id output,const pl::AnalysisRecipe& recipe,std::uint64_t gesture) {
    Execute(project->updateDerived(output,recipe),gesture,output);
}
pl::Id Document::Derive(pl::AnalysisRecipe recipe) {
    if(!pl::isDerivedOperation(recipe.settings.operation) || recipe.settings.methodVersion!=2)throw std::invalid_argument("Choose derivative, integral or smoothing version 2");
    if(recipe.id.empty())recipe.id="derived-"+std::to_string(project->reserveId());
    const auto firstNewId=project->objects().empty()?pl::Id{}:project->objects().rbegin()->first;
    const auto id=recipe.id;auto& analysis=Workflow().analysis;analysis.Submit(std::move(recipe));
    if(analysis.Wait().stage!=AnalysisStage::PreviewReady)throw pl::AnalysisException(analysis.Status().error,analysis.Status().message);
    analysis.Accept();
    for(const auto& [key,o]:project->objects())if(key>firstNewId)if(const auto* col=std::get_if<pl::Column>(&o->data);col && col->producer && col->producer->recipe.id==id)
        for(const auto& output:col->producer->outputs)if(output.channel==pl::DerivedChannel::Values)return output.column;
    throw std::runtime_error("Analysis did not publish linked columns");
}
}
