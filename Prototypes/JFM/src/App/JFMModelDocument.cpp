#include "App/JFMModelDocument.hpp"
#include "Analysis/JFMRuntimeGpu.hpp"
#include "App/JFMUserSettings.hpp"
#include "Core/JobSystem/JobContext.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <set>

namespace SST::Prototypes::JFM {
using namespace sst::math::model;
namespace {
StructuredError error(std::string detail) {
    return {ErrorCategory::Validation,Severity::Error,"Model operation failed.",std::move(detail),
        "Correct the draft or select an IV curve in amperes.","JFM model","jfm.model"};
}
class EditCommand final : public ICommand {
    Ref<JFMWorkspaceStore> store;
    JFMModelEdit edit;
    std::optional<JFMModelDraft> before;
public:
    EditCommand(Ref<JFMWorkspaceStore> s,JFMModelEdit e):store(std::move(s)),edit(std::move(e)){}
    std::string Description() const override{return "Edit fit model";}
    bool IsUndoable() const noexcept override{return true;}
    bool CanMerge(const ICommand& next) const noexcept override {
        auto* n=dynamic_cast<const EditCommand*>(&next);
        return n&&edit.gesture&&edit.gesture==n->edit.gesture&&edit.project==n->edit.project&&store==n->store;
    }
    Result<void> Merge(Unique<ICommand> next) override {
        if(!CanMerge(*next))return error("Cannot merge unrelated model edits.");
        edit.draft=std::move(static_cast<EditCommand&>(*next).edit.draft);return {};
    }
    std::size_t ByteSize() const noexcept override {
        auto size=[](const auto& d){return d?d->text.size()+d->parameters.size()*sizeof(Parameter)+d->ir.nodes.size()*sizeof(Node):0;};
        return sizeof(*this)+size(before)+size(edit.draft);
    }
    Result<void> Execute(CommandContext&) override {
        before=store->GetModelDraft(edit.project);
        if(!store->SetModelDraft(edit.project,edit.draft))return error("Project is closed.");return {};
    }
    Result<void> Undo(CommandContext&) override {
        if(!store->SetModelDraft(edit.project,before))return error("Project is closed.");return {};
    }
    Result<void> Redo(CommandContext&) override {
        if(!store->SetModelDraft(edit.project,edit.draft))return error("Project is closed.");return {};
    }
};
std::shared_ptr<const JFMModelPreview> preview(std::shared_ptr<const JFMRuntimeRevision> revision,
    Ref<const JFMCharacteristicData> data,CharacteristicId id,double temperature,
    std::span<const double> values,std::string runId,std::stop_token stop,Ref<const JFMRuntimeData> frozen={},bool coarse=false) {
    auto out=std::make_shared<JFMModelPreview>();out->revision=std::move(revision);out->characteristic=id;out->runId=std::move(runId);
    if(frozen)for(std::size_t i=0;i<frozen->measured.size();++i)out->voltage.push_back(frozen->inputs.at(i*2));
    else if(data) {
        const auto count=std::min(data->voltage.size(),coarse?std::size_t(512):Limits::points);
        out->coarse=coarse&&count<data->voltage.size();out->voltage.reserve(count);
        for(std::size_t i=0;i<count;++i)out->voltage.push_back(data->voltage[count>1?i*(data->voltage.size()-1)/(count-1):0]);
    }
    else for(int i=0;i<161;++i)out->voltage.push_back(-.2+i*.005);
    if(out->voltage.size()>Limits::points)throw ModelError(ErrorCode::Limit,{},"Preview point limit");
    std::vector<double> inputs;inputs.reserve(out->voltage.size()*2);
    if(!frozen)for(double v:out->voltage){inputs.push_back(v);inputs.push_back(temperature);}
    const auto inputValues=frozen?std::span<const double>(frozen->inputs):std::span<const double>(inputs);
    const auto& model=*out->revision->compiled;Workspace work;work.prepare(model,0);
    out->current.resize(out->voltage.size());
    auto status=evaluate_batch(model,{inputValues,out->voltage.size()},values,{}, {out->current,{}},work,stop);
    if(!status)throw ModelError(status.code,status.node,"Preview evaluation failed; previous curve retained");
    return out;
}
class CompileJob final : public IJob {
    JFMModelDraft draft;
    Ref<JFMModelCompileSlot> slot;
    std::uint64_t generation;
    Ref<const JFMCharacteristicData> data;
    CharacteristicId characteristic;
    double temperature;
    std::shared_ptr<const JFMRuntimeRevision> pinned;
    std::vector<double> parameters;
    std::string runId;
    Ref<const JFMRuntimeData> frozen;
    bool coarse;
    bool warmGpu;
    std::shared_ptr<const JFMRuntimeRevision> lastValid;
public:
    CompileJob(JFMModelDraft d,Ref<JFMModelCompileSlot> s,std::uint64_t g,
        Ref<const JFMCharacteristicData> v,CharacteristicId id,double t,
        std::shared_ptr<const JFMRuntimeRevision> p={},std::vector<double> values={},std::string run={},Ref<const JFMRuntimeData> input={},bool cheap=false,
        std::shared_ptr<const JFMRuntimeRevision> fallback={},bool gpu=false)
        :draft(std::move(d)),slot(std::move(s)),generation(g),data(std::move(v)),characteristic(id),temperature(t),
         pinned(std::move(p)),parameters(std::move(values)),runId(std::move(run)),frozen(std::move(input)),coarse(cheap),warmGpu(gpu),lastValid(std::move(fallback)){}
    std::string GetName() const override{return "Compile fit model and preview";}
    std::string GetType() const override{return "jfm.model.compile";}
    void Execute(JobContext& context) override {
        const auto start=std::chrono::steady_clock::now();auto out=std::make_shared<JFMModelCompilation>();
        out->worker=std::this_thread::get_id();ModelDefinition author;
        try {
            context.ThrowIfCancellationRequested();
            if(draft.loadStatus!=ErrorCode::Ok)throw ModelError(draft.loadStatus,{},draft.diagnostic.c_str());
            if(pinned)out->revision=pinned;
            else {
                if(draft.authoredIR) {
                    author=*draft.authoredIR;author.parameters=draft.parameters;
                    for(const auto& n:author.nodes)for(auto operand:n.operands)
                        if(std::none_of(author.nodes.begin(),author.nodes.end(),[&](const auto& q){return q.id==operand;}))
                            throw ModelError(ErrorCode::Arity,n.id,"Connect the missing input pin");
                    const bool unitsChanged=std::any_of(author.nodes.begin(),author.nodes.end(),[&](const auto& n) {
                        if(n.op!=Op::Parameter)return false;
                        auto p=std::find_if(author.parameters.begin(),author.parameters.end(),[&](const auto& p){return p.id==n.parameter;});
                        return p!=author.parameters.end()&&p->signature!=n.signature;
                    });
                    if(unitsChanged)UpdateJFMNodeSignatures(author);
                    if(runId.empty()) {
                        std::vector<SourceSpan> spans;out->formulaText=PrintJFMFormula(author,&spans);
                        for(std::size_t i=0;i<author.nodes.size();++i)author.nodes[i].source=spans[i];
                    }
                }else author=ParseJFMFormula(draft.text,draft.parameters);
                out->revision=CompileJFMRuntime({draft.id,draft.revision,author});
            }
            out->compileMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
            out->semanticHash=JFMModelSemanticHash(*out->revision->compiled);
            if(parameters.empty())for(const auto& p:out->revision->compiled->parameters())parameters.push_back(p.value);
            out->preview=preview(out->revision,data,characteristic,temperature,parameters,runId,context.GetStopToken(),frozen,coarse);
        } catch(const ModelError& e) {
            JFMModelDiagnostic diag{e.code,e.node,{},e.what()};
            if(auto* syntax=dynamic_cast<const JFMFormulaError*>(&e))diag.source=syntax->source;
            else if(auto n=std::find_if(author.nodes.begin(),author.nodes.end(),[&](const auto& n){return n.id==e.node;});n!=author.nodes.end()) {
                diag.source=n->source;
                for(std::size_t k=0;k<n->operands.size();++k)if(std::none_of(author.nodes.begin(),author.nodes.end(),[&](const auto& q){return q.id==n->operands[k];})){diag.pin=std::uint32_t(k);break;}
            }
            out->diagnostic=std::move(diag);
            out->compileMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
            if(!out->revision)out->revision=lastValid;
            if(!out->revision&&draft.validRevision) {
                try {out->revision=CompileJFMRuntime({draft.id,draft.validRevision,draft.ir});}
                catch(const ModelError&) {}
            }
            if(out->revision && !out->preview) {
                try {
                    std::vector<double> p;for(const auto& v:out->revision->compiled->parameters())p.push_back(v.value);
                    out->preview=preview(out->revision,data,characteristic,temperature,p,runId,context.GetStopToken(),frozen,coarse);
                } catch(const ModelError&) {}
            }
        }
        context.ThrowIfCancellationRequested();
        const auto gpuRevision=warmGpu&&!out->diagnostic&&!pinned&&!coarse&&runId.empty()?out->revision:nullptr;
        slot->Publish(generation,std::move(out));
        // Publish the CPU preview first; NVRTC warms the semantic cache on this worker.
        if(gpuRevision)(void)PrepareJFMRuntimeGpu(*gpuRevision,context.GetStopToken());
    }
};
bool running(const Ref<JobSystem>& jobs,JobId id) {
    auto status=jobs->TryGetStatus(id);return status&&(*status==JobStatus::Queued||*status==JobStatus::Running);
}
}
std::uint64_t JFMModelCompileSlot::Invalidate(){std::scoped_lock lock(mutex);result.reset();return ++generation;}
void JFMModelCompileSlot::Publish(std::uint64_t expected,std::shared_ptr<const JFMModelCompilation> value) {
    std::scoped_lock lock(mutex);if(expected==generation)result=std::move(value);
}
std::shared_ptr<const JFMModelCompilation> JFMModelCompileSlot::Snapshot() const {std::scoped_lock lock(mutex);return result;}
JFMModelDocuments::JFMModelDocuments(Ref<JFMWorkspaceStore> s,Ref<JobSystem> j,Ref<CommandRegistry> c,Ref<JFMUserSettingsStore> preferences)
    :store(std::move(s)),jobs(std::move(j)),commands(std::move(c)),settings(std::move(preferences)) {
    if(!commands->HasCommand(CommandID("jfm.model.edit"))) {
        CommandMeta meta;meta.id=CommandID("jfm.model.edit");meta.name="Edit fit model";meta.category="JFM";
        meta.flags=CommandFlags::Undoable|CommandFlags::HiddenFromPalette;
        auto registered=commands->Register(std::move(meta),[s=store](CommandContext& context)->Unique<ICommand> {
            auto* edit=context.TryGet<JFMModelEdit>("jfm.model.edit");return edit?CreateUnique<EditCommand>(s,*edit):nullptr;
        });
        if(!registered)throw std::runtime_error("Cannot register model edit command");
    }
    auto registered=RegisterJFMRuntimeCommand(*commands,jobs);
    if(!registered)throw std::runtime_error("Cannot register runtime command");
}
JFMModelDocuments::~JFMModelDocuments(){for(auto& [project,s]:sessions){Cancel(project);s.compile->Invalidate();if(s.compileJob)(void)jobs->RequestCancel(s.compileJob);}}
JFMModelSession& JFMModelDocuments::Session(ProjectHandle project){return sessions[project];}
Result<void> JFMModelDocuments::Edit(JFMModelEdit edit) {
    if(auto current=store->GetModelDraft(edit.project);current&&current->loadStatus!=ErrorCode::Ok)return error("Unsupported model draft is read-only.");
    if(edit.draft && (edit.draft->text.size()>JFMFormulaLimit || edit.draft->parameters.size()>Limits::parameters ||
        edit.draft->layout.size()>Limits::nodes || (edit.draft->authoredIR&&(edit.draft->authoredIR->nodes.size()>Limits::nodes||edit.draft->authoredIR->inputs.size()>Limits::inputs)) ||
        !std::isfinite(edit.draft->sigmaA) || edit.draft->sigmaA<0 ||
        edit.draft->samples<1 || edit.draft->samples>30000))return error("Draft limits or noise settings are invalid.");
    if(edit.draft) {
        std::set<sst::math::model::NodeId> ids;
        for(const auto& item:edit.draft->layout)if(!std::isfinite(item.x)||!std::isfinite(item.y)||!ids.insert(item.node).second)
            return error("Layout positions must be finite and NodeId unique.");
    }
    CommandContext context;context.Set("jfm.model.edit",std::move(edit));
    auto result=commands->Execute(CommandID("jfm.model.edit"),std::move(context));
    if(!result)return result.Error();return {};
}
Result<void> JFMModelDocuments::EditNode(ProjectHandle project,const JFMNodeEdit& edit,std::uint64_t gesture) {
    auto& session=Session(project);auto draft=store->GetModelDraft(project);
    if(!draft)return error("Create a model first.");
    try {
        ApplyJFMNodeEdit(*draft,edit);
        auto result=Edit({project,std::move(draft),gesture});
        if(result)session.nodeDiagnostic.reset();return result;
    }catch(const ModelError& e) {
        JFMModelDiagnostic diagnostic{e.code,e.node,{},e.what()};
        if(edit.action==JFMNodeAction::Connect||edit.action==JFMNodeAction::Disconnect){diagnostic.node=edit.node;diagnostic.pin=edit.pin;}
        const auto& ir=draft->authoredIR?*draft->authoredIR:draft->ir;
        if(auto n=std::find_if(ir.nodes.begin(),ir.nodes.end(),[&](const auto& n){return n.id==diagnostic.node;});n!=ir.nodes.end())diagnostic.source=n->source;
        session.nodeDiagnostic=std::move(diagnostic);return error(e.what());
    }
}
void JFMModelDocuments::Schedule(ProjectHandle project,JFMModelSession& s,bool compile) {
    (void)project;if(!s.draft)return;
    if(s.compileJob)(void)jobs->RequestCancel(s.compileJob);
    const auto generation=s.compile->Invalidate();s.compiling=true;
    s.compileJob=jobs->SubmitAfter(CreateRef<CompileJob>(*s.draft,s.compile,generation,s.data,s.characteristic,
        s.temperatureK,compile?nullptr:s.valid,std::vector<double>{},std::string{},nullptr,s.gesture,s.valid,settings&&settings->GetSnapshot().fitMonteCarlo.preferGpu),Time::Milliseconds(75),JobPriority::High);
    if(!s.compileJob){s.compiling=false;s.status="Compile job rejected";}
}
void JFMModelDocuments::OnUpdate(float) {
    const auto active=store->GetActiveProjectHandle();
    for(const auto& project:store->GetProjects()) {
        auto& s=Session(project.handle);const auto version=store->GetProjectRevision(project.handle);
        if(s.projectRevision!=version) {
            auto draft=store->GetModelDraft(project.handle);
            const bool edited=(draft?draft->revision:0)!=s.observedRevision;
            s.observedRevision=draft?draft->revision:0;
            s.draft=std::move(draft);s.projectRevision=version;
            if(edited) {
                s.nodeDiagnostic.reset();
                Cancel(project.handle);s.viewedRun.clear();
                if(!s.draft){s.valid.reset();s.preview.reset();s.reference.reset();s.compile->Invalidate();if(s.compileJob)(void)jobs->RequestCancel(s.compileJob);store->SetRuntimePreview(project.handle,{},{});}
                else Schedule(project.handle,s,true);
            }
        }
        if(project.handle==active) {
            const auto id=store->GetSelectedCharacteristicId();const auto record=store->FindCharacteristicRecord({active,id});
            const auto data=record?record->data:nullptr;const double t=record?record->info.temperatureK.value_or(300):300;
            if(s.characteristic!=id||s.data!=data||s.temperatureK!=t) {
                s.characteristic=id;s.data=data;s.temperatureK=t;
                if(s.draft)Schedule(active,s,!s.valid||s.valid->model.revision!=s.draft->revision);
            }
        }
        auto completion=s.compile->Snapshot();
        if(completion&&completion!=s.completion) {
            s.completion=completion;s.compiling=false;
            if(completion->revision) {
                if(s.viewedRun.empty())s.valid=completion->revision;
                if(s.viewedRun.empty()&&s.draft&&s.valid->model.revision==s.draft->revision) {
                    (void)store->PublishModelIR(project.handle,s.valid->model,completion->formulaText);
                    s.draft=store->GetModelDraft(project.handle);
                }
            }
            if(completion->preview) {
                const bool refinement=s.preview&&s.preview->coarse&&!completion->preview->coarse&&
                    s.preview->revision->model.revision==completion->preview->revision->model.revision;
                if(!s.gesture&&!refinement)s.reference=s.preview;
                s.preview=completion->preview;store->SetRuntimePreview(project.handle,s.preview,s.reference);
            }
        }
        if(s.compiling&&!running(jobs,s.compileJob)) {
            s.compiling=false;auto job=jobs->GetJob(s.compileJob);
            if(job&&job->status==JobStatus::Failed)s.status=job->errorMessage;
        }
        auto result=s.run->Snapshot();
        if(result&&result!=s.result) {
            s.result=result;
            auto run=result->fit;
            if(!result->monteCarlo.samples.empty())run.population=std::shared_ptr<const JFMMonteCarloResult>(result,&result->monteCarlo);
            (void)store->AppendRuntimeRun(project.handle,s.runRevision->model,std::move(run));
            s.status="Saved run "+result->fit.id+" / revision "+std::to_string(result->fit.revision);
        }
        if(auto failure=s.run->Failure())s.status=failure->message;
        if(s.runJob) {
            auto job=jobs->GetJob(s.runJob);s.runBusy=job&&(job->status==JobStatus::Queued||job->status==JobStatus::Running);
            if(job&&job->status==JobStatus::Cancelled)s.status="Run cancelled; completed results retained";
            if(job&&job->status==JobStatus::Failed)s.status=job->errorMessage;
        }
        if(s.refineAfterCompile&&!s.compiling) {
            s.refineAfterCompile=false;
            if(s.valid&&s.draft&&s.valid->model.revision==s.draft->revision&&s.viewedRun.empty())Schedule(project.handle,s,false);
        }
    }
}
Result<void> JFMModelDocuments::Run(ProjectHandle project,bool mc) {
    auto& s=Session(project);
    if(!s.draft||!s.valid||s.compiling||s.valid->model.revision!=s.draft->revision||
        (s.completion&&s.completion->diagnostic))return error("Current draft must compile before a run.");
    if(!s.data||s.data->current.empty()||s.data->current.size()!=s.data->voltage.size())return error("Select a curve with current in A.");
    if(running(jobs,s.runJob))return error("Cancel or wait for the current run.");
    // A previous job may have finished between Tick and this click.
    if(auto completed=s.run->Snapshot();completed&&completed!=s.result) {
        auto run=completed->fit;
        if(!completed->monteCarlo.samples.empty())run.population=Ref<const JFMMonteCarloResult>(completed,&completed->monteCarlo);
        (void)store->AppendRuntimeRun(project,s.runRevision->model,std::move(run));s.result=std::move(completed);
    }
    auto data=std::make_shared<JFMRuntimeData>();data->measured=s.data->current;
    data->inputs.reserve(data->measured.size()*2);
    for(double voltage:s.data->voltage){data->inputs.push_back(voltage);data->inputs.push_back(s.temperatureK);}
    if(s.draft->sigmaA>0)data->sigma.assign(data->measured.size(),s.draft->sigmaA);
    auto submission=std::make_shared<JFMRuntimeSubmission>();submission->slot=s.run;
    auto& r=submission->request;r.revision=s.valid;r.data=std::move(data);r.generation=s.run->Invalidate();
    r.characteristicId=s.characteristic;r.preferGpu=settings&&settings->GetSnapshot().fitMonteCarlo.preferGpu;
    for(const auto& p:s.valid->compiled->parameters())r.starts.push_back(p.value);
    r.runId="runtime-"+std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
    r.samples=mc?s.draft->samples:0;r.noise=s.draft->sigmaA>0?NoiseAssumption::KnownIndependentGaussian:NoiseAssumption::Estimated;
    CommandContext context;context.Set("jfm.runtime.submission",submission);
    auto result=commands->Execute(CommandID("jfm.runtime.fit"),std::move(context));if(!result)return result.Error();
    s.runRevision=s.valid;s.runJob=submission->job;s.runBusy=true;s.status=mc?"Monte Carlo running":"Fit running";return {};
}
void JFMModelDocuments::Cancel(ProjectHandle project) {
    auto& s=Session(project);if(running(jobs,s.runJob)){(void)jobs->RequestCancel(s.runJob);s.status="Cancellation requested; completed results retained";}s.run->Invalidate();
}
void JFMModelDocuments::ViewRun(ProjectHandle project,const std::string& id) {
    auto& s=Session(project);const auto p=store->GetProjectSnapshot(project);
    auto run=std::find_if(p.runtimeRuns.begin(),p.runtimeRuns.end(),[&](const auto& r){return r.id==id;});
    if(run==p.runtimeRuns.end()||!s.draft)return;
    if(!run->input||run->input->inputs.size()!=run->input->measured.size()*2){s.status="Legacy run has no frozen IV inputs; its parameters and diagnostics remain available.";return;}
    auto model=std::find_if(p.runtimeModels.begin(),p.runtimeModels.end(),[&](const auto& m){return m.id==run->modelId&&m.revision==run->revision;});
    if(model==p.runtimeModels.end())return;
    auto d=*s.draft;d.id=model->id;d.revision=model->revision;d.validRevision=0;d.parameters=model->definition.parameters;d.authoredIR=model->definition;
    d.loadStatus=model->loadStatus;d.diagnostic=model->diagnostic;
    if(s.compileJob)(void)jobs->RequestCancel(s.compileJob);
    auto generation=s.compile->Invalidate();s.compiling=true;s.viewedRun=id;
    s.compileJob=jobs->Submit(CreateRef<CompileJob>(std::move(d),s.compile,generation,nullptr,run->characteristicId,s.temperatureK,
        nullptr,run->parameters,id,run->input));
}
void JFMModelDocuments::BackToLive(ProjectHandle project){auto& s=Session(project);s.viewedRun.clear();Schedule(project,s,true);}
void JFMModelDocuments::RefinePreview(ProjectHandle project){auto& s=Session(project);if(s.data&&s.data->voltage.size()>512)s.refineAfterCompile=true;}
}
