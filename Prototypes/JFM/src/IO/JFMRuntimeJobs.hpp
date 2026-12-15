#pragma once
#include "Analysis/JFMRuntimeFit.hpp"
#include "Core/Commands/CommandRegistry.hpp"
#include "Core/JobSystem/JobSystem.hpp"
#include <mutex>

namespace SST::Prototypes::JFM {
struct JFMRuntimeFailure { sst::math::model::ErrorCode code; std::string message; };
// Generation and publication share the mutex: an edit cannot race a stale publish.
class JFMRuntimeSlot {
public:
    std::uint64_t Invalidate();
    bool Publish(std::uint64_t, std::shared_ptr<const JFMRuntimeResult>);
    std::shared_ptr<const JFMRuntimeResult> Snapshot() const;
    void Fail(std::uint64_t, JFMRuntimeFailure);
    std::optional<JFMRuntimeFailure> Failure() const;
private:
    mutable std::mutex mutex;
    std::uint64_t generation = 0;
    std::shared_ptr<const JFMRuntimeResult> result;
    std::optional<JFMRuntimeFailure> failure;
};
struct JFMRuntimeSubmission {
    JFMRuntimeFitRequest request;
    std::shared_ptr<JFMRuntimeSlot> slot;
    JobId job = 0;
};
Result<void> RegisterJFMRuntimeCommand(CommandRegistry&, WeakRef<JobSystem>);
}
