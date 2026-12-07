#include "IO/PrototypePythonBindings.hpp"
#include "Core/Commands/SystemCommands.hpp"
#include "Core/ScientificRuntime/Python/PythonApi.hpp"
#include "IO/Workflow.hpp"
#include <algorithm>
#include <thread>
#if DS_PYTHON_CAPI_AVAILABLE
#include <nanobind/nanobind.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>
namespace nb = nanobind;
namespace {
	using namespace SST::Prototypes::SunsVocLab;
	SST::Path inputPath(const std::string &text)
	{
		if (text.find('\0') != std::string::npos)
			throw AnalysisError(ErrorCode::InvalidInput, "File path contains a NUL character");
		return SST::Path(std::filesystem::u8path(text));
	}
	Inputs inputs(nb::dict j, Inputs in = {})
	{
#define FIELD(name)                                                                                                    \
	if (j.contains(#name))                                                                                             \
		in.name = nb::cast<decltype(in.name)>(j[#name]);
		FIELD(temperature_K)
		FIELD(area_cm2)
		FIELD(thickness_cm)
		FIELD(generation_cm3_s)
		FIELD(jsc_A_cm2)
		FIELD(chi2_max_V2)
		FIELD(lower_suns)
		FIELD(upper_suns)
		FIELD(automatic)
		FIELD(use_threshold)
		FIELD(suns_threshold)
		FIELD(trim_right) FIELD(min_points) FIELD(bandgap_eV) FIELD(barrier_eV) FIELD(nv_cm3) FIELD(nc_cm3)
		    FIELD(na_cm3) FIELD(activation_eV) FIELD(ri0_cm2_s) FIELD(isc_A) FIELD(suns_level) FIELD(ideality)
		        FIELD(use_user_ideality) FIELD(generation_from_jsc) FIELD(eqe_nm) FIELD(eqe) FIELD(eqe_name)
#undef FIELD
		if (j.contains("isc_source")) {
			auto v = nb::cast<std::string>(j["isc_source"]);
			in.isc_source = v == "manual"     ? IscSource::Manual
			                : v == "fit"      ? IscSource::Fit
			                : v == "spectrum" ? IscSource::Spectrum
			                                  : IscSource::Auto;
		}
		if (j.contains("spectrum"))
			in.spectrum = nb::cast<std::string>(j["spectrum"]) == "am0" ? SpectrumKind::AM0 : SpectrumKind::AM15G;
		validate(in);
		return in;
	}
	nb::dict inputDict(const Inputs &in)
	{
		nb::dict j;
#define FIELD(name) j[#name] = in.name;
		FIELD(temperature_K)
		FIELD(area_cm2)
		FIELD(thickness_cm)
		FIELD(generation_cm3_s)
		FIELD(jsc_A_cm2) FIELD(chi2_max_V2) FIELD(lower_suns) FIELD(upper_suns) FIELD(automatic) FIELD(use_threshold) FIELD(suns_threshold) FIELD(trim_right)
		    FIELD(min_points) FIELD(bandgap_eV) FIELD(barrier_eV) FIELD(nv_cm3) FIELD(nc_cm3) FIELD(na_cm3)
		        FIELD(activation_eV) FIELD(ri0_cm2_s) FIELD(isc_A) FIELD(suns_level) FIELD(ideality)
		            FIELD(use_user_ideality) FIELD(generation_from_jsc) FIELD(eqe_nm) FIELD(eqe) FIELD(eqe_name)
#undef FIELD
		j["isc_source"] = in.isc_source == IscSource::Manual     ? "manual"
		                  : in.isc_source == IscSource::Fit      ? "fit"
		                  : in.isc_source == IscSource::Spectrum ? "spectrum"
		                                                         : "auto";
		j["spectrum"] = in.spectrum == SpectrumKind::AM0 ? "am0" : "am15g";
		return j;
	}
	nb::object scalar(double x)
	{
		return std::isfinite(x) ? nb::cast(x) : nb::none();
	}
	nb::list array(const std::vector<double> &v)
	{
		nb::list l;
		for (double x : v)
			l.append(scalar(x));
		return l;
	}
	nb::dict dataDict(const Data &d)
	{
		nb::dict j;
		j["suns"] = array(d.suns);
		j["voltage_V"] = array(d.voltage_V);
		j["jeq_A_cm2"] = array(d.jeq_A_cm2);
		j["source"] = d.source;
		j["suns_column"] = d.sunsColumn;
		j["voltage_column"] = d.voltageColumn;
		j["rejected_rows"] = d.rejectedRows;
		return j;
	}
	Data data(nb::dict j)
	{
		Data d;
		d.suns = nb::cast<std::vector<double>>(j["suns"]);
		d.voltage_V = nb::cast<std::vector<double>>(j["voltage_V"]);
		if (j.contains("jeq_A_cm2"))
			for (auto v : nb::cast<nb::list>(j["jeq_A_cm2"]))
				d.jeq_A_cm2.push_back(v.is_none() ? NA : nb::cast<double>(v));
		return d;
	}
	nb::dict fit(const Fit &f, bool diode)
	{
		nb::dict d;
		d[diode ? "n" : "ri0_plus_rb0_cm2_s"] = scalar(f.first);
		d[diode ? "j0_A_cm2" : "rd0_cm2_s"] = scalar(f.second);
		d[diode ? "n_sigma" : "ri0_plus_rb0_sigma_cm2_s"] = scalar(f.first_sigma);
		d[diode ? "j0_sigma_A_cm2" : "rd0_sigma_cm2_s"] = scalar(f.second_sigma);
		d["chi2_V2"] = scalar(f.chi2_V2);
		d["converged"] = f.converged;
		d["covariance_available"] = f.covariance;
		d["status"] = f.status;
		return d;
	}
	nb::dict result(const Result &r, const Data &d)
	{
		nb::dict j;
		j["ok"] = true;
		j["recombination"] = fit(r.recombination, false);
		j["status"] = r.status;
		j["diode"] = fit(r.diode, true);
		nb::dict range;
		range["begin"] = r.range.begin;
		range["end_exclusive"] = r.range.end;
		range["lower_suns"] = r.suns[r.range.begin];
		range["upper_suns"] = r.suns[r.range.end - 1];
		range["upper_steps"] = r.range.upper_steps;
		range["lower_steps"] = r.range.lower_steps;
		range["chi2_V2"] = scalar(r.range.chi2_V2);
		j["range"] = range;
#define FIELD(name) j[#name] = scalar(r.name);
		FIELD(jsc_A_cm2)
		FIELD(file_jsc_A_cm2)
		FIELD(jeq_rms_A_cm2)
		FIELD(voc_1sun_V)
		FIELD(pff)
		FIELD(efficiency)
		FIELD(pmax_W_cm2)
#undef FIELD
		j["fit_V"] = array(r.fitted_V);
		j["diode_V"] = array(r.diode_V);
		j["residual_V"] = array(r.residual_V);
		j["pseudo_A_cm2"] = array(r.pseudo_A_cm2);
		j["ideality"] = array(r.ideality);
		j["suns"] = array(r.suns);
		nb::dict isc;
		isc["isc_A"] = scalar(r.isc.isc_A);
		isc["jsc_A_cm2"] = scalar(r.isc.jsc_A_cm2);
		isc["sigma_A"] = scalar(r.isc.sigma_A);
		isc["source"] = r.isc.source;
		isc["reason"] = r.isc.reason;
		j["isc"] = isc;
		j["diode_used"] = fit(r.diodeUsed, true);
		j["ideality_source"] = r.ideality_source;
		j["n_fitted"] = scalar(r.n_fitted);
		j["generation_used_cm3_s"] = scalar(r.generation_used_cm3_s);
		j["recombination_reason"] = r.recombinationReason;
		j["pseudo_reason"] = r.pseudoReason;
		nb::dict a;
		a["ri0_cm2_s"] = scalar(r.advanced.ri0_cm2_s);
		a["rb0_cm2_s"] = scalar(r.advanced.rb0_cm2_s);
		a["sh_cm_s"] = scalar(r.advanced.sh_cm_s);
		a["tau_e_s"] = scalar(r.advanced.tau_e_s);
		a["activation_eV"] = scalar(r.advanced.activation_eV);
		a["reason"] = r.advanced.reason;
		j["advanced"] = a;
		return j;
	}
	nb::dict failure(const std::exception &e)
	{
		nb::dict j, err;
		j["ok"] = false;
		auto *a = dynamic_cast<const AnalysisError *>(&e);
		err["code"] = a ? int(a->code) : int(ErrorCode::InvalidInput);
		err["message"] = e.what();
		j["error"] = err;
		return j;
	}
	void wait(Workflow &w)
	{
		while (w.active) {
			w.OnUpdate(0);
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	}
	struct Session {
		SST::Ref<SST::JobSystem> jobs = SST::CreateRef<SST::JobSystem>(nullptr, 1);
		SST::Ref<SST::CommandRegistry> commands = SST::CreateRef<SST::CommandRegistry>();
		SST::Ref<SST::UndoStack> undo = SST::CreateRef<SST::UndoStack>();
		Workflow workflow{jobs, commands, undo};
		Session()
		{
			commands->SetUndoStack(undo);
			workflow.live = false;
			workflow.RegisterCommands();
			(void)commands->Register({SST::CommandID{"edit.undo"}, "Undo", "Edit"}, [u = undo](SST::CommandContext &) {
				return SST::CreateUnique<SST::UndoCommand>(u);
			});
			(void)commands->Register({SST::CommandID{"edit.redo"}, "Redo", "Edit"}, [u = undo](SST::CommandContext &) {
				return SST::CreateUnique<SST::RedoCommand>(u);
			});
		}
		~Session()
		{
			jobs->Shutdown(true);
		}
		nb::dict state() const
		{
			nb::dict j;
			j["ok"] = true;
			j["dirty"] = workflow.dirty;
			j["revision"] = workflow.revision;
			j["selected"] = workflow.project->selected;
			j["status"] = workflow.status;
			nb::list samples, measurements;
			for (auto &s : workflow.project->samples) {
				nb::dict item;
				item["id"] = s.id;
				item["name"] = s.name;
				samples.append(item);
			}
			for (auto &m : workflow.project->measurements) {
				nb::dict item;
				item["id"] = m.id;
				item["name"] = m.name;
				item["sample"] = m.sample;
				item["inputs"] = inputDict(m.inputs);
				auto p = workflow.results.find(m.id);
				item["status"] = p == workflow.results.end() ? "Not analyzed" : p->second.error;
				item["stale"] = p != workflow.results.end() && p->second.revision != workflow.revision;
				measurements.append(item);
			}
			j["samples"] = samples;
			j["measurements"] = measurements;
			return j;
		}
		nb::dict execute(nb::dict request)
		{
			try {
				std::string action = nb::cast<std::string>(request["operation"]);
				if (action == "undo" || action == "redo") {
					auto ok = commands->Execute(SST::CommandID{"edit." + action});
					if (!ok)
						throw std::runtime_error(ok.Error().userMessage);
					return state();
				}
				Request r;
				if (action == "preview")
					r.operation = Operation::Preview;
				else if (action == "open")
					r.operation = Operation::Open;
				else if (action == "save")
					r.operation = Operation::Save;
				else if (action == "analyze")
					r.operation = Operation::Analyze;
				else if (action == "export")
					r.operation = Operation::Export;
				else if (action == "export_curve")
					r.operation = Operation::ExportCurve;
				else
					throw std::invalid_argument("Unknown project operation");
				if (request.contains("paths"))
					for (auto &p : nb::cast<std::vector<std::string>>(request["paths"]))
						r.paths.push_back(inputPath(p));
				if (request.contains("path"))
					r.paths.push_back(inputPath(nb::cast<std::string>(request["path"])));
				if (r.operation == Operation::Save && r.paths.empty() && !workflow.path.Empty())
					r.paths.push_back(workflow.path);
				if (request.contains("sample"))
					r.sample = nb::cast<std::string>(request["sample"]);
				if (request.contains("measurement"))
					r.measurement = nb::cast<std::string>(request["measurement"]);
				if (request.contains("csv"))
					r.csv = nb::cast<bool>(request["csv"]);
				workflow.Run(std::move(r));
				wait(workflow);
				if (workflow.status != "Completed")
					throw std::runtime_error(workflow.status);
				return state();
			} catch (const std::exception &e) {
				return failure(e);
			}
		}
	};
} // namespace
NB_MODULE(sst_sunsvoclab, module)
{
	nb::exception<AnalysisError>(module, "AnalysisError", PyExc_ValueError);
	nb::class_<Session>(module, "Session")
	    .def(nb::init<>())
	    .def("execute", &Session::execute)
	    .def("state", &Session::state)
	    .def("preview",
	         [](Session &s) {
		         nb::list items;
		         for (auto &p : s.workflow.preview) {
			         nb::dict j;
			         j["source"] = p.source.path.Utf8();
			         j["ok"] = p.value.has_value();
			         if (p.value)
				         j["data"] = dataDict(*p.value);
			         if (p.error)
				         j["error"] = p.error->technicalDetails;
			         items.append(j);
		         }
		         return items;
	         })
	    .def("accept_preview",
	         [](Session &s, std::vector<bool> enabled) {
		         s.workflow.AcceptPreview(enabled);
		         return s.state();
	         })
	    .def(
	        "set_inputs",
	        [](Session &s, const std::string &id, nb::dict in, bool wholeSample) {
		        try {
			        auto m = std::find_if(s.workflow.project->measurements.begin(),
			                              s.workflow.project->measurements.end(), [&](auto &m) { return m.id == id; });
			        if (m == s.workflow.project->measurements.end())
				        throw AnalysisError(ErrorCode::InvalidInput, "Unknown measurement ID");
			        s.workflow.ChangeInputs(id, inputs(in, m->inputs), 0, wholeSample);
			        return s.state();
		        } catch (const std::exception &e) {
			        return failure(e);
		        }
	        },
	        nb::arg("measurement"), nb::arg("inputs"), nb::arg("whole_sample") = false)
	    .def("result", [](Session &s, const std::string &id) {
		    try {
			    auto m = std::find_if(s.workflow.project->measurements.begin(), s.workflow.project->measurements.end(),
			                          [&](auto &m) { return m.id == id; });
			    if (m == s.workflow.project->measurements.end())
				    throw std::invalid_argument("Unknown measurement ID");
			    auto p = s.workflow.results.find(id);
			    if (p == s.workflow.results.end())
				    throw AnalysisError(ErrorCode::InsufficientData, "Measurement not analyzed");
			    if (!p->second.result)
				    throw AnalysisError(p->second.code, p->second.error);
			    auto j = result(*p->second.result, *m->data);
			    j["stale"] = p->second.revision != s.workflow.revision;
			    return j;
		    } catch (const std::exception &e) {
			    return failure(e);
		    }
	    });
	module.def(
	    "analyze",
	    [](nb::dict d, nb::dict options) {
		    try {
			    auto input = std::make_shared<const Data>(data(d));
			    auto in = inputs(options);
			    std::shared_ptr<const Result> r;
			    {
				    nb::gil_scoped_release release;
				    r = analyzeHeadless(input, in);
			    }
			    return result(*r, *input);
		    } catch (const std::exception &e) {
			    return failure(e);
		    }
	    },
	    nb::arg("data"), nb::arg("inputs") = nb::dict());
	module.def("import_file", [](const std::string &path) {
		try {
			auto jobs = SST::CreateRef<SST::JobSystem>(nullptr, 1);
			auto c = SST::CreateRef<SST::CommandRegistry>();
			auto u = SST::CreateRef<SST::UndoStack>();
			Workflow w(jobs, c, u);
			w.live = false;
			w.RegisterCommands();
			{
				nb::gil_scoped_release release;
				w.Run({Operation::Preview, {inputPath(path)}});
				wait(w);
			}
			if (w.preview.empty() || !w.preview[0].value)
				throw AnalysisError(ErrorCode::InvalidFormat,
				                    w.preview.empty() ? w.status : w.preview[0].error->technicalDetails);
			auto j = dataDict(*w.preview[0].value);
			j["ok"] = true;
			return j;
		} catch (const std::exception &e) {
			return failure(e);
		}
	});
	module.def("recombination_voltage", [](double suns, double a, double b, nb::dict options) {
		return recombinationVoltage(suns, a, b, inputs(options));
	});
	module.def("diode_voltage", [](double suns, double n, double j0, nb::dict options) {
		return diodeVoltage(suns, n, j0, inputs(options));
	});
}
#endif
namespace SST::Prototypes::SunsVocLab {
	void RegisterPrototypePythonModule()
	{
#if DS_PYTHON_CAPI_AVAILABLE
		static bool registered = false;
		if (registered)
			return;
		if (Py_IsInitialized() || PyImport_AppendInittab("sst_sunsvoclab", PyInit_sst_sunsvoclab) != 0)
			throw std::runtime_error("Register SunsVocLab before Python starts");
		registered = true;
#endif
	}
} // namespace SST::Prototypes::SunsVocLab
