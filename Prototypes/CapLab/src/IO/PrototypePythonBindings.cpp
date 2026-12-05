#include "Core/ScientificRuntime/Python/OperationErrorJson.hpp"
#include "IO/PrototypePythonBindings.hpp"
#include "IO/ImportGroupsJson.hpp"
#include "IO/ImportScript.hpp"
#include "Core/Platform/ProcessRunner.hpp"
#include "Domain/CapLabBundleImport.hpp"
#include "Domain/CapLabSourceOperations.hpp"
#include "Domain/CapLabAnalysis.hpp"
#include "CapLabCommands.hpp"
#include "Core/Threading/ThreadAffinity.hpp"
#include "sst/plotlab/host/PlotExport.hpp"
#include "sst/plotlab/host/PlotRaster.hpp"
#include <thread>
#include <sst/plotlab/SnapshotJson.hpp>
#include <sst/physics/capacitance.hpp>
#include <sst/physics/arrhenius.hpp>
#include <sst/physics/materials.hpp>
#include <sst/physics/walter.hpp>
#include <sst/math/linear_fit.hpp>
#include <fstream>
#include <mutex>
#include <unordered_map>
#include "Core/ScientificRuntime/Python/PythonApi.hpp"
#include "Core/ScientificRuntime/Python/PythonGilScope.hpp"
#include "Core/ScientificRuntime/Python/PythonInterpreter.hpp"
#if DS_PYTHON_CAPI_AVAILABLE
#include <nanobind/nanobind.h>
#include "sst/plotlab/host/PlotEditingPython.hpp"
#include <nanobind/stl/string.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/function.h>
#include <nanobind/stl/vector.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/array.h>
namespace {
SST::Prototypes::CapLab::Json SourceDiffJson(const SST::Prototypes::CapLab::ImportSourceDiff& d,const SST::Prototypes::CapLab::Project& before,const SST::Prototypes::CapLab::Project& after) {
    using namespace SST::Prototypes::CapLab;
    if(!d.source.empty())return {{"measurement_id",d.measurementId},{"source",d.source},{"provenance_only",true}};
    Json cells=Json::array();
    auto value=[](const auto& v)->Json{if(!v)return nullptr;return std::visit([](const auto& n)->Json{return n;},*v);};
    auto metadata=[&](const Project& p) {auto result=SourceMetadata(p,d.measurementId);if(const auto source=p.sources.find(d.measurementId);source!=p.sources.end())WriteSourceColumns(result,source->second.sourceColumns);return result;};
    for(const auto& cell:d.changes.cells)cells.push_back({{"column",d.names.at(cell.column)},{"unit",d.units.at(cell.column)},{"row_index",cell.row},{"before",value(cell.before)},{"after",value(cell.after)}});
    return {{"measurement_id",d.measurementId},{"old_rows",d.oldRows},{"new_rows",d.newRows},{"changed_cells",d.changes.changedCells},
        {"cell_changes",cells},{"cell_changes_truncated",d.changes.changedCells>cells.size()},{"grid_changed",d.changes.gridChanged},
        {"unchanged",d.changes.unchanged},{"local_edits",d.changes.localEdits},{"schema_changed",d.changes.schemaChanged},{"can_apply",d.changes.canApply},
        {"old_sha256",d.oldSha256},{"new_sha256",d.newSha256},{"old_metadata",metadata(before)},{"new_metadata",metadata(after)}};
}
SST::Prototypes::CapLab::ImportSourceDiff SourceDiffFromJson(const SST::Prototypes::CapLab::Json& j) {
    using namespace SST::Prototypes::CapLab;ImportSourceDiff d;d.measurementId=j.at("measurement_id");d.source=j.value("source",std::string{});
    d.oldRows=j.value("old_rows",std::size_t{});d.newRows=j.value("new_rows",std::size_t{});d.changes.changedCells=j.value("changed_cells",std::size_t{});
    d.changes.gridChanged=j.value("grid_changed",false);d.changes.localEdits=j.value("local_edits",false);d.changes.unchanged=j.value("unchanged",false);
    d.changes.schemaChanged=j.value("schema_changed",false);d.changes.canApply=j.value("can_apply",true);return d;
}
nanobind::dict WalterSpectrumPython(sst::physics::WalterSpectrum result) {
    namespace nb=nanobind;
    auto array=[](std::vector<double> values) {
        auto *owned=new std::vector<double>(std::move(values));
        nb::capsule owner(owned,[](void *p) noexcept {delete static_cast<std::vector<double> *>(p);});
        return nb::ndarray<nb::numpy,double>(owned->data(),{owned->size()},owner);
    };
    nb::dict out;
    out["energy_eV"]=array(std::move(result.energy_eV));
    out["field_factor_V_m_C"]=array(std::move(result.factor));
    out["density_cm3_eV"]=array(std::move(result.density_cm3_eV));
    out["quality"]=nb::cast(std::move(result.quality));
    return out;
}
nanobind::dict WalterIntegralPython(const sst::physics::WalterIntegral &r, double lo, double hi, bool compat) {
    namespace nb=nanobind;
    nb::dict out;
    out["density_cm3"]=nb::cast(r.density_cm3); out["segments"]=nb::cast(r.segments); out["gaps"]=nb::cast(r.gaps);
    out["range_eV"]=nb::cast(std::vector<double>{lo,hi}); out["semantics"]=compat ? "ProPho-minus-trapz" : "ascending-clipped-trapezoids";
    return out;
}
nanobind::object PythonValue(const SST::Prototypes::CapLab::Json &value) {
    namespace nb=nanobind;
    if (value.is_null()) return nb::none();
    if (value.is_boolean()) return nb::bool_(value.get<bool>());
    if (value.is_number_unsigned()) return nb::int_(value.get<std::uint64_t>());
    if (value.is_number_integer()) return nb::int_(value.get<std::int64_t>());
    if (value.is_number_float()) return nb::float_(value.get<double>());
    if (value.is_string()) return nb::cast(value.get_ref<const std::string &>());
    if (value.is_array()) {
        nb::list result;
        for (const auto &v : value) result.append(PythonValue(v));
        return result;
    }
    nb::dict result;
    for (const auto &[key,v] : value.items()) result[nb::cast(key)]=PythonValue(v);
    return result;
}
SST::Prototypes::CapLab::Json AnalysisValue(nanobind::handle value) {
    namespace nb=nanobind;
    using SST::Prototypes::CapLab::Json;
    if (value.is_none()) return nullptr;
    if (nb::isinstance<nb::bool_>(value)) return nb::cast<bool>(value);
    if (nb::isinstance<nb::int_>(value)) return nb::cast<bool>(value.attr("__lt__")(0)) ? Json(nb::cast<std::int64_t>(value)) : Json(nb::cast<std::uint64_t>(value));
    if (nb::isinstance<nb::float_>(value)) {
        const auto v=nb::cast<double>(value);
        if (!std::isfinite(v)) throw std::runtime_error("Nonfinite analysis output");
        return v;
    }
    if (nb::isinstance<nb::str>(value)) return nb::cast<std::string>(value);
    if (nb::isinstance<nb::dict>(value)) {
        Json result=Json::object();
        for (const auto &[key,v] : nb::borrow<nb::dict>(value)) result[nb::cast<std::string>(key)]=AnalysisValue(v);
        return result;
    }
    if (!nb::isinstance<nb::list>(value) && !nb::isinstance<nb::tuple>(value)) throw std::runtime_error("Unsupported analysis output type");
    Json result=Json::array();
    for (auto v : nb::borrow<nb::iterable>(value)) result.push_back(AnalysisValue(v));
    return result;
}
// A caller-supplied operation ID lets another Python thread send the Core cancel command.
std::mutex runningMutex;
std::unordered_map<std::string,std::function<bool()>> runningOperations;
struct RunningOperation {
    std::string id;
    explicit RunningOperation(const std::string &id, std::function<bool()> cancel) : id(id) {
        if (id.empty()) return;
        if (id.size()>128) {cancel(); throw std::runtime_error("operation_id exceeds 128 characters");}
        std::lock_guard lock(runningMutex);
        if (runningOperations.contains(id)) {cancel(); throw std::runtime_error("operation_id already running");}
        runningOperations.emplace(id,std::move(cancel));
    }
    ~RunningOperation() {
        if (!id.empty()) {std::lock_guard lock(runningMutex); runningOperations.erase(id);}
    }
};
std::filesystem::path MaterialDataPath(const char *name = "caplab-materials.json") {
    const auto exe=SST::Platform::CurrentExecutablePath();
    if (exe) {
        const auto local=exe.Value().parent_path().Join(name).Native();
        if (std::filesystem::exists(local)) return local;
    }
    return std::filesystem::path(SST_CAPLAB_MATERIALS_JSON).parent_path()/name;
}
}
NB_MODULE(sst_caplab, module)
{
    SST::PlotEditingPython::Bind<SST::Prototypes::CapLab::CapLabWorkflow>(module);
    using namespace SST::Prototypes::CapLab;
    module.def("project_from_preview", [](const std::string &preview, std::optional<double> temperature)
    {
        Project project;
        const auto j = ImportDataFromJson(Json::parse(preview));
        if (j.bundle) { BundleChange change(project,j); }
        else { ImportChange change(project,j.measurement,temperature,CFTemplate{}); }
        return Serialize(project);
    });
    module.def("cv_linear_fit", [](const std::vector<double> &x, const std::vector<double> &y) {
        const auto f = sst::math::weightedLinearFit(x,y,{},false);
        if (f.status == sst::math::LinearFitStatus::InvalidInput || f.status == sst::math::LinearFitStatus::RankDeficient)
            throw std::runtime_error("Invalid/rank deficient CV fit (constant V).");
        return Json{{"slope",f.slope},{"intercept",f.intercept},{"covariance",f.covariance},
            {"dof",f.degreesOfFreedom},{"sum_squared_residuals",f.chiSquared}}.dump();
    });
    module.def("arrhenius_fit", [](const std::vector<double> &t, const std::vector<double> &rate, bool compat) {
        using namespace sst::physics;
        const auto model = compat ? ArrheniusTransform::ProPhoLogFrequency : ArrheniusTransform::EmissionOverTemperatureSquared;
        const auto f = fitArrhenius(t,rate,{},false,model);
        const auto &l = f.linearFit;
        if ((l.status != sst::math::LinearFitStatus::Success && l.status != sst::math::LinearFitStatus::InsufficientDegreesOfFreedom) ||
            !std::isfinite(f.activationEnergyEv) || !std::isfinite(f.prefactor) || f.prefactor <= 0)
            throw std::runtime_error("Arrhenius needs at least two distinct temperatures and finite positive rates.");
        Json x=Json::array(), y=Json::array();
        for (std::size_t i=0;i<t.size();++i) {
            const auto v=transformArrhenius(t[i],rate[i],model); x.push_back(v.inverseTemperature); y.push_back(v.logRate);
        }
        return Json{{"E_a_eV",f.activationEnergyEv},{"prefactor",f.prefactor},{"slope",l.slope},{"intercept",l.intercept},
            {"covariance",l.degreesOfFreedom ? Json(f.covariance) : Json(nullptr)},
            {"linear_covariance",l.degreesOfFreedom ? Json(l.covariance) : Json(nullptr)},
            {"dof",l.degreesOfFreedom},{"sum_squared_residuals",l.chiSquared},{"inverse_temperature_K",x},{"log_rate",y}}.dump();
    });
    module.def("walter_point", [](double omega, double t, double prefactor, double vb, double ef, double xd, double d, bool compat) {
        try {
            const auto p=sst::physics::walterPoint(omega,t,prefactor,vb,ef,xd,d,compat ? sst::physics::WalterModel::ProPhoCompat : sst::physics::WalterModel::LinearField1996);
            return Json{{"energy_eV",p.energy_eV},{"field_factor_V_m_C",p.factor},{"density_cm3_eV",p.density_cm3_eV},{"quality","valid"}}.dump();
        } catch (const std::domain_error &e) {
            const double energy=sst::physics::k_B_over_q*t*(std::log(prefactor)+(compat ? 0 : 2*std::log(t))-std::log(omega));
            return Json{{"energy_eV",energy},{"field_factor_V_m_C",nullptr},{"density_cm3_eV",nullptr},{"quality",e.what()}}.dump();
        }
    });
    module.def("walter_integral", [](const std::vector<double> &e, const std::vector<std::optional<double>> &n, double lo, double hi, bool compat) {
        std::vector<double> values; for (const auto &v : n) values.push_back(v.value_or(std::numeric_limits<double>::quiet_NaN()));
        const auto r=sst::physics::integrateWalter(e,values,lo,hi,compat);
        return Json{{"density_cm3",Nullable(r.density_cm3)},{"segments",r.segments},{"gaps",r.gaps},
            {"range_eV",{lo,hi}},{"semantics",compat ? "ProPho-minus-trapz" : "ascending-clipped-trapezoids"}}.dump();
    });
    using Array=nanobind::ndarray<nanobind::numpy,const double,nanobind::ndim<1>,nanobind::c_contig,nanobind::device::cpu>;
    module.def("walter_spectrum", [](Array omega, Array derivative, double t, double prefactor, double vb, double ef, double xd, bool compat) {
        auto result=sst::physics::walterSpectrum({omega.data(),omega.size()},{derivative.data(),derivative.size()},
            t,prefactor,vb,ef,xd,compat ? sst::physics::WalterModel::ProPhoCompat : sst::physics::WalterModel::LinearField1996);
        return WalterSpectrumPython(std::move(result));
    });
    module.def("walter_measurement", [](Array omega, Array derivative, double t, double prefactor, double vb, double ef, double xd, bool compat,
        std::array<double,2> energyRange, std::optional<std::array<double,2>> integrationRange) {
        auto result=sst::physics::walterMeasurement({omega.data(),omega.size()},{derivative.data(),derivative.size()},
            t,prefactor,vb,ef,xd,compat ? sst::physics::WalterModel::ProPhoCompat : sst::physics::WalterModel::LinearField1996,energyRange,integrationRange);
        auto out=WalterSpectrumPython(std::move(result.spectrum));
        out["selected_indices"]=nanobind::cast(std::move(result.selectedIndices));
        out["integral"]=WalterIntegralPython(result.integral,result.integrationRange_eV[0],result.integrationRange_eV[1],compat);
        return out;
    });
    module.def("walter_integral_values", [](Array energy, Array density, double lo, double hi, bool compat) {
        const auto r=sst::physics::integrateWalter({energy.data(),energy.size()},{density.data(),density.size()},lo,hi,compat);
        return WalterIntegralPython(r,lo,hi,compat);
    });
    module.def("compat_sigma", &sst::physics::proPhoCaptureCrossSection);
    module.def("area_inverse_square", &sst::physics::areaInverseCapacitanceSquared);
    module.def("capacitance_from_inverse_square", &sst::physics::capacitanceFromAreaInverseSquare);
    module.def("constants", [] { return Json{{"q_C",sst::physics::q},{"eps0_F_m",sst::physics::eps0},
        {"kappa_eV_K",sst::physics::k_B_over_q},{"k_B_J_K",sst::physics::k_B},{"source","CODATA 2022 / SI; SST-Physics constants.hpp"}}.dump(); });
    module.def("width", &sst::physics::depletionWidth);
    module.def("cv_density", &sst::physics::cvDensity);
    module.def("dlcp_density", &sst::physics::dlcpDensity);
    module.def("fermi_energy", &sst::physics::bulkFermiEnergy);
    module.def("measurement", [](const std::string &text, pl::Id id) { return MeasurementJson(AnalysisMeasurement(Parse(text),id)).dump(); });
    module.def("edit_defect", [](const std::string &text, const std::string &edit) {
        auto p=Parse(text); EditDefect(p,Json::parse(edit)); RefreshAnalyses(p); return Serialize(p);
    });
    module.def("refresh", [](const std::string &text) { auto p=Parse(text); RefreshAnalyses(p); return Serialize(p); });
    module.def("compat_material", [] {
        std::ifstream stream(MaterialDataPath("caplab-propho-compat.json"));
        if (!stream) throw std::runtime_error("Missing sourced material data file.");
        Json data; stream >> data;
        const auto &preset=data;
        sst::physics::positiveCapacitanceInput(preset.at("eps_r").at("value").get<double>());
        sst::physics::positiveCapacitanceInput(preset.at("N_ref_m3").at("value").get<double>());
        return preset.dump();
    });
    module.def("materials", [](double temperature) {
        Json out = Json::array();
        sst::physics::MaterialLibrary library;
        library.mergeProjectFile(MaterialDataPath());
        for (const auto &m : library.list()) {
            if (!m.eps_r) continue;
            out.push_back({{"name",m.name},{"eps_r",m.eps_r->value},{"eps_source",m.eps_r->source},
                {"Nc300_cm3",m.Nc300 ? Json(m.Nc300->value) : Json(nullptr)},
                {"Nv300_cm3",m.Nv300 ? Json(m.Nv300->value) : Json(nullptr)},
                {"Nc_m3",m.Nc300 ? Json(m.Nc(temperature)*1e6) : Json(nullptr)},
                {"Nv_m3",m.Nv300 ? Json(m.Nv(temperature)*1e6) : Json(nullptr)},
                {"Nc_source",m.Nc300 ? Json(m.Nc300->source) : Json(nullptr)},
                {"Nv_source",m.Nv300 ? Json(m.Nv300->source) : Json(nullptr)}});
        }
        return out.dump();
    }, nanobind::arg("temperature_K") = 300.);
    module.def("empty_project",[]{return Serialize(Project{});});
    module.def("import_history",[](const std::string& project){return ImportHistoryAsPython(Parse(project));});
    module.def("execute", [](const std::string &project, const std::string &request) {
        using namespace SST;
        // Same Core command/job/main-thread acceptance path as the panel.
        nanobind::gil_scoped_release release;
        Json response;
        try {
            const auto r=Json::parse(request); const std::string operation=r.at("operation");
            if (operation=="cancel") {
                const std::string id=r.at("operation_id");
                std::lock_guard lock(runningMutex);
                const auto it=runningOperations.find(id);
                if (it==runningOperations.end() || !it->second())
                    return Json{{"ok",false},{"error",{{"code","not_running"},{"message","No cancellable operation with this operation_id"}}}}.dump();
                return Json{{"ok",true},{"error",nullptr}}.dump();
            }
            if (!SST::Threading::IsMainThread()) throw std::runtime_error("CapLab operations require the Core main thread; cancel may run from another thread");
            const std::string operationId=r.value("operation_id",std::string{});
            if (operationId.size()>128) throw std::runtime_error("operation_id exceeds 128 characters");
            auto jobs=CreateRef<SST::JobSystem>(nullptr,1);
            auto bus=CreateRef<SST::EventBus>(); auto undo=CreateRef<SST::UndoStack>();
            auto commands=CreateRef<SST::CommandRegistry>();
            CapLabWorkflow state(jobs,bus,undo); state.Document().project=Parse(project);
            RegisterCommands(commands,bus,state);
            if (r.contains("workspace")) state.RestoreWorkspace(r.at("workspace"));
            if (operation!="select" && r.contains("selection")) state.Select(r.at("selection"));
            const auto analysisCount=state.Document().project.analyses.size();
            auto subscription=bus->Subscribe<DocumentRequested>([&](const auto &event) {state.Start(event.operation,event.target,event.sources,event.recursive);});
            if (operation=="plot_edit") {
                const auto layer=r.at("layer_id").get<pl::Id>();
                const auto edit=SST::PlotEditingPython::Decode(r.at("edit"),*state.Document().project.engine,layer);
                const auto result=ExecuteCapLabPlotEdit(state,layer,edit);
                if (!result) return Json{{"ok",false},{"error",{{"code",result.Error().code},{"message",result.Error().technicalDetails}}}}.dump();
            } else if (operation=="tree" || operation=="select") {
                CommandContext context; context.Set("edit",operation=="tree" ? r.at("edit") : r.at("selection"));
                const auto result=commands->Execute(CommandID{operation=="tree" ? "caplab.tree" : "caplab.select"},std::move(context));
                if (!result) return Json{{"ok",false},{"project",ProjectJson(state.Document().project)},
                    {"error",{{"code",result.Error().code},{"message",result.Error().technicalDetails}}}}.dump();
            } else if (operation=="new" || operation=="activate" || operation=="close" || operation=="close_decision" || operation=="workspace") {
                CommandContext context; context.Set("request",r);
                const auto result=commands->Execute(CommandID{"caplab.workspace"},std::move(context));
                if (!result) return Json{{"ok",false},{"workspace",state.WorkspaceJson()},{"project",ProjectJson(state.Document().project)},
                    {"error",{{"code",result.Error().code},{"message",result.Error().technicalDetails}}}}.dump();
                if (state.activeJob) { jobs->Shutdown(); state.OnUpdate(0); }
                if (state.failure) return Json{{"ok",false},{"workspace",state.WorkspaceJson()},{"project",ProjectJson(state.Document().project)},
                    {"error",{{"code",state.failure->code},{"message",state.status}}}}.dump();
            } else if (operation=="plot") {
                if (r.contains("view")) state.plotView=pl::viewStateFromJson(r.at("view").dump());
                state.analysisOptions=r;
                if (r.value("cancel",false)) (void)jobs->PauseAllJobs();
                const auto result=commands->Execute(CommandID{"caplab.plot"});
                if (!result) throw std::runtime_error(result.Error().technicalDetails);
                bus->ProcessQueue(); const auto id=state.activeJob;
                if (r.value("cancel",false)) {(void)commands->Execute(CommandID{"caplab.cancel"}); (void)jobs->ResumeAllJobs();}
                {RunningOperation running(operationId,[&] {return bool(commands->Execute(CommandID{"caplab.cancel"}));}); jobs->Shutdown();}
                state.OnUpdate(0);
                const auto job=jobs->GetJob(id);
                if (!job || job->status!=JobStatus::Completed || state.failure)
                    return Json{{"ok",false},{"project",Json::parse(project)},{"error",SST::PythonBoundary::LegacyJobError(job,"plot_failed",state.status)}}.dump();
                response["graph_id"]=state.Document().project.graph;

            } else if (operation=="profile") {
                if (r.contains("options")) state.importOptions=ImportOptionsFromJson(r.at("options"));
                if (r.contains("decimal")) {
                    const auto decimal=r.at("decimal").get<std::string>();
                    if (decimal!="." && decimal!=",") throw std::runtime_error("decimal must be . or ,");
                    state.decimal=decimal[0];
                }
                CommandContext context; context.Set("request",r);
                const auto result=commands->Execute(CommandID{"caplab.profile"},std::move(context));
                if (!result) throw std::runtime_error(result.Error().technicalDetails);
                response["options"]=ImportOptionsJson(state.importOptions);
                response["decimal"]=std::string(1,state.decimal);
            } else if (operation=="reimport" || operation=="relink" || operation=="accept_source") {
                state.sourceMetadataConfirmed=r.value("confirm_metadata_conflicts",false);
                if (operation=="accept_source") {
                    const auto &draft=r.at("draft");
                    if (ProjectJson(state.Document().project)!=draft.at("base_project")) throw std::runtime_error("Stale source diff");
                    state.sourceDraft=ProjectFromJson(draft.at("project")); state.sourceDiff=SourceDiffFromJson(draft.at("diff"));
                    if(draft.at("diff").contains("import_preview"))state.sourceImported=ImportDataFromJson(draft.at("diff").at("import_preview"));
                    state.sourceReplaceLocal=r.value("replace_local",false);state.sourceAcceptGrid=r.value("accept_grid",false);
                    state.sourceRelink=draft.at("provenance_only"); state.sourceRevision=state.Document().revision;
                    if(!state.sourceRelink) {
                        auto checked=state.EditSnapshot();
                        state.sourceDiff=ReplaceMeasurement(checked,state.sourceDiff.measurementId,state.sourceImported.value());
                        state.sourceDraft=std::move(checked);
                    }
                    const auto result=commands->Execute(CommandID{"caplab.accept_source"});
                    if (!result) return Json{{"ok",false},{"project",Json::parse(project)},{"error",{{"code",result.Error().code},{"message",result.Error().technicalDetails}}}}.dump();
                } else {
                    state.sourceMeasurement=r.at("measurement_id").get<pl::Id>();
                    if (operation=="reimport" && !r.contains("path") && SourceMetadata(state.Document().project,state.sourceMeasurement).at("source").get<std::string>().empty())
                        throw std::runtime_error("Re-import requires a source path.");
                    if (r.value("cancel",false)) (void)jobs->PauseAllJobs();
                    CommandContext context;
                    if (r.contains("path")) {
                        const auto path=r.at("path").get<std::string>();
                        if (path.empty()) throw std::runtime_error("Source path must not be empty");
                        context.Set("path",Path::FromResolved(std::filesystem::u8path(path)));
                    }
                    if (operation=="relink" && !r.contains("path")) throw std::runtime_error("Relink requires path");
                    const auto result=commands->Execute(CommandID{operation=="relink" ? "caplab.relink" : "caplab.reimport"},std::move(context));
                    if (!result) throw std::runtime_error(result.Error().technicalDetails);
                    bus->ProcessQueue();
                    const auto id=state.activeJob;
                    if (!id) throw std::runtime_error(state.status);
                    if (r.value("cancel",false)) {(void)commands->Execute(CommandID{"caplab.cancel"}); (void)jobs->ResumeAllJobs();}
                    {RunningOperation running(operationId,[&] {return bool(commands->Execute(CommandID{"caplab.cancel"}));}); jobs->Shutdown();}
                    state.OnUpdate(0);
                    if (!state.sourceDraft) return Json{{"ok",false},{"project",Json::parse(project)},
                        {"error",SST::PythonBoundary::LegacyJobError(jobs->GetJob(id),"caplab.source",state.status)}}.dump();
                    response["source_draft"]={{"base_project",ProjectJson(state.Document().project)},{"project",ProjectJson(*state.sourceDraft)},
                        {"diff",SourceDiffJson(state.sourceDiff,state.Document().project,*state.sourceDraft)},{"provenance_only",state.sourceRelink}};
                    if(state.sourceImported)response["source_draft"]["diff"]["import_preview"]=ImportDataJson(*state.sourceImported);
                }
            } else if (operation=="export" || operation=="save" || operation=="save_as" || operation=="open" || operation=="import" || operation=="preview") {
                const auto path=r.contains("path") ? Path::FromResolved(std::filesystem::u8path(r.at("path").get<std::string>())) : Path{};
                std::vector<Path> sources;
                if (r.contains("paths")) {
                    if (!r.at("paths").is_array()) throw std::runtime_error("paths must be an array of strings");
                    for (const auto &p : r.at("paths")) {
                        const auto value=p.get<std::string>();
                        if (value.empty()) throw std::runtime_error("Source paths must not be empty");
                        sources.push_back(Path::FromResolved(std::filesystem::u8path(value)));
                    }
                }
                if (operation!="import" && operation!="preview" && path.Empty()) throw std::runtime_error("Provide path");
                if (path.Empty() && sources.empty()) throw std::runtime_error("Provide path or paths");
                if(r.contains("measurement_profile"))state.measurementProfile=pl::edges::importRecipeFromJson(r.at("measurement_profile"));
                state.validateImport=operation=="import" || !r.value("sample_only",false) || r.value("validate",false);
                if ((operation=="import" || operation=="preview") && r.contains("options")) state.importOptions=ImportOptionsFromJson(r.at("options"));
                if (r.contains("format_profile")) {
                    const auto &profile=state.Document().project.importProfiles.at(r.at("format_profile").get<std::string>());
                    state.importOptions=profile.options; state.decimal=profile.parser.decimal;
                }
                if (r.contains("graph_id")) state.Document().project.graph=r.at("graph_id").get<pl::Id>();
                Validate(state.Document().project);
                const auto extension=path.Native().extension();
                if (operation=="export" && (extension==".png" || extension==".svg" || extension==".pdf")) {
                    state.exportDpi=r.value("dpi",300.0);
                    auto view = [&](const Json& request, pl::Id graph) {
                        if (!request.contains("ranges") && !request.contains("view")) {
                            auto saved=state.GraphView(graph);
                            if (!saved.viewport) throw std::runtime_error("Provide resolved ranges or render and save this graph before export.");
                            return saved;
                        }
                        const auto b=(request.contains("ranges") ? request.at("ranges") : request.at("view").at("ranges")).get<std::vector<double>>();
                        if (b.size()!=4) throw std::runtime_error("Plot export requires four resolved preview ranges");
                        auto out=request.contains("view") ? pl::viewStateFromJson(request.at("view").dump()) : sst::ui::plot::PlotViewState{};
                        out.viewport=sst::ui::plot::Bounds{b[0],b[1],b[2],b[3]};
                        for (const auto& v : request.value("visibility",Json::array())) {
                            const auto id=v.at("plot_id").get<pl::Id>();
                            const auto layer=state.Document().project.engine->object(id).parent;
                            if (state.Document().project.engine->object(layer).parent!=graph) throw std::runtime_error("Visibility plot_id belongs to another graph");
                            out.visibility[state.Document().project.engine->series(id).id]=v.at("visible").get<bool>();
                        }
                        auto ticks=[&](const char* key, auto& values) {
                            for (const auto& t : request.value(key,Json::array())) values.push_back({t.at("value"),t.value("label",""),t.value("major",true)});
                        };
                        ticks("x_ticks",out.xTicks); ticks("y_ticks",out.yTicks);
                        return out;
                    };
                    if (r.contains("graphs")) {
                        if (!r.at("graphs").is_array() || r.at("graphs").empty()) throw std::runtime_error("Select graphs for batch export");
                        for (const auto& graph : r.at("graphs")) {
                            const auto id=graph.at("graph_id").get<pl::Id>();
                            state.exportGraphs.push_back(id); state.graphViews[id]=view(graph,id);
                        }
                    } else state.view=view(r,state.Document().project.graph);
                }
                if (r.contains("decimal")) {
                    const auto decimal=r.at("decimal").get<std::string>();
                    if (decimal!="." && decimal!=",") throw std::runtime_error("decimal must be . or ,");
                    state.decimal=decimal[0];
                }
                if (r.value("cancel",false)) (void)jobs->PauseAllJobs();
                if(operation=="export")PlotRaster::Start();
                const auto result=commands->Execute(CommandID{operation=="export" ? "caplab.export" : operation=="save_as" ? "caplab.save_as" : operation=="save" ? "caplab.save" : operation=="preview" || operation=="import" ? "caplab.preview" : "caplab.open"},[&] {
                    CommandContext c; c.Set("path",path); c.Set("paths",sources); c.Set("recursive",r.value("recursive",false)); return c;
                }());
                if (!result) throw std::runtime_error(result.Error().technicalDetails);
                bus->ProcessQueue(); const auto id=state.activeJob;
                if (r.value("cancel",false)) {
                    (void)commands->Execute(CommandID{"caplab.cancel"}); (void)jobs->ResumeAllJobs();
                }
                {
                    RunningOperation running(operationId,[&] { return bool(commands->Execute(CommandID{"caplab.cancel"})); });
                    if(operation=="export")while(true) {
                        const auto job=jobs->GetJob(id);if(!job || (job->status!=JobStatus::Queued && job->status!=JobStatus::Running))break;
                        PlotRaster::Pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    }
                    jobs->Shutdown();
                }
                state.OnUpdate(0);
                const auto job=jobs->GetJob(id);
                if ((!job && state.failure) || (job && job->status!=JobStatus::Completed))
                    return Json{{"ok",false},{"workspace",state.WorkspaceJson()},{"project",Json::parse(project)},{"error",SST::PythonBoundary::LegacyJobError(job,operation+"_failed",state.status)}}.dump();
                state.importTargetSample=r.value("target_sample_id",pl::Id{0});
                response["target_sample_name"]=r.value("target_sample_name",std::string{});
                response["groups"]=ImportGroupsJson(state.ImportGroups(true));
                response["sources"]=Json::array();
                for (const auto &item : state.sourcePreviews) {
                    Json error=nullptr;
                    if (item.error) error={{"code",item.error->code},{"message",item.error->technicalDetails}};
                    response["sources"].push_back({{"source_id",item.source.path.Utf8()},{"path",item.source.path.Utf8()},
                        {"root",item.source.root.Utf8()},{"fully_validated",item.value && item.value->fullyValidated},{"preview",item.value ? ImportDataJson(*item.value) : Json(nullptr)},{"error",error}});
                }
                if (operation=="import" && !state.sourcePreviews.empty()) {
                    state.metadataConfirmed=r.value("confirm_metadata_conflicts",false);
                    state.importTargetSample=r.value("target_sample_id",pl::Id{0});
                    if (r.contains("source_ids")) {
                        if (!r.at("source_ids").is_array()) throw std::runtime_error("source_ids must be an array of strings");
                        state.selectedSources.clear(); std::set<std::string> seen;
                        for (const auto &id : r.at("source_ids")) {
                            const auto key=id.get<std::string>(); bool found=false;
                            if (!seen.insert(key).second) throw std::runtime_error("Duplicate source_id");
                            for (int i=0;i<static_cast<int>(state.sourcePreviews.size());++i)
                                if (state.sourcePreviews[i].source.path.Utf8()==key) { state.selectedSources.push_back(i); found=true; break; }
                            if (!found) throw std::runtime_error("Unknown source_id");
                        }
                    } else for (const auto &item : state.sourcePreviews) if (item.error) {
                        response.update(Json{{"ok",false},{"project",Json::parse(project)},
                            {"error",{{"code","import_failed"},{"message",item.error->technicalDetails}}}});
                        return response.dump();
                    }
                    // A filename is a suggestion; headless callers confirm metadata through options.
                    for (int i=0;i<static_cast<int>(state.sourcePreviews.size());++i) {
                        const auto &value=state.sourcePreviews[i].value;
                        if (value && !value->bundle) state.sourceTemperatures[i]=Optional(value->measurement.metadata.at("temperature_K"));
                    }
                    if (state.preview && !state.preview->bundle) state.temperature=Optional(state.preview->measurement.metadata.at("temperature_K"));
                    if(r.contains("temperature_override_K")) {
                        state.temperature=Optional(r.at("temperature_override_K"));
                        for(auto& temperature:state.sourceTemperatures)temperature=state.temperature;
                    }
                    CommandContext context;
                    if (r.contains("target_sample_name")) context.Set("target_sample_name",r.at("target_sample_name").get<std::string>());
                    const auto imported=commands->Execute(CommandID{"caplab.import"},std::move(context));
                    if (!imported) {
                        response.update(Json{{"ok",false},{"project",Json::parse(project)},{"error",{{"code","caplab.import"},{"message",state.status}}}});
                        return response.dump();
                    }
                }
                response["export"]=state.graphExport.graphs.empty() ? state.exportResult : GraphExportJson(state.graphExport);
            } else if (operation=="edit_defect" || operation=="area" || operation=="delete_measurement") {
                CommandContext context;
                std::string command="caplab.defect";
                if (operation=="area") { command="caplab.area"; context.Set("sample_id",r.at("sample_id").get<pl::Id>()); context.Set("area_m2",r.at("area_m2").get<double>()); }
                else {command=operation=="delete_measurement" ? "caplab.measurement" : "caplab.defect"; context.Set("edit",operation=="delete_measurement" ? Json{{"measurement_id",r.at("measurement_id")}} : r.at("edit"));}
                const auto result=commands->Execute(CommandID{command},std::move(context));
                if (!result) throw std::runtime_error(result.Error().technicalDetails);
            } else if (operation=="edit_circuit") {
                SST::CommandContext context; context.Set("edit",r.at("edit"));
                const auto result=commands->Execute(SST::CommandID{"caplab.circuit"},std::move(context));
                if (!result) throw std::runtime_error(result.Error().technicalDetails);
            } else if (operation=="accept_fit" || operation=="accept_preview") {
                const auto &draft=r.at("draft");
                if (ProjectJson(state.Document().project)!=draft.at("base_project")) throw std::runtime_error("Stale fit draft");
                state.analysisDraft=ProjectFromJson(draft.at("project"));
                state.analysisRevision=state.Document().revision;
                const auto result=commands->Execute(SST::CommandID{"caplab.accept_analysis"});
                if (!result) throw std::runtime_error(result.Error().technicalDetails);
            } else if (operation=="simulate" || operation=="fit" || operation=="walter" || operation=="integrate_saved_walter" || operation=="analyze") {
                if (r.value("cancel",false) && !jobs->PauseAllJobs()) throw std::runtime_error("Cannot pause job queue");
                state.analysisOptions=r.at("settings"); state.analysisOptions["type"]=operation=="analyze" ? r.at("settings").at("type").get<std::string>() : operation=="walter" ? "Walter" : operation=="integrate_saved_walter" ? "WalterSaved" : "Circuit";
                state.analysisOptions["fit"]=operation=="fit";
                const auto result=commands->Execute(SST::CommandID{"caplab.analyze"});
                if (!result) throw std::runtime_error(result.Error().technicalDetails);
                bus->ProcessQueue();
                if (r.value("cancel",false)) {
                    (void)commands->Execute(SST::CommandID{"caplab.cancel"});
                    (void)jobs->ResumeAllJobs();
                }
                if (!state.activeJob) throw std::runtime_error(state.status);
                const auto id=state.activeJob;
                {
                    RunningOperation running(operationId,[&] {
                        return bool(commands->Execute(SST::CommandID{"caplab.cancel"}));
                    });
                    jobs->Shutdown();
                }
                state.OnUpdate(0);
                const auto job=jobs->GetJob(id);
                if (!job || job->status!=SST::JobStatus::Completed || (!state.analysisDraft && state.Document().project.analyses.size()!=analysisCount+1))
                    return Json{{"ok",false},{"project",Json::parse(project)},
                        {"error",SST::PythonBoundary::LegacyJobError(job,operation=="analyze" ? "analysis_failed" : operation=="fit" ? "fit_failed" : (operation=="walter" || operation=="integrate_saved_walter") ? "walter_failed" : "simulation_failed",state.status)}}.dump();
            } else throw std::runtime_error("Unknown CapLab operation");
            response["draft"]=state.analysisDraft ? Json{{"base_project",Json::parse(project)},
                {"project",ProjectJson(*state.analysisDraft)}} : Json(nullptr);
            response["workspace"]=state.WorkspaceJson();
            response["selection"]=state.SelectionJson();
            response.update(Json{{"ok",true},{"project",ProjectJson(state.Document().project)},{"error",nullptr}});
        } catch (const std::exception &e) {
            response={{"ok",false},{"error",{{"code","invalid_request"},{"message",e.what()}}}};
        }
        return response.dump();
    });
    module.def("roundtrip", [](const std::string &text) { return Serialize(Parse(text)); });
}
#endif
namespace SST::Prototypes::CapLab
{
    void ExportGraphs(const GraphExportResult &result, double dpi, JobContext &context)
    {
        std::vector<PlotExportRequest> exports;
        for (const auto &graph:result.graphs) {
            PlotExportRequest request{{},graph.path.Native(),graph.path.extension().Utf8().substr(1),dpi};
            request.snapshot=graph.snapshot;request.options.format=request.format;request.options.dpi=dpi;
            request.options.widthMm=graph.snapshot->widthMm;request.options.heightMm=graph.snapshot->heightMm;
            exports.push_back(std::move(request));
        }
        ExportPlotsJson(context,exports);
    }
    Json GraphExportJson(const GraphExportResult &result)
    {
        if (!result.batch) return Json::parse(pl::SnapshotJson(*result.graphs.at(0).snapshot));
        Json response{{"graphs",Json::array()}};
        for (const auto &graph:result.graphs) response["graphs"].push_back({{"graph_id",graph.snapshot->graph},
            {"path",graph.path.Utf8()},{"snapshot",Json::parse(pl::SnapshotJson(*graph.snapshot))}});
        return response;
    }
    void RegisterPrototypePythonModule()
    {
#if DS_PYTHON_CAPI_AVAILABLE
        static bool registered = false;
        if (registered) return;
        if (Py_IsInitialized() || PyImport_AppendInittab("sst_caplab", PyInit_sst_caplab) != 0)
            throw std::runtime_error("Register sst_caplab before starting Python.");
        registered = true;
#endif
    }
    Json ExportData(const Project &project, const Path &path, JobContext &context)
    {
#if DS_PYTHON_CAPI_AVAILABLE
        if (!PythonInterpreter::IsRuntimeInitialized()) throw std::runtime_error("Embedded Python unavailable for export.");
        nanobind::gil_scoped_acquire gil;
        namespace nb=nanobind;
        try {
            nb::module_::import_("sst_caplab");
            auto paths=nb::module_::import_("sys").attr("path");
            if(!nb::cast<bool>(paths.attr("__contains__")(SST_IMPORT_PYTHON_ROOT)))paths.attr("append")(SST_IMPORT_PYTHON_ROOT);
            const auto executable=Platform::CurrentExecutablePath();
            if (!executable) throw std::runtime_error("Cannot locate embedded Python package.");
            const auto local=executable.Value().parent_path().Join("python");
            const std::string root=FileSystem::Exists(local.Join("caplab").Native()) ? local.Utf8() : SST_PROTOTYPE_PYTHON_ROOT;
            if (!nb::cast<bool>(paths.attr("__contains__")(root))) paths.attr("insert")(0,root);
            Json data=ProjectJson(project,false); data["measurement_data"]=Json::array();
            for (const auto &m : project.measurements) data["measurement_data"].push_back(MeasurementJson(AnalysisMeasurement(project,m.at("id").get<pl::Id>())));
            for (const auto &m : project.sweeps) {
                auto measurement=MeasurementJson(AnalysisMeasurement(project,m.id));
                measurement["provenance"]=SourceParameters(project,m.id);
                for (const auto cid : project.engine->children(m.id)) if (cid!=m.frequency && cid!=m.capacitance && cid!=m.resistance) {
                    const auto &object=project.engine->object(cid);
                    if (const auto *column=std::get_if<pl::Column>(&object.data)) {
                        measurement["names"].push_back(object.name); measurement["units"].push_back(column->units);
                        measurement["columns"].push_back(std::get<std::vector<double>>(column->values));
                    }
                }
                data["measurement_data"].push_back(std::move(measurement));
            }
            std::function<bool()> cancel=[&] {return context.IsCancellationRequested();};
            if (!nb::cast<bool>(paths.attr("__contains__")(SST_PLOT_EXPORT_PYTHON_ROOT))) paths.attr("append")(SST_PLOT_EXPORT_PYTHON_ROOT);
            const auto result=nb::module_::import_("caplab.exporter").attr("export_json")(data.dump(),path.Utf8(),cancel);
            return Json::parse(nb::cast<std::string>(result));
        } catch (const nb::python_error &e) {context.ThrowIfCancellationRequested(); throw std::runtime_error(e.what());}
#else
        (void)project; (void)path; (void)context;
        throw std::runtime_error("Embedded Python unavailable for export.");
#endif
    }
    AnalysisResult ReadAnalysis(const AnalysisMeasurementData &measurement, const Json &options, const AnalysisMeasurementData &xd,
        const std::vector<AnalysisMeasurementData> &measurements, const std::vector<AnalysisMeasurementData> &pointInputs,
        const std::map<pl::Id,std::vector<AnalysisMeasurementData>> &snapshots, JobContext &context)
    {
#if DS_PYTHON_CAPI_AVAILABLE
        if (!PythonInterpreter::IsRuntimeInitialized()) throw std::runtime_error("Embedded Python unavailable.");
        // Headless callers may hold Core's outer scope mutex while releasing the GIL.
        nanobind::gil_scoped_acquire gil;
        namespace nb = nanobind;
        try {
            nb::module_::import_("sst_caplab");
            auto paths = nb::module_::import_("sys").attr("path");
            if(!nb::cast<bool>(paths.attr("__contains__")(SST_IMPORT_PYTHON_ROOT)))paths.attr("append")(SST_IMPORT_PYTHON_ROOT);
            const auto executable = Platform::CurrentExecutablePath();
            if (!executable) throw std::runtime_error("Cannot locate Python runtime.");
            const auto local = executable.Value().parent_path().Join("python");
            const std::string root = FileSystem::Exists(local.Join("caplab").Native()) ? local.Utf8() : SST_PROTOTYPE_PYTHON_ROOT;
            if (!nb::cast<bool>(paths.attr("__contains__")(root))) paths.attr("insert")(0,root);
            std::vector<std::pair<nb::object,AnalysisMeasurementData>> inputs;
            auto pythonMeasurement=[&](const AnalysisMeasurementData &m)->nb::object {
                if(m.empty())return nb::none();
                auto value=nb::cast<nb::dict>(PythonValue(m.metadata));nb::list columns;
                if(m.sampleMetadata)value["sample_metadata"]=PythonValue(SampleMetadataJson(*m.sampleMetadata));
                if(m.parserOptions)value["parser_options"]=PythonValue(ImportOptionsJson(*m.parserOptions));
                for(const auto &c:m.columns)columns.append(nb::cast(*c));
                value["columns"]=columns;if(m.rowIds)value["row_ids"]=nb::cast(*m.rowIds);
                inputs.emplace_back(value,m);return value;
            };
            const auto input=pythonMeasurement(measurement),width=pythonMeasurement(xd);
            auto settings=nb::cast<nb::dict>(PythonValue(options));
            if(!measurements.empty()) {nb::list list;for(const auto &m:measurements)list.append(pythonMeasurement(m));settings["measurements"]=list;}
            if(options.at("type")=="Arrhenius") {nb::list list;for(const auto &m:pointInputs)list.append(pythonMeasurement(m));settings["point_inputs"]=list;}
            if(options.contains("source_analyses")) {
                auto sources=nb::borrow<nb::list>(settings["source_analyses"]);
                for(std::size_t i=0;i<options.at("source_analyses").size();++i) {
                    const auto id=options.at("source_analyses")[i].at("id").get<pl::Id>();
                    nb::list list;for(const auto &m:snapshots.at(id))list.append(pythonMeasurement(m));
                    nb::borrow<nb::dict>(sources[i])["inputs"]=list;
                }
            }
            const std::function<bool()> cancel = [&] { return context.IsCancellationRequested(); };
            const std::function<void(double)> progress = [&](double v) { context.SetProgress(float(v),1); };
            const auto value=nb::cast<nb::dict>(nb::module_::import_("caplab.analysis").attr("analyze")(input,settings,width,cancel,progress));
            AnalysisResult result;
            result.record=Json::object();
            for(const auto &[key,v]:value) {
                const auto name=nb::cast<std::string>(key);
                if(name=="settings") {
                    auto saved=options;
                    if(!measurements.empty()) {saved["measurements"]=Json::array();for(const auto &m:measurements)saved["measurements"].push_back(m.metadata);}
                    if(options.at("type")=="Arrhenius") {saved["point_inputs"]=Json::array();for(const auto &m:pointInputs)saved["point_inputs"].push_back(m.metadata);}
                    result.record[name]=std::move(saved);
                } else if(name=="source_analyses")result.record[name]=options.at(name);
                else if(name!="inputs" && name!="plots")result.record[name]=AnalysisValue(v);
            }
            for(auto item:nb::borrow<nb::iterable>(value["inputs"])) {
                auto found=std::find_if(inputs.begin(),inputs.end(),[&](const auto &known){return known.first.is(item);});
                if(found==inputs.end())throw std::runtime_error("Analysis returned an unknown input snapshot");
                result.inputs.push_back(found->second);
            }
            auto values=[](nb::handle list) {std::vector<double> out;for(auto v:nb::borrow<nb::iterable>(list))out.push_back(v.is_none()?std::numeric_limits<double>::quiet_NaN():nb::cast<double>(v));return out;};
            for(auto item:nb::borrow<nb::iterable>(value["plots"])) {
                const auto plot=nb::borrow<nb::dict>(item);AnalysisPlotData p;
                p.name=nb::cast<std::string>(plot["name"]);p.xLabel=nb::cast<std::string>(plot["x_label"]);p.yLabel=nb::cast<std::string>(plot["y_label"]);
                if(plot.contains("log_x"))p.logX=nb::cast<bool>(plot["log_x"]);if(plot.contains("log_y"))p.logY=nb::cast<bool>(plot["log_y"]);
                if(plot.contains("equal_aspect"))p.equalAspect=nb::cast<bool>(plot["equal_aspect"]);
                for(auto item:nb::borrow<nb::iterable>(plot["curves"])) {
                    const auto curve=nb::borrow<nb::dict>(item);AnalysisCurveData c;
                    c.name=nb::cast<std::string>(curve["name"]);c.x=values(curve["x"]);c.y=values(curve["y"]);
                    if(curve.contains("fit"))c.fit=nb::cast<bool>(curve["fit"]);if(curve.contains("candidates"))c.candidates=nb::cast<bool>(curve["candidates"]);
                    if(curve.contains("temperature_K") && !curve["temperature_K"].is_none()) {
                        c.temperature_K=nb::cast<double>(curve["temperature_K"]);
                        if(nb::isinstance<nb::int_>(curve["temperature_K"]))c.integerTemperature=nb::cast<std::uint64_t>(curve["temperature_K"]);
                    }
                    p.curves.push_back(std::move(c));
                }
                result.plots.push_back(std::move(p));
            }
            return result;
        } catch (const nb::python_error &e) { context.ThrowIfCancellationRequested(); throw std::runtime_error(e.what()); }
#else
        (void)measurement; (void)options; (void)xd; (void)measurements; (void)pointInputs; (void)snapshots; (void)context;
        throw std::runtime_error("Embedded Python unavailable.");
#endif
    }
    ImportData ReadLabAS(const std::string &text, const Path &source, char decimal, JobContext &context, const MeasurementImportOptions &options, bool provenanceOnly)
    {
#if DS_PYTHON_CAPI_AVAILABLE
        if (!PythonInterpreter::IsRuntimeInitialized()) throw std::runtime_error("Embedded Python is unavailable; rebuild with embedding.");
        nanobind::gil_scoped_acquire gil;
        namespace nb = nanobind;
        try
        {
            nb::module_::import_("sst_caplab");
            auto paths = nb::module_::import_("sys").attr("path");
            if(!nb::cast<bool>(paths.attr("__contains__")(SST_IMPORT_PYTHON_ROOT)))paths.attr("append")(SST_IMPORT_PYTHON_ROOT);
            const auto executable = Platform::CurrentExecutablePath();
            if (!executable) throw std::runtime_error(executable.Error().technicalDetails);
            const auto root = executable.Value().parent_path().Join("python");
            const std::string pythonRoot = FileSystem::Exists(root.Join("caplab").Native()) ? root.Utf8() : SST_PROTOTYPE_PYTHON_ROOT;
            if (!nb::cast<bool>(paths.attr("__contains__")(pythonRoot))) paths.attr("insert")(0,pythonRoot);
            if (!nb::cast<bool>(paths.attr("__contains__")(SST_PLOT_EXPORT_PYTHON_ROOT))) paths.attr("append")(SST_PLOT_EXPORT_PYTHON_ROOT);
            const std::function<bool()> cancel = [&] { return context.IsCancellationRequested(); };
            const std::function<void(double)> progress = [&](double v) { context.SetProgress(float(v),1); };
            // nanobind must be initialized before converting std::function callbacks.
            const auto parser=nb::module_::import_("caplab");
            std::vector<pl::ImportFileFingerprint> files;
            const std::function<void(const std::string&,const std::string&)> observe=[&](const std::string& path,const std::string& bytes){
                context.ThrowIfCancellationRequested();files.push_back({path,pl::importFingerprint(bytes)});
            };
            nb::dict result=nb::cast<nb::dict>(parser.attr("preview_data")(text,source.Utf8(),std::string(1,decimal),cancel,progress,PythonValue(ImportOptionsJson(options)),provenanceOnly,observe));
            auto measurement=[](nb::handle value) {
                auto dict=nb::dict(nb::borrow<nb::dict>(value)); ImportedMeasurement m;
                auto columns=[](nb::handle input) {
                    if(!nb::isinstance<nb::list>(input) && !nb::isinstance<nb::tuple>(input))throw std::invalid_argument("Source columns must be an array.");
                    std::vector<std::shared_ptr<const std::vector<double>>> result;
                    for(auto column:nb::borrow<nb::iterable>(input)) {
                        if(!nb::isinstance<nb::list>(column) && !nb::isinstance<nb::tuple>(column))throw std::invalid_argument("Source column must be an array.");
                        std::vector<double> numbers;
                        for(auto value:nb::borrow<nb::iterable>(column)) {
                            if(value.is_none()){numbers.push_back(std::numeric_limits<double>::quiet_NaN());continue;}
                            if(nb::isinstance<nb::bool_>(value) || (!nb::isinstance<nb::int_>(value) && !nb::isinstance<nb::float_>(value)))throw std::invalid_argument("Source column must be numeric.");
                            const auto number=nb::cast<double>(value);
                            if(!std::isfinite(number))throw std::invalid_argument("Nonfinite import output.");
                            numbers.push_back(number);
                        }
                        result.push_back(std::make_shared<const std::vector<double>>(std::move(numbers)));
                    }
                    return result;
                };
                m.columns=columns(dict["columns"]);
                dict.attr("pop")("columns");
                if(dict.contains("source_columns") || dict.contains("source_column_rows")) {
                    SourceColumnData data;
                    if(dict.contains("source_columns")){data.columns=columns(dict["source_columns"]);dict.attr("pop")("source_columns");}
                    if(dict.contains("source_column_rows")) {
                        const auto rows=nb::borrow<nb::object>(dict["source_column_rows"]);
                        if(!nb::isinstance<nb::list>(rows) && !nb::isinstance<nb::tuple>(rows))throw std::invalid_argument("Source row indices must be an array.");
                        data.rows.emplace();
                        for(auto row:nb::borrow<nb::iterable>(rows)) {
                            if(!nb::isinstance<nb::int_>(row) || nb::isinstance<nb::bool_>(row) || nb::cast<bool>(row.attr("__lt__")(0)))throw std::invalid_argument("Invalid source row index.");
                            data.rows->push_back(nb::cast<std::size_t>(row));
                        }
                        dict.attr("pop")("source_column_rows");
                    }
                    m.sourceColumns=std::make_shared<const SourceColumnData>(std::move(data));
                }
            if(dict.contains("parser_options")){m.parserOptions=ImportOptionsFromJson(AnalysisValue(dict["parser_options"]));dict.attr("pop")("parser_options");}
            m.metadata=AnalysisValue(dict);return m;
            };
            ImportData imported;imported.bundle=result.contains("samples");
            if(imported.bundle) {
                for(auto value:nb::borrow<nb::iterable>(result["samples"])) {
                    auto sample=nb::dict(nb::borrow<nb::dict>(value));std::vector<ImportedMeasurement> measurements;
                    for(auto m:nb::borrow<nb::iterable>(sample["measurements"]))measurements.push_back(measurement(m));
                    sample.attr("pop")("measurements");auto item=ImportSampleFromJson(AnalysisValue(sample));
                    item.measurements=std::move(measurements);imported.samples.push_back(std::move(item));
                }
                result.attr("pop")("samples");imported.metadata=AnalysisValue(result);
            } else if(provenanceOnly) imported.metadata=AnalysisValue(result);
            else imported.measurement=measurement(result);
            imported.constituentFiles=std::move(files);
            return imported;
        }
        catch (const nb::python_error &e)
        {
            context.ThrowIfCancellationRequested();
            throw std::runtime_error(e.what());
        }
#else
        (void)text; (void)source; (void)decimal; (void)context; (void)options; (void)provenanceOnly;
        throw std::runtime_error("Embedded Python is unavailable; rebuild with embedding.");
#endif
    }
}
