#include "IO/JFMRuntimeJobs.hpp"
#include "Core/JobSystem/JobContext.hpp"
#include "Core/Diagnostics/OperationOutcome.hpp"

namespace SST::Prototypes::JFM {
std::uint64_t JFMRuntimeSlot::Invalidate(){std::scoped_lock lock(mutex);failure.reset();return ++generation;}
bool JFMRuntimeSlot::Publish(std::uint64_t expected,std::shared_ptr<const JFMRuntimeResult> value) {
    std::scoped_lock lock(mutex);
    if(expected!=generation)return false;
    result=std::move(value);return true;
}
std::shared_ptr<const JFMRuntimeResult> JFMRuntimeSlot::Snapshot() const {std::scoped_lock lock(mutex);return result;}
void JFMRuntimeSlot::Fail(std::uint64_t expected,JFMRuntimeFailure value) {std::scoped_lock lock(mutex);if(expected==generation)failure=std::move(value);}
std::optional<JFMRuntimeFailure> JFMRuntimeSlot::Failure() const {std::scoped_lock lock(mutex);return failure;}
namespace {
StructuredError error(std::string detail) {return {ErrorCategory::Validation,Severity::Error,"Runtime fit submission failed.",std::move(detail),"Supply a typed runtime submission.","JFM","jfm.runtime.request"};}
class RuntimeJob final:public IJob {
    JFMRuntimeFitRequest request;
    std::shared_ptr<JFMRuntimeSlot> slot;
public:
    RuntimeJob(JFMRuntimeFitRequest r,std::shared_ptr<JFMRuntimeSlot> s):request(std::move(r)),slot(std::move(s)){}
    std::string GetName()const override{return "JFM runtime fit/MC";}
    std::string GetType()const override{return "jfm.runtime.fit";}
    void Execute(JobContext& context) override {
        try {
            auto result=RunJFMRuntime(request,&context,context.GetStopToken());
            context.ThrowIfCancellationRequested();
            if(!slot->Publish(request.generation,std::move(result)))context.SetMessage("Stale model generation; result discarded.");
        } catch(const sst::math::model::ModelError& e) {
            slot->Fail(request.generation,{e.code,e.what()});
            if(e.code==sst::math::model::ErrorCode::Cancelled)throw JobCancelledException();
            throw OperationException(MakeOperationError(ErrorCategory::Validation,e.what(),"JFM runtime","jfm.runtime.model_error"));
        }
    }
};
class RuntimeCommand final:public ICommand {
    WeakRef<JobSystem> jobs;
public:
    explicit RuntimeCommand(WeakRef<JobSystem> j):jobs(std::move(j)){}
    std::string Description()const override{return "Fit runtime model";}
    Result<void> Execute(CommandContext& c)override {
        const auto submission=c.TryGet<std::shared_ptr<JFMRuntimeSubmission>>("jfm.runtime.submission");
        const auto system=jobs.lock();
        if(!system||!submission||!*submission||!(*submission)->slot)return error("Missing JobSystem or submission/slot.");
        auto& s=**submission;
        s.job=system->Submit(CreateRef<RuntimeJob>(s.request,s.slot));
        if(!s.job)return error("JobSystem rejected runtime job.");
        return {};
    }
};
}
Result<void> RegisterJFMRuntimeCommand(CommandRegistry& commands,WeakRef<JobSystem> jobs) {
    if(commands.HasCommand(CommandID("jfm.runtime.fit")))return {};
    CommandMeta meta;meta.id=CommandID("jfm.runtime.fit");meta.name="Fit runtime model";meta.category="JFM";
    meta.flags=CommandFlags::AsyncCapable|CommandFlags::HiddenFromPalette;
    return commands.Register(std::move(meta),[jobs](CommandContext&){return CreateUnique<RuntimeCommand>(jobs);});
}
}
