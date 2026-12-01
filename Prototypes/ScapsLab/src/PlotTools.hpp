#pragma once
#include "Workflow.hpp"
#include "Core/Presentation/Panels/EditorWindow.hpp"
#include "sst/plotlab/host/PlotExportCommand.hpp"
#include "sst/plotlab/host/PlotTransferJobs.hpp"
#include "Core/ScientificRuntime/Python/PythonConsole.hpp"
#include "Core/Input/KeymapResolver.hpp"
#include "Core/Input/KeyBinding.hpp"
#include "Core/Platform/NativeFileDialog.hpp"
#include "Core/IO/TextFileIO.hpp"
#include <sst/plotlab/host/PlotTools.hpp>
#include <imgui.h>
#include <sstream>
#if DS_PYTHON_CAPI_AVAILABLE
#include <nanobind/nanobind.h>
#endif

namespace SST::ScapsLab {
class ConsoleJob final:public IJob {
public:
    std::string source,output;
    std::string GetName() const override{return "Python Console";}
    std::string GetType() const override{return "scapslab.console";}
    bool UsesPythonRuntime() const override{return true;}
    void Execute(JobContext& context) override{context.ThrowIfCancellationRequested();output=EvaluatePythonConsole(source);}
};
class ConsoleCommand final:public ICommand {
    JobSystem& jobs;Ref<ConsoleJob> job;Ref<JobId> id;
public:
    ConsoleCommand(JobSystem& jobs,Ref<ConsoleJob> job,Ref<JobId> id):jobs(jobs),job(std::move(job)),id(std::move(id)){}
    Result<void> Execute(CommandContext&) override{*id=jobs.Submit(job);return {};}
    std::string Description() const override{return "Run Python Console";}
};
class ApplyPaletteCommand final:public ICommand {
    Workflow& w;PaletteRequest request;
public:
    ApplyPaletteCommand(Workflow& w,PaletteRequest request):w(w),request(std::move(request)){}
    Result<void> Execute(CommandContext& context) override {
        auto command=CreateUnique<PaletteCommand>(w.plotSession.settings.palettes,request,[owner=&w]{owner->projectDirty=true;owner->RefreshDirty();});
        const auto result=command->Execute(context);if(!result)return result;
        w.preferProjectUndo=w.projectUndo.PushExecuted(std::move(command));return {};
    }
    std::string Description() const override{return "Apply plot palette";}
};
inline void RegisterPlotTools(Workflow& w) {
    RegisterPlotTransferJobs(*w.commands,*w.jobs);
    auto check=[](const auto& result){if(!result)throw std::runtime_error(result.Error().userMessage);};
    check(w.commands->Register({CommandID{"scapslab.plot.export"},"Export plot","ScapsLab",{}, {},CommandFlags::HiddenFromPalette},[&w](CommandContext& context){
        const auto* job=context.TryGet<Ref<PlotExportJob>>("job");const auto* id=context.TryGet<Ref<JobId>>("job_id");
        if(!job || !id || !*job || !(*job)->snapshot)throw std::invalid_argument("Missing plot export request");
        ValidatePlotExport(*(*job)->snapshot,(*job)->path,(*job)->format,(*job)->dpi);
        return CreateUnique<PlotExportCommand>(*w.jobs,*job,*id);
    }));
    check(w.commands->Register({CommandID{"scapslab.console.run"},"Run Python Console","ScapsLab",{}, {},CommandFlags::HiddenFromPalette},[&w](CommandContext& context){
        const auto* job=context.TryGet<Ref<ConsoleJob>>("job");const auto* id=context.TryGet<Ref<JobId>>("job_id");
        if(!job || !id || !*job)throw std::invalid_argument("Missing Python source");return CreateUnique<ConsoleCommand>(*w.jobs,*job,*id);
    }));
    check(w.commands->Register({CommandID{"scapslab.palette.apply"},"Apply plot palette","ScapsLab",{}, {},CommandFlags::HiddenFromPalette},[&w](CommandContext& context){
        const auto* request=context.TryGet<PaletteRequest>("args");if(!request)throw std::invalid_argument("Missing palette");return CreateUnique<ApplyPaletteCommand>(w,*request);
    }));
}
}
