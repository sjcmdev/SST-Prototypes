#pragma once
#include "IO/PrototypeWorkflow.hpp"
#include "CapLabCommands.hpp"
#include "Core/Threading/ThreadAffinity.hpp"
#include <chrono>
#include <thread>

namespace SST::Prototypes::CapLab {
// Own the same services and workflow as the panel, across headless commands.
class PythonSession {
public:
    PythonSession() : jobs(CreateRef<JobSystem>(nullptr,1)), bus(CreateRef<EventBus>()),
        undo(CreateRef<UndoStack>()), commands(CreateRef<CommandRegistry>()), state(jobs,bus,undo) {
        RequireMainThread();
        RegisterCommands(commands,bus,state);
        subscription=bus->Subscribe<DocumentRequested>([this](const auto& event) {
            state.Start(event.operation,event.target,event.sources,event.recursive);
        });
    }
    ~PythonSession() { jobs->Shutdown(true); }
    static void RequireMainThread() {
        if(!Threading::IsMainThread()) throw std::runtime_error("CapLab operations require the Core main thread; cancel may run from another thread");
    }
    void Wait() {
        while(const auto job=jobs->GetJob(state.activeJob)) {
            if(job->status!=JobStatus::Queued && job->status!=JobStatus::Running)break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    bool Undo() {
        RequireMainThread();const bool result=bool(undo->Undo());bus->ProcessQueue();return result;
    }
    bool Redo() {
        RequireMainThread();const bool result=bool(undo->Redo());bus->ProcessQueue();return result;
    }
    void RunCV(AnalysisSettings settings,bool suggest) {
        RequireMainThread();
        const auto started=state.RequestCV(std::move(settings),suggest);
        if(!started)throw std::invalid_argument(started.Error().technicalDetails);
        bus->ProcessQueue();
        if(!state.activeJob)throw std::runtime_error(state.status);
        Wait();state.OnUpdate(0);
        if(state.failure)throw std::runtime_error(state.failure->code+": "+state.failure->technicalDetails);
        if(suggest?!state.cvProposal:!state.analysisDraft)throw std::runtime_error(state.status);
    }
    Ref<JobSystem> jobs;
    Ref<EventBus> bus;
    Ref<UndoStack> undo;
    Ref<CommandRegistry> commands;
    CapLabWorkflow state;
private:
    SubscriptionHandle subscription;
};
}
