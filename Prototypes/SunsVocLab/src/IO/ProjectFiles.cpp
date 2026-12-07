#include "IO/ProjectFiles.hpp"
#include "Core/IO/TextFileIO.hpp"
#include <charconv>
#include <fstream>
#include <iomanip>
#include <nlohmann/json.hpp>
#include <set>
#include <sst/ui/Plot/Axis.hpp>

// These codecs are used only by the on-disk project edge, never to exchange plot state.
namespace sst::ui::plot {
	NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(TickSpec, mode, step, count, positions, positionColumnId,
	                                                minorCount, direction, lengthPt, minorLengthPt, widthPt)
	NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(LabelSpec, format, decimals, prefix, suffix, formatString,
	                                                columnLabels, labelColumnId, rotationDeg, offsetPt, fontSizePt,
	                                                fontFamily)
	NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(AxisText, text, fontFamily, fontSizePt, offsetPt)
	NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(LegendSpec, visible, outside, interactive, position, columns,
	                                                fontSizePt, frame)
	NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(SeriesStyle, color, markerFill, markerOutline, marker, lineWidthPt,
	                                                markerSizePt, errorCapPt, legend, lineStyle, markerAuto,
	                                                maskedColor)
	NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Bounds, minX, maxX, minY, maxY)
#define AXIS_FIELDS(F)                                                                                                 \
	F(label)                                                                                                           \
	F(scale)                                                                                                           \
	F(grid)                                                                                                            \
	F(unit)                                                                                                            \
	F(lineVisible)                                                                                                     \
	F(ticksVisible) F(labelsVisible) F(lineWidthPt) F(ticks) F(labels) F(title) F(minorGrid) F(gridWidthPt)            \
	    F(minorGridWidthPt) F(referenceLines) F(reverse) F(rescale) F(offset) F(formula) F(inverseFormula) F(linked)   \
	        F(gridStyle) F(minorGridStyle)
	void to_json(nlohmann::json &j, const AxisSpec &a)
	{
#define FIELD(name) j[#name] = a.name;
		AXIS_FIELDS(FIELD)
#undef FIELD
		j["range"] = a.range ? nlohmann::json(*a.range) : nlohmann::json(nullptr);
		j["restoreRange"] = a.restoreRange ? nlohmann::json(*a.restoreRange) : nlohmann::json(nullptr);
		j["position"] = a.position ? nlohmann::json(*a.position) : nlohmann::json(nullptr);
	}
	void from_json(const nlohmann::json &j, AxisSpec &a)
	{
#define FIELD(name)                                                                                                    \
	if (j.contains(#name))                                                                                             \
		j.at(#name).get_to(a.name);
		AXIS_FIELDS(FIELD)
#undef FIELD
		if (j.contains("range") && !j.at("range").is_null())
			a.range = j.at("range").get<std::array<double, 2>>();
		if (j.contains("restoreRange") && !j.at("restoreRange").is_null())
			a.restoreRange = j.at("restoreRange").get<std::array<double, 2>>();
		if (j.contains("position") && !j.at("position").is_null())
			a.position = j.at("position").get<double>();
	}
#undef AXIS_FIELDS
} // namespace sst::ui::plot

namespace SST::Prototypes::SunsVocLab {
	using Json = nlohmann::json;
	NLOHMANN_JSON_SERIALIZE_ENUM(Role, {{Role::Ignore, "ignore"}, {Role::Voc, "voc"}, {Role::Isc, "isc"},
	                                    {Role::Jsc, "jsc"}, {Role::Suns, "suns"}, {Role::Time, "time"}})
	NLOHMANN_JSON_SERIALIZE_ENUM(IscSource, {{IscSource::Auto, "auto"}, {IscSource::Manual, "manual"},
	                                         {IscSource::Fit, "fit"}, {IscSource::Spectrum, "spectrum"}})
	NLOHMANN_JSON_SERIALIZE_ENUM(SpectrumKind, {{SpectrumKind::AM15G, "am15g"}, {SpectrumKind::AM0, "am0"}})
	NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ColumnMap, roles, area_cm2)
	NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Inputs, temperature_K, area_cm2, thickness_cm, generation_cm3_s,
	                                                jsc_A_cm2, chi2_max_V2, lower_suns, upper_suns, automatic,
	                                                trim_right, min_points, bandgap_eV, barrier_eV, nv_cm3, nc_cm3,
	                                                na_cm3, activation_eV, ri0_cm2_s, isc_source, isc_A, suns_level, spectrum,
	                                                eqe_nm, eqe, eqe_name, ideality, use_user_ideality,
	                                                generation_from_jsc, use_threshold, suns_threshold)
	NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Sample, id, name, metadata)
	namespace {
		Json numbers(const std::vector<double> &v)
		{
			Json j = Json::array();
			for (double x : v)
				j.push_back(std::isfinite(x) ? Json(x) : Json(nullptr));
			return j;
		}
		std::vector<double> values(const Json &j)
		{
			std::vector<double> v;
			for (auto &x : j)
				v.push_back(x.is_null() ? NA : x.get<double>());
			return v;
		}
		double optionalNumber(const Json &j, const char *name)
		{
			return j.contains(name) && !j.at(name).is_null() ? j.at(name).get<double>() : NA;
		}
		Json fitJson(const Fit &f)
		{
			return {{"first", f.first},
			        {"second", f.second},
			        {"first_sigma", f.first_sigma},
			        {"second_sigma", f.second_sigma},
			        {"chi2_V2", f.chi2_V2},
			        {"converged", f.converged},
			        {"covariance", f.covariance},
			        {"status", f.status}};
		}
		Fit readFit(const Json &j)
		{
			Fit f;
			f.first = optionalNumber(j, "first");
			f.second = optionalNumber(j, "second");
			f.first_sigma = optionalNumber(j, "first_sigma");
			f.second_sigma = optionalNumber(j, "second_sigma");
			f.chi2_V2 = optionalNumber(j, "chi2_V2");
			f.converged = j.at("converged");
			f.covariance = j.at("covariance");
			f.status = j.at("status");
			return f;
		}
		Json resultJson(const Result &r)
		{
			Json j = {{"recombination", fitJson(r.recombination)},
			          {"diode", fitJson(r.diode)},
			          {"diode_used", fitJson(r.diodeUsed)},
			          {"isc", {{"isc_A", r.isc.isc_A}, {"jsc_A_cm2", r.isc.jsc_A_cm2}, {"sigma_A", r.isc.sigma_A},
			                   {"source", r.isc.source}, {"reason", r.isc.reason}}},
			          {"suns", numbers(r.suns)},
			          {"ideality_source", r.ideality_source},
			          {"begin", r.range.begin},
			          {"end", r.range.end},
			          {"upper_steps", r.range.upper_steps},
			          {"lower_steps", r.range.lower_steps},
			          {"range_chi2_V2", r.range.chi2_V2},
			          {"status", r.status},
			          {"recombination_reason", r.recombinationReason},
			          {"pseudo_reason", r.pseudoReason},
			          {"advanced_reason", r.advanced.reason}};
#define FIELD(name) j[#name] = r.name;
			FIELD(jsc_A_cm2)
			FIELD(file_jsc_A_cm2)
			FIELD(jeq_rms_A_cm2)
			FIELD(voc_1sun_V)
			FIELD(generation_used_cm3_s) FIELD(n_fitted)
			FIELD(pff)
			FIELD(efficiency) FIELD(pmax_W_cm2)
#undef FIELD
#define FIELD(name) j[#name] = numbers(r.name);
			    FIELD(fitted_V) FIELD(diode_V) FIELD(residual_V) FIELD(pseudo_A_cm2) FIELD(ideality)
#undef FIELD
#define FIELD(name) j["advanced"][#name] = r.advanced.name;
			        FIELD(ri0_cm2_s) FIELD(rb0_cm2_s) FIELD(sh_cm_s) FIELD(tau_e_s) FIELD(activation_eV)
#undef FIELD
			            return j;
		}
		Result readResult(const Json &j, const Data &d)
		{
			Result r;
			r.recombination = readFit(j.at("recombination"));
			r.diode = readFit(j.at("diode"));
			if (j.contains("diode_used"))
				r.diodeUsed = readFit(j.at("diode_used"));
			else
				r.diodeUsed = r.diode;
			if (j.contains("isc")) {
				auto &q = j.at("isc");
				r.isc.isc_A = optionalNumber(q, "isc_A");
				r.isc.jsc_A_cm2 = optionalNumber(q, "jsc_A_cm2");
				r.isc.sigma_A = optionalNumber(q, "sigma_A");
				r.isc.source = q.value("source", std::string{});
				r.isc.reason = q.value("reason", std::string{});
			}
			r.suns = j.contains("suns") ? values(j.at("suns")) : d.suns;
			if (r.suns.size() != d.suns.size())
				throw std::runtime_error("Invalid stored Suns length");
			r.ideality_source = j.value("ideality_source", std::string{});
			r.range = {j.at("begin"), j.at("end"), j.at("upper_steps"), j.at("lower_steps"),
			           optionalNumber(j, "range_chi2_V2")};
			if (r.range.end > d.suns.size() || r.range.begin >= r.range.end)
				throw std::runtime_error("Invalid stored fit range");
			r.status = j.at("status");
			r.recombinationReason = j.at("recombination_reason");
			r.pseudoReason = j.at("pseudo_reason");
			r.advanced.reason = j.at("advanced_reason");
#define FIELD(name) r.name = optionalNumber(j, #name);
			FIELD(generation_used_cm3_s) FIELD(n_fitted)
			FIELD(jsc_A_cm2)
			FIELD(file_jsc_A_cm2)
			FIELD(jeq_rms_A_cm2)
			FIELD(voc_1sun_V)
			FIELD(pff)
			FIELD(efficiency) FIELD(pmax_W_cm2)
#undef FIELD
#define FIELD(name)                                                                                                    \
	r.name = values(j.at(#name));                                                                                      \
	if (r.name.size() != d.suns.size())                                                                                \
		throw std::runtime_error("Invalid stored result column length");
			    FIELD(fitted_V) FIELD(diode_V) FIELD(residual_V) FIELD(pseudo_A_cm2) FIELD(ideality)
#undef FIELD
#define FIELD(name) r.advanced.name = optionalNumber(j.at("advanced"), #name);
			        FIELD(ri0_cm2_s) FIELD(rb0_cm2_s) FIELD(sh_cm_s) FIELD(tau_e_s) FIELD(activation_eV)
#undef FIELD
			            return r;
		}
		std::string cell(std::string s, char delimiter)
		{
			for (char &c : s)
				if (c == '\n' || c == '\r' || c == '\t')
					c = ' ';
			if (s.find_first_of(std::string(1, delimiter) + "\"") != s.npos) {
				std::string q = "\"";
				for (char c : s) {
					q += c;
					if (c == '\"')
						q += c;
				}
				return q + '\"';
			}
			return s;
		}
	} // namespace
	void saveProject(const Path &path, const ProjectFile &file)
	{
		Json root = {{"schema_version", 1},
		             {"samples", file.project.samples},
		             {"selected", file.project.selected},
		             {"window_layout", file.layout}};
		root["measurements"] = Json::array();
		for (const auto &m : file.project.measurements) {
			validate(m.inputs);
			const auto &d = *m.data;
			Json cols = Json::array();
			for (auto &c : d.columns)
				cols.push_back(numbers(c));
			root["measurements"].push_back({{"id", m.id},
			                                {"name", m.name},
			                                {"sample", m.sample},
			                                {"inputs", m.inputs},
			                                {"data",
			                                 {{"suns", numbers(d.suns)},
			                                  {"voltage_V", numbers(d.voltage_V)},
			                                  {"jeq_A_cm2", numbers(d.jeq_A_cm2)},
			                                  {"isc_A", numbers(d.isc_A)},
			                                  {"headerless", d.headerless},
			                                  {"suns_from_isc", d.sunsFromIsc},
			                                  {"suggested_T_K", std::isfinite(d.suggestedT_K) ? Json(d.suggestedT_K) : Json(nullptr)},
			                                  {"apply_suggested_T", d.applySuggestedT},
			                                  {"lab_format", d.labFormat},
			                                  {"suggested_area_cm2", std::isfinite(d.suggestedArea_cm2) ? Json(d.suggestedArea_cm2) : Json(nullptr)},
			                                  {"threshold_suns", d.threshold_suns},
			                                  {"use_suns_offset", d.useSunsOffset},
			                                  {"suns_offset", std::isfinite(d.sunsOffset) ? Json(d.sunsOffset) : Json(nullptr)},
			                                  {"sample_name", d.sampleName},
			                                  {"time_s", numbers(d.time_s)},
			                                  {"map", d.map},
			                                  {"headers", d.headers},
			                                  {"columns", std::move(cols)},
			                                  {"source", d.source},
			                                  {"suns_column", d.sunsColumn},
			                                  {"voltage_column", d.voltageColumn},
			                                  {"rejected", d.rejectedRows},
			                                  {"duplicates", d.duplicateRows}}}});
		}
		root["import_profiles"] = file.profiles;
		root["plots"] = Json::object();
		for (auto &[id, p] : file.plots) {
			root["plots"][id] = {{"x", p.spec.x},
			                     {"y", p.spec.y},
			                     {"legend", p.spec.legend},
			                     {"visibility", p.view.visibility},
			                     {"styles", p.styles},
			                     {"names", p.names},
			                     {"viewport", p.view.viewport
			                                      ? Json::array({p.view.viewport->minX, p.view.viewport->maxX,
			                                                     p.view.viewport->minY, p.view.viewport->maxY})
			                                      : Json(nullptr)}};
		}
		root["results"] = Json::object();
		for (auto &[id, saved] : file.results)
			root["results"][id] = {{"status", saved.status},
			                       {"stale", saved.stale},
			                       {"result", saved.result ? resultJson(*saved.result) : Json(nullptr)}};
		std::string error;
		if (!TextFileIO::Save(path, root.dump(2), error))
			throw std::runtime_error(error);
	}
	ProjectFile loadProject(const Path &path)
	{
		std::string text, error;
		if (!TextFileIO::Load(path, text, error))
			throw std::runtime_error(error);
		auto root = Json::parse(text);
		if (root.at("schema_version") != 1)
			throw std::runtime_error("Unsupported SunsVocLab project version");
		ProjectFile file;
		file.project.samples = root.at("samples").get<std::vector<Sample>>();
		file.project.selected = root.value("selected", std::string{});
		file.layout = root.value("window_layout", std::string{});
		if (root.contains("import_profiles"))
			file.profiles = root.at("import_profiles").get<std::map<std::string, ColumnMap>>();
		std::set<std::string> ids, samples;
		for (auto &s : file.project.samples) {
			validate(s.metadata);
			if (s.id.empty() || !samples.insert(s.id).second)
				throw std::runtime_error("Duplicate / empty sample ID");
		}
		for (auto &j : root.at("measurements")) {
			Measurement m;
			m.id = j.at("id");
			m.name = j.at("name");
			m.sample = j.at("sample");
			m.inputs = j.at("inputs").get<Inputs>();
			validate(m.inputs);
			if (m.id.empty() || !ids.insert(m.id).second || !samples.contains(m.sample))
				throw std::runtime_error("Invalid measurement ID or sample reference");
			auto d = std::make_shared<Data>();
			auto &a = j.at("data");
			d->suns = values(a.at("suns"));
			d->voltage_V = values(a.at("voltage_V"));
			d->jeq_A_cm2 = values(a.at("jeq_A_cm2"));
			if (a.contains("isc_A"))
				d->isc_A = values(a.at("isc_A"));
			d->headerless = a.value("headerless", false);
			d->sunsFromIsc = a.value("suns_from_isc", false);
			d->suggestedT_K = a.contains("suggested_T_K") ? optionalNumber(a, "suggested_T_K") : NA;
			d->applySuggestedT = a.value("apply_suggested_T", true);
			d->labFormat = a.value("lab_format", false);
			d->suggestedArea_cm2 = a.contains("suggested_area_cm2") ? optionalNumber(a, "suggested_area_cm2") : NA;
			d->threshold_suns = a.value("threshold_suns", kDefaultSunsThreshold);
			d->useSunsOffset = a.value("use_suns_offset", true);
			d->sunsOffset = a.contains("suns_offset") ? optionalNumber(a, "suns_offset") : NA;
			d->sampleName = a.value("sample_name", std::string());
			if (a.contains("time_s"))
				d->time_s = values(a.at("time_s"));
			if (!d->time_s.empty() && d->time_s.size() != d->suns.size())
				throw std::runtime_error("Invalid time column length");
			if (a.contains("map"))
				d->map = a.at("map").get<ColumnMap>();
			if (!d->isc_A.empty() && d->isc_A.size() != d->suns.size())
				throw std::runtime_error("Invalid Isc column length");
			if (d->suns.size() != d->voltage_V.size() || d->suns.size() != d->jeq_A_cm2.size() || d->suns.size() < 4)
				throw std::runtime_error("Invalid data columns");
			for (size_t i = 0; i < d->suns.size(); ++i)
				if (!std::isfinite(d->suns[i]) || d->suns[i] <= 0 || !std::isfinite(d->voltage_V[i]) ||
				    (i && d->suns[i] <= d->suns[i - 1]))
					throw std::runtime_error("Invalid / unordered Suns data");
			d->headers = a.at("headers").get<std::vector<std::string>>();
			for (auto &c : a.at("columns"))
				d->columns.push_back(values(c));
			if (d->headers.size() != d->columns.size())
				throw std::runtime_error("Source header / column count mismatch");
			for (auto &c : d->columns)
				if (c.size() != d->columns.front().size())
					throw std::runtime_error("Unequal source column lengths");
			d->source = a.at("source");
			d->sunsColumn = a.at("suns_column");
			d->voltageColumn = a.at("voltage_column");
			d->rejectedRows = a.at("rejected");
			d->duplicateRows = a.at("duplicates");
			m.data = std::move(d);
			file.project.measurements.push_back(std::move(m));
		}
		for (auto &[id, j] : root.value("plots", Json::object()).items()) {
			PlotSettings p;
			p.spec.x = j.at("x").get<sst::ui::plot::AxisSpec>();
			p.spec.y = j.at("y").get<sst::ui::plot::AxisSpec>();
			p.spec.legend = j.at("legend").get<sst::ui::plot::LegendSpec>();
			p.spec.autoFit = sst::ui::plot::AutoFit::Once;
			p.spec.customAxes = true;
			sst::ui::plot::ValidateAxis(p.spec.x);
			sst::ui::plot::ValidateAxis(p.spec.y);
			p.view.visibility = j.at("visibility").get<std::unordered_map<std::string, bool>>();
			if (!j.at("viewport").is_null()) {
				auto v = j.at("viewport").get<std::array<double, 4>>();
				if (!std::all_of(v.begin(), v.end(), [](double x) { return std::isfinite(x); }) || v[0] >= v[1] ||
				    v[2] >= v[3])
					throw std::runtime_error("Invalid stored plot viewport");
				p.view.viewport = {v[0], v[1], v[2], v[3]};
				p.view.fitted = true;
			}
			p.styles = j.at("styles").get<std::map<std::string, sst::ui::plot::SeriesStyle>>();
			p.names = j.value("names", std::map<std::string, std::string>{});
			file.plots.emplace(id, std::move(p));
		}
		for (auto &[id, j] : root.value("results", Json::object()).items()) {
			auto m = std::find_if(file.project.measurements.begin(), file.project.measurements.end(),
			                      [&](auto &m) { return m.id == id; });
			if (m == file.project.measurements.end())
				throw std::runtime_error("Result references unknown measurement");
			StoredResult s;
			s.status = j.at("status");
			s.stale = j.at("stale");
			if (!j.at("result").is_null())
				s.result = std::make_shared<const Result>(readResult(j.at("result"), *m->data));
			file.results[id] = std::move(s);
		}
		return file;
	}
	void exportSummary(const Path &path, const std::vector<SummaryRow> &rows, char sep)
	{
		std::string text = "id\tsample\tmeasurement\tn\tJ0_A_cm2\tRi0_plus_Rb0_cm2_s\tRd0_cm2_s\tpFF\tpEfficiency_"
		                   "fraction\tpPmax_W_cm2\tlower_suns\tupper_suns\tchi2_V2\tstatus\n";
		if (sep != '\t')
			for (char &c : text)
				if (c == '\t')
					c = sep;
		for (auto &row : rows) {
			text += cell(row.id, sep) + sep + cell(row.sample, sep) + sep + cell(row.name, sep);
			auto add = [&](double v) {
				text += sep;
				if (std::isfinite(v)) {
					char buf[64];
					auto [end, ec] = std::to_chars(buf, buf + 64, v, std::chars_format::general, 12);
					if (ec == std::errc{})
						text.append(buf, end);
				}
			};
			if (row.result) {
				auto &r = *row.result;
				for (double v :
				     {r.diode.first, r.diode.second, r.recombination.first, r.recombination.second, r.pff, r.efficiency,
				      r.pmax_W_cm2, row.data->suns[r.range.begin], row.data->suns[r.range.end - 1], r.range.chi2_V2})
					add(v);
			} else
				for (int i = 0; i < 10; ++i)
					add(NA);
			text += sep + cell(row.status, sep) + '\n';
		}
		std::string error;
		if (!TextFileIO::Save(path, text, error))
			throw std::runtime_error(error);
	}
	void exportCurve(const Path &path, const Data &d, const Result &r)
	{
		std::string text = "Suns\tVoc_V\tFit_V\tDiode_V\tResidual_V\tPseudo_J_A_cm2\tFile_Jeq_A_cm2\tm\n";
		for (size_t i = 0; i < d.suns.size(); ++i) {
			bool first = true;
			for (double v : {d.suns[i], d.voltage_V[i], r.fitted_V[i], r.diode_V[i], r.residual_V[i], r.pseudo_A_cm2[i],
			                 d.jeq_A_cm2.empty() ? NA : d.jeq_A_cm2[i], r.ideality[i]}) {
				if (!first)
					text += '\t';
				first = false;
				if (std::isfinite(v)) {
					char buf[64];
					auto [end, ec] = std::to_chars(buf, buf + 64, v, std::chars_format::general, 12);
					if (ec == std::errc{})
						text.append(buf, end);
				}
			}
			text += '\n';
		}
		std::string error;
		if (!TextFileIO::Save(path, text, error))
			throw std::runtime_error(error);
	}
} // namespace SST::Prototypes::SunsVocLab
