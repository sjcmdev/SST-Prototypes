#pragma once
#include "Workflow.hpp"
#include "Core/Presentation/Panels/EditorWindow.hpp"
#include "Core/Presentation/PlotExport.hpp"
#include "Core/Presentation/PlotTransferJobs.hpp"
#include "Core/ScientificRuntime/Python/PythonConsole.hpp"
#include "Core/Input/KeymapResolver.hpp"
#include "Core/Input/KeyBinding.hpp"
#include "Core/Platform/NativeFileDialog.hpp"
#include "Core/IO/TextFileIO.hpp"
#include "Prototypes/PlotLab/src/PlotLabExport.hpp"
#include <imgui.h>
#include <sstream>
#if DS_PYTHON_CAPI_AVAILABLE
#include <nanobind/nanobind.h>
#endif

namespace SST::ScapsLab {
inline void WriteActivePlot(const sst::plotlab::GraphSnapshot& snapshot,const std::string& path,const std::string& format,double dpi) {
    ValidatePlotExport(snapshot,path,format,dpi);
    if(format=="csv") {
        std::ostringstream out;out.precision(17);out<<"series,x,y\n";
        for(const auto& series:snapshot.series)for(std::size_t i=0;i<series.x.size();++i){out<<'"';for(char c:series.label){out<<c;if(c=='"')out<<'"';}out<<"\","<<series.x[i]<<','<<series.y.at(i)<<'\n';}
        std::string error;if(!TextFileIO::Save(Path::FromResolved(std::filesystem::u8path(path)),out.str(),error))throw std::runtime_error(error);
    } else Prototypes::PlotLab::ExportGraph(snapshot,std::filesystem::u8path(path),format,dpi,SCAPSLAB_PLOTLAB_PYTHON);
}
inline void WritePlotWithBackground(const sst::plotlab::GraphSnapshot& snapshot,const std::string& path,const std::string& format,double dpi,PlotColour background) {
    if(format=="csv"){WriteActivePlot(snapshot,path,format,dpi);return;}
#if DS_PYTHON_CAPI_AVAILABLE
    namespace nb=nanobind;
    nb::gil_scoped_acquire gil;
    (void)Prototypes::PlotLab::ResolveFont(snapshot.fontFamily,snapshot.fontFile,SCAPSLAB_PLOTLAB_PYTHON);
    auto exporter=nb::module_::import_("sst_plotlab.exporter");
    auto lock=exporter.attr("_export_lock");lock.attr("__enter__")();
    try {
        nb::dict options;auto colour=nb::make_tuple(background[0],background[1],background[2],background[3]);
        options["savefig.facecolor"]=colour;options["figure.facecolor"]=colour;options["axes.facecolor"]=colour;options["savefig.transparent"]=background[3]==0;
        auto context=nb::module_::import_("matplotlib").attr("rc_context")(options);context.attr("__enter__")();
        try{WriteActivePlot(snapshot,path,format,dpi);}catch(...){context.attr("__exit__")(nb::none(),nb::none(),nb::none());throw;}
        context.attr("__exit__")(nb::none(),nb::none(),nb::none());
    }catch(...){lock.attr("__exit__")(nb::none(),nb::none(),nb::none());throw;}
    lock.attr("__exit__")(nb::none(),nb::none(),nb::none());
#else
    (void)background;WriteActivePlot(snapshot,path,format,dpi);
#endif
}
class ConsoleJob final:public IJob {
public:
    std::string source,output;
    std::string GetName() const override{return "Python Console";}
    std::string GetType() const override{return "scapslab.console";}
    bool UsesPythonRuntime() const override{return true;}
    void Execute(JobContext& context) override{context.ThrowIfCancellationRequested();output=EvaluatePythonConsole(source);}
};
struct PaletteRequest {std::string target;std::vector<PlotColour> colours;};
class PaletteCommand final:public ICommand {
    Workflow& w;PaletteRequest request;
public:
    PaletteCommand(Workflow& w,PaletteRequest request):w(w),request(std::move(request)){}
    Result<void> Execute(CommandContext&) override {
        if(request.target.empty() || request.colours.empty() || request.colours.size()>64)throw std::invalid_argument("Expected plot ID or * and 1..64 colours");
        for(const auto& c:request.colours)for(float v:c)if(!std::isfinite(v) || v<0 || v>1)throw std::invalid_argument("Colours require finite RGBA values in [0,1]");
        if(request.target=="*")w.plotSession.settings.palettes.clear();
        w.plotSession.settings.palettes[request.target]=std::move(request.colours);w.projectDirty=true;return {};
    }
    std::string Description() const override{return "Apply plot palette";}
};
class ConsoleCommand final:public ICommand {
    JobSystem& jobs;Ref<ConsoleJob> job;Ref<JobId> id;
public:
    ConsoleCommand(JobSystem& jobs,Ref<ConsoleJob> job,Ref<JobId> id):jobs(jobs),job(std::move(job)),id(std::move(id)){}
    Result<void> Execute(CommandContext&) override{*id=jobs.Submit(job);return {};}
    std::string Description() const override{return "Run Python Console";}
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
        const auto* request=context.TryGet<PaletteRequest>("args");if(!request)throw std::invalid_argument("Missing palette");return CreateUnique<PaletteCommand>(w,*request);
    }));
}
}
