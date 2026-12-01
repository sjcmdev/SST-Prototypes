#include "Workflow.hpp"
#include "PlotTools.hpp"
#include "Core/ScientificRuntime/Python/PythonApi.hpp"
#include "Commands/Commands.hpp"
#include "Library/PythonLibrary.hpp"
#include <thread>
#include "Core/ScientificRuntime/Python/PythonInterpreter.hpp"
#include "Core/Threading/ThreadAffinity.hpp"
#if DS_PYTHON_CAPI_AVAILABLE
#include <nanobind/nanobind.h>
#include <nanobind/stl/string.h>
namespace nb=nanobind;
NB_MODULE(sst_scapslab, m) {
    using namespace SST; using namespace SST::ScapsLab;
    nb::class_<Workflow>(m,"Session")
        .def("__init__",[](Workflow *self,const std::string &document) {
            auto parsed=Json::parse(document);if(parsed.is_null()) parsed=ReadProject(SCAPSLAB_PROJECT);
            const auto hardware=std::thread::hardware_concurrency();
            new(self) Workflow(CreateRef<JobSystem>(nullptr,hardware>1?hardware-1:1)); if(parsed.is_object() && parsed.contains("devices")) self->SetWorkspace(UnpackResults(parsed));else self->Current().SetDocument(NormalizeDocument(SelfContained(std::move(parsed))));
        })
        .def("start",[](Workflow &s,const std::string &request) {
            try {
                auto value=Json::parse(request);const auto op=value.at("operation").get<std::string>();
                if(op=="plot_copy" || op=="plot_send_office" || op=="plot_export" || op=="export_results")
                    if(Threading::IsMainThread())PlotRaster::Start();
                if(op=="plot_copy_settings") {
                    if(value.contains("settings")){const auto settings=PlotClipboard::ReadSettings(value.at("settings"));s.settings["plot_copy"]["last_used"]=PlotClipboard::WriteSettings(settings);s.SaveSettings();}
                    return Json{{"ok",true},{"settings",s.settings.value("plot_copy",Json::object())}}.dump();
                }
                if(op=="plot_image_open" || op=="plot_paste") {
                    auto job=CreateRef<PlotImportJob>();job->clipboard=op=="plot_paste";if(!job->clipboard)job->path=std::filesystem::u8path(value.at("path").get<std::string>());
                    auto id=CreateRef<JobId>(0);CommandContext context;context.Set("plot.transfer.job",Ref<IJob>(job));context.Set("plot.transfer.id",id);
                    const auto result=s.commands->Execute(CommandID{"plot.transfer.submit"},std::move(context));if(!result)throw std::invalid_argument(result.Error().userMessage);
                    {nb::gil_scoped_release release;while(true){if(Threading::IsMainThread())PlotRaster::Pump();const auto status=s.jobs->TryGetStatus(*id);if(status && (*status==JobStatus::Completed || *status==JobStatus::Failed || *status==JobStatus::Cancelled))break;std::this_thread::sleep_for(std::chrono::milliseconds(5));}}
                    const auto status=s.jobs->GetJob(*id);if(status->status!=JobStatus::Completed)throw std::runtime_error(status->errorMessage);
                    return Json{{"ok",true},{"job_id",*id},{"snapshot",PlotClipboard::Encode(*job->snapshot)}}.dump();
                }
                if(op=="plot_copy" || op=="plot_send_office") {
                    Ref<IJob> job;Ref<PlotCopyJob> copy;
                    const auto settings=PlotClipboard::ReadSettings(value.value("settings",s.settings.value("plot_copy",Json::object()).value("last_used",Json())));
                    if(op=="plot_copy"){copy=CreateRef<PlotCopyJob>();copy->settings=settings;copy->page=value.value("page",true);copy->snapshot=PlotClipboard::Decode(value.at("snapshot"));job=copy;}
                    else {auto office=CreateRef<PlotOfficeJob>();office->settings=settings;office->path=std::filesystem::u8path(value.at("path").get<std::string>());office->emf=value.value("emf",true);for(const auto& plot:value.at("plots"))office->plots.push_back({plot.at("name"),PlotClipboard::Decode(plot.at("snapshot"))});job=office;}
                    auto id=CreateRef<JobId>(0);CommandContext context;context.Set("plot.transfer.job",job);context.Set("plot.transfer.id",id);
                    const auto result=s.commands->Execute(CommandID{"plot.transfer.submit"},std::move(context));if(!result)throw std::invalid_argument(result.Error().userMessage);
                    {nb::gil_scoped_release release;while(true){if(Threading::IsMainThread())PlotRaster::Pump();const auto status=s.jobs->TryGetStatus(*id);if(status && (*status==JobStatus::Completed || *status==JobStatus::Failed || *status==JobStatus::Cancelled))break;std::this_thread::sleep_for(std::chrono::milliseconds(5));}}
                    const auto status=s.jobs->GetJob(*id);if(status->status!=JobStatus::Completed)throw std::runtime_error(status->errorMessage);
                    if(copy)PlotClipboard::Copy(copy->image,value.value("page",true),settings.format);
                    return Json{{"ok",true},{"job_id",*id}}.dump();
                }
                if(op=="palette_apply") {
                    CommandContext context;context.Set("args",PaletteRequest{value.at("plot_id"),value.at("colours_rgba").get<std::vector<PlotColour>>()});
                    const auto result=s.commands->Execute(CommandID{"scapslab.palette.apply"},std::move(context));
                    if(!result)throw std::invalid_argument(result.Error().userMessage);
                    return Json{{"ok",true}}.dump();
                }
                if(op=="console") {
                    auto job=CreateRef<ConsoleJob>();job->source=value.at("source");auto id=CreateRef<JobId>(0);
                    CommandContext context;context.Set("job",job);context.Set("job_id",id);
                    const auto result=s.commands->Execute(CommandID{"scapslab.console.run"},std::move(context));
                    if(!result)throw std::invalid_argument(result.Error().userMessage);
                    {nb::gil_scoped_release release;while(true){auto status=s.jobs->TryGetStatus(*id);if(status && (*status==JobStatus::Completed || *status==JobStatus::Failed || *status==JobStatus::Cancelled))break;std::this_thread::sleep_for(std::chrono::milliseconds(5));}}
                    const auto status=s.jobs->GetJob(*id);
                    if(status->status!=JobStatus::Completed)throw std::runtime_error(status->errorMessage);
                    return Json{{"ok",true},{"output",job->output},{"job_id",*id}}.dump();
                }
                if(op=="plot_export") {
                    auto snapshot=std::make_shared<sst::plotlab::GraphSnapshot>();
                    const auto ranges=value.at("ranges").get<std::array<double,4>>();snapshot->ranges={ranges[0],ranges[1],ranges[2],ranges[3]};
                    snapshot->widthMm=value.value("width_mm",120.);snapshot->heightMm=value.value("height_mm",90.);
                    for(const auto& entry:value.at("series")) {
                        auto& series=snapshot->series.emplace_back();series.label=entry.at("label");series.x=entry.at("x").get<std::vector<double>>();series.y=entry.at("y").get<std::vector<double>>();
                        if(series.x.size()!=series.y.size())throw std::invalid_argument("Series x/y size mismatch");series.kind=sst::ui::plot::SeriesKind::Line;series.style.color=entry.value("colour_rgba",PlotColour{0,0,0,1});
                    }
                    auto job=CreateRef<PlotExportJob>();job->snapshot=std::move(snapshot);job->path=value.at("path");job->format=value.at("format");job->dpi=value.value("dpi",300.);job->writer=WriteActivePlot;auto id=CreateRef<JobId>(0);
                    CommandContext context;context.Set("job",job);context.Set("job_id",id);const auto result=s.commands->Execute(CommandID{"scapslab.plot.export"},std::move(context));
                    if(!result)throw std::invalid_argument(result.Error().userMessage);return Json{{"ok",true},{"job_id",*id}}.dump();
                }
                s.bindingBoundsReply=op=="parameter_bounds";
                s.bindingLibraryReply=op=="library";s.bindingLibraryData=value.value("include_data",false);
                Json response;
                if(op=="evaluate_sweep"){response=s.Exec(Cmd::EvaluateSweep::Make(value.at("expression")));if(response.value("ok",false))response["values"]=s.sweepExpressionValues;}
                else if(op=="device_groups")response=s.Exec(Cmd::SetDeviceGroups::Make(ReadDeviceGroups(value.at("groups"))));
                else if(op=="named_sweep_lists")response=s.Exec(Cmd::SetNamedLists::Make(value.at("lists").get<NamedSweepLists>()));
                else if(op=="add_shot_simulation"){std::optional<ActionKind> kind;for(int i=0;i<kActionCount;++i)if(value.at("kind")==ActionId(ActionKind(i)))kind=ActionKind(i);if(!kind)throw std::invalid_argument("Unknown simulation kind");response=s.Exec(Cmd::AddShotSimulation::Make(value.at("device_id"),value.at("run_id"),*kind));}
                else if(op=="library")response=s.Exec(Cmd::LibraryOperation::Make(Library::Python::ReadRequest(value)));
                else if(op=="batch_load" || op=="batch_import_sbf" || op=="batch_save")response=s.Exec(Cmd::SetBatchSettings::With({{"path",value.at("path")},{"file_action",op=="batch_save"?"save":"load"}}));
                else if(op=="run_settings")response=s.Exec(Cmd::SetRunPlan::Make(CreateRef<const RunPlan>(ReadRunPlan(value.at("actions")))));
                else if(op=="single_shot")response=s.Exec(Cmd::SingleShot::Make(value.contains("actions")?CreateRef<const RunPlan>(ReadRunPlan(value.at("actions"))):nullptr));
                else if(op=="update_current_single_shot")response=s.Exec(Cmd::UpdateSingleShot::With());
                else if(op=="run_batch" && (value.contains("actions") || value.contains("spec") || value.contains("columns")))response=s.Exec(Cmd::RunBatch::Make(value.contains("spec")?ReadBatchDraft(value.at("spec")):s.Current().batch,value.contains("columns")?ReadRecorderDraft(value.at("columns")):s.Current().recorder,value.contains("actions")?CreateRef<const RunPlan>(ReadRunPlan(value.at("actions"))):s.Current().runPlanEdited?s.Current().runPlan:nullptr));
                else response=s.Dispatch(value);
                if(op=="parameter_bounds" && response.value("ok",false)) {
                    if(value.value("action",std::string("inspect"))=="inspect") {
                        auto rows=Json::object();const auto table=BoundsTable();
                        for(const auto& [key,b]:*table)rows[key]={{"hard_min",b.hardMin},{"hard_max",b.hardMax},{"soft_min",b.softMin},{"soft_max",b.softMax},{"unit",b.unit},{"display_unit",b.displayUnit},{"display_scale",b.displayScale},{"scale",b.scale==ParameterScale::Log?"log":"linear"},{"step",b.step},{"format",b.format},{"integer",b.integer},{"allow_infinity",b.allowInfinity},{"source",b.source},{"note",b.note},{"origin",b.userOverride?"user":"default"}};
                        response["parameter_bounds"]=std::move(rows);
                    }
                    s.response=response;
                }
                if((op=="run_settings" || op=="select_bias") && response.value("ok",false))s.response=s.Snapshot();
                return response.dump();
            }
            catch(const Assets::Error &e) {return Json{{"ok",false},{"error",{{"code",Assets::CodeName(e.code)},{"message",e.what()}}}}.dump();}
            catch(const std::exception &e) {return Json{{"ok",false},{"error",{{"code","invalid_request"},{"message",e.what()}}}}.dump();}
        })
        .def("poll",[](Workflow &s) {
            if(Threading::IsMainThread())PlotRaster::Pump();s.OnUpdate(0); Json j={{"running",s.Pending() || s.boundsFileBusy || s.tutorial.Automatic()},{"auto_recalculate_pending",(s.autoRecalculate && s.Current().needsRecalculate) || (s.autoRecalculateBand && s.Current().needsBand)},{"status",s.status},{"response",s.response}};
            const auto& d=s.Current();j["live"]={{"revision",d.revision},{"iv_preview_revision",d.previewRev},{"voltage_V",d.previewV},{"J_A_m2",d.previewJ},{"band_revision",d.bandRevision},{"resolution_every_nth",s.livePreviewStride},{"gesture_stride",d.liveStride}};
            if(s.bindingBoundsReply && !s.boundsFileDiagnostic.empty())j["response"]={{"ok",false},{"error",{{"code","invalid_bounds_file"},{"message",s.boundsFileDiagnostic}}}};
            j["tutorial"]=s.tutorial.Report();
            if(s.bindingLibraryReply && !s.Pending())j["response"]=Library::Python::Reply(s.library,s.bindingLibraryData);
            j["paused"]=s.ActiveOp() && s.ActiveOp()->paused.load();
            j["batch_progress"]={{"completed",s.batchCompleted},{"total",s.batchTotal}};
            if(const auto aj=s.ActiveJob()) { const auto p=s.jobs->GetJob(aj); if(p) j["progress"]={{"completed",p->completedWork},{"total",p->totalWork},{"stage",p->currentStage}}; }
            return j.dump();
        });
}
#endif
namespace SST::ScapsLab {
std::vector<double> EvaluateSweepExpression(const std::string& expression) {
#if DS_PYTHON_CAPI_AVAILABLE
    if(!PythonInterpreter::IsRuntimeInitialized())throw std::runtime_error("Bundled Python runtime is not ready");
    struct Gil {PyGILState_STATE state=PythonInterpreter::AcquireRuntimeGil();~Gil(){PythonInterpreter::ReleaseRuntimeGil(state);}} gil;
    try {
        std::vector<double> values;
        {nb::object np=nb::module_::import_("numpy");nb::dict globals;globals["np"]=np;globals["__builtins__"]=nb::dict();
        nb::object result=nb::steal<nb::object>(PyRun_String(expression.c_str(),Py_eval_input,globals.ptr(),globals.ptr()));
        if(!result.is_valid())throw nb::python_error();
        nb::object sequence=np.attr("asarray")(result,nb::arg("dtype")="float64");
        if(nb::cast<int>(sequence.attr("ndim"))!=1)throw std::invalid_argument("Expression must return a one-dimensional numeric list");
        const auto count=nb::len(sequence);if(count<1 || count>10000)throw std::invalid_argument("List requires 1..10000 values");
        for(std::size_t i=0;i<count;++i){const double value=nb::cast<double>(sequence[nb::int_(i)]);if(!std::isfinite(value))throw std::invalid_argument("List values must be finite");values.push_back(value);}}
        return values;
    } catch(const std::exception& e) {const std::string message=e.what();PyErr_Clear();throw std::invalid_argument(message);}
#else
    throw std::runtime_error("Bundled Python support is unavailable");
#endif
}
void RegisterPython() {
#if DS_PYTHON_CAPI_AVAILABLE
    static bool registered=false;
    if(registered) return;
    if(Py_IsInitialized() || PyImport_AppendInittab("sst_scapslab",PyInit_sst_scapslab)!=0) throw std::runtime_error("Register ScapsLab before Python startup");
    registered=true;
#endif
}
}
