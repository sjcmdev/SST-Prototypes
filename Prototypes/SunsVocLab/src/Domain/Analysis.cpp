#include "Domain/Analysis.hpp"
#include "Core/IO/TextFileIO.hpp"
#include "Core/Utils/Path.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <sst/math/linear_fit.hpp>
#include <sst/math/lm2.hpp>
#include <sst/physics/constants.hpp>
#include <sst/physics/io/lab_dat.hpp>

namespace SST::Prototypes::SunsVocLab {
	namespace {
		bool positive(double x)
		{
			return std::isfinite(x) && x > 0;
		}
		void require(bool ok, const std::string &s)
		{
			if (!ok)
				throw AnalysisError(ErrorCode::InvalidInput, s);
		}
		std::vector<std::string> split(const std::string &line)
		{
			std::vector<std::string> v;
			size_t start = 0;
			for (size_t i = 0; i <= line.size(); ++i)
				if (i == line.size() || line[i] == '\t') {
					v.push_back(line.substr(start, i - start));
					start = i + 1;
				}
			while (!v.empty() && (v.back().empty() || v.back() == "\r"))
				v.pop_back();
			return v;
		}
		std::string canonical(const std::string &s)
		{
			std::string r;
			for (unsigned char c : s)
				if (std::isalnum(c))
					r += char(std::tolower(c));
			return r;
		}
		double number(std::string s)
		{
			while (!s.empty() && std::isspace((unsigned char)s.back()))
				s.pop_back();
			auto first = s.find_first_not_of(" \r\n");
			if (first == std::string::npos)
				return NA;
			const char *b = s.data() + first;
			if (*b == '+')
				++b;
			double v = NA;
			auto [p, e] = std::from_chars(b, s.data() + s.size(), v);
			return e == std::errc{} && p == s.data() + s.size() && std::isfinite(v) ? v : NA;
		}
		double logadd(double a, double b)
		{
			double m = std::max(a, b);
			return m + std::log(std::exp(a - m) + std::exp(b - m));
		}
		double voltageLog(double s, double loga, double logb, const Inputs &in)
		{
			double logg = std::log(s) + std::log(in.generation_cm3_s) + std::log(in.thickness_cm);
			double root = .5 * logadd(2 * logb, std::log(4.) + loga + logg);
			return 2 * sst::physics::thermalVoltage(in.temperature_K) * (std::log(2.) + logg - logadd(logb, root));
		}
		Fit fromLM(const sst::math::LM2Result &lm)
		{
			Fit f;
			f.first = std::exp(lm.parameters[0]);
			f.second = std::exp(lm.parameters[1]);
			f.chi2_V2 = lm.reducedChiSquared;
			f.converged = lm.converged && positive(f.first) && positive(f.second);
			f.covariance = lm.covarianceAvailable;
			if (!f.converged) {
				f.first = NA;
				f.second = NA;
				f.covariance = false;
			}
			if (f.covariance) {
				f.first_sigma = f.first * lm.standardErrors[0];
				f.second_sigma = f.second * lm.standardErrors[1];
			}
			f.status = !f.converged    ? "Fit did not converge"
			           : !f.covariance ? "Parameters not separately identifiable; covariance unavailable"
			                           : "OK";
			return f;
		}
		void checkRange(const Data &d, size_t b, size_t e)
		{
			require(d.suns.size() == d.voltage_V.size() && e <= d.suns.size() && e > b && e - b >= 3,
			        "Fit range needs matching columns and at least 3 points");
		}
		double interpolate(const Data &d, double s)
		{
			auto it = std::lower_bound(d.suns.begin(), d.suns.end(), s);
			if (it == d.suns.end() || s < d.suns.front())
				return NA;
			size_t i = it - d.suns.begin();
			if (*it == s || i == 0)
				return d.voltage_V[i];
			double t = std::log(s / d.suns[i - 1]) / std::log(d.suns[i] / d.suns[i - 1]);
			return d.voltage_V[i - 1] + t * (d.voltage_V[i] - d.voltage_V[i - 1]);
		}
	} // namespace
	void validate(const Inputs &in)
	{
		require(positive(in.temperature_K) && in.temperature_K <= 1500, "Temperature must be in (0,1500] K");
		require(positive(in.chi2_max_V2), "chi2 maximum must be positive (V^2)");
		require(in.min_points >= 4 && in.trim_right >= 0, "min_points >= 4 and trim_right >= 0 required");
		for (double v : {in.area_cm2, in.thickness_cm, in.generation_cm3_s, in.jsc_A_cm2, in.lower_suns, in.upper_suns,
		                 in.bandgap_eV, in.barrier_eV, in.nv_cm3, in.nc_cm3, in.na_cm3, in.activation_eV, in.ri0_cm2_s,
		                 in.suns_threshold})
			require(std::isfinite(v) && v >= 0, "Physical inputs must be finite and nonnegative; zero means missing");
		for (double v : {in.isc_A, in.ideality})
			require(std::isfinite(v) && v >= 0, "Isc and ideality A must be finite and nonnegative; zero means missing");
		require(positive(in.suns_level), "Suns level must be positive");
		require(in.eqe_nm.size() == in.eqe.size(), "EQE wavelength and value columns must match");
		for (size_t i = 0; i < in.eqe.size(); ++i)
			require(positive(in.eqe_nm[i]) && std::isfinite(in.eqe[i]) && in.eqe[i] >= 0 &&
			            (i == 0 || in.eqe_nm[i] > in.eqe_nm[i - 1]),
			        "EQE needs ascending positive wavelengths and nonnegative values");
		if (in.use_threshold)
			require(in.upper_suns == 0 || in.upper_suns > std::max(in.lower_suns, in.suns_threshold),
			        "Upper Suns bound must exceed the Suns threshold (zero = no upper bound)");
		else if (!in.automatic)
			require(positive(in.lower_suns) && in.upper_suns > in.lower_suns,
			        "Manual bounds require 0 < lower < upper Suns");
	}
	double recombinationVoltage(double s, double a, double b, const Inputs &in)
	{
		require(positive(s) && positive(a) && positive(b) && positive(in.thickness_cm) &&
		            positive(in.generation_cm3_s) && positive(in.temperature_K),
		        "Model needs positive Suns, rates, W, G and T");
		return voltageLog(s, std::log(a), std::log(b), in);
	}
	double diodeVoltage(double s, double n, double j0, const Inputs &in)
	{
		require(positive(s) && positive(n) && positive(j0) && positive(in.jsc_A_cm2) && positive(in.temperature_K),
		        "Diode needs positive Suns, n, J0, Jsc and T");
		return n * sst::physics::thermalVoltage(in.temperature_K) *
		       logadd(0, std::log(in.jsc_A_cm2) + std::log(s) - std::log(j0));
	}
	Data importSinton(const std::string &path)
	{
		require(path.find('\0') == std::string::npos, "File path contains a NUL character");
		std::ifstream f(Path(std::filesystem::u8path(path)).Native());
		if (!f)
			throw AnalysisError(ErrorCode::InvalidFormat, "Cannot read Sinton file: " + path);
		Data d;
		d.source = path;
		std::string line;
		int si = -1, vi = -1, ji = -1;
		while (std::getline(f, line)) {
			auto fields = split(line);
			int s = -1, v = -1, j = -1;
			for (size_t k = 0; k < fields.size(); ++k) {
				auto c = canonical(fields[k]);
				if (c == "effectivesuns")
					s = int(k);
				else if (c == "suns" && s < 0)
					s = int(k);
				if (c == "correctedvoltagev" || c == "correctedvoltage")
					v = int(k);
				else if ((c == "voltagev" || c == "voltage" || c == "vocv" || c == "voc") && v < 0)
					v = int(k);
				if (c == "jeqacm2" || c == "jeq")
					j = int(k);
			}
			if (s >= 0 && v >= 0) {
				si = s;
				vi = v;
				ji = j;
				d.headers = std::move(fields);
				break;
			}
		}
		if (si < 0)
			throw AnalysisError(ErrorCode::InvalidFormat, "Missing Suns / Voltage column headers: " + path);
		d.sunsColumn = d.headers[si];
		d.voltageColumn = d.headers[vi];
		d.columns.resize(d.headers.size());
		struct Row {
			double s, v, j;
		};
		std::vector<Row> rows;
		while (std::getline(f, line)) {
			if (line.empty() || line == "\r")
				continue;
			auto fields = split(line);
			if (fields.size() < d.headers.size()) {
				++d.rejectedRows;
				continue;
			}
			std::vector<double> values;
			for (size_t k = 0; k < d.headers.size(); ++k)
				values.push_back(number(fields[k]));
			double s = values[si], v = values[vi];
			for (size_t k = 0; k < values.size(); ++k)
				d.columns[k].push_back(values[k]);
			if (!positive(s) || !std::isfinite(v)) {
				++d.rejectedRows;
				continue;
			}
			rows.push_back({s, v, ji >= 0 ? values[ji] : NA});
		}
		std::stable_sort(rows.begin(), rows.end(), [](auto a, auto b) { return a.s < b.s; });
		for (auto r : rows) {
			if (!d.suns.empty() && d.suns.back() == r.s) {
				++d.duplicateRows;
				continue;
			}
			d.suns.push_back(r.s);
			d.voltage_V.push_back(r.v);
			d.jeq_A_cm2.push_back(r.j);
		}
		if (d.suns.size() < 4)
			throw AnalysisError(ErrorCode::InsufficientData,
			                    "Sinton file has fewer than 4 finite positive Suns points");
		return d;
	}
	double temperatureFromName(const std::string &name)
	{
		auto file = std::filesystem::u8path(name).filename().u8string();
		std::string f(file.begin(), file.end());
		for (size_t i = 0; i + 2 < f.size(); ++i)
			if ((f[i] == '_' || f[i] == '-' || f[i] == ' ') && (f[i + 1] == 'T' || f[i + 1] == 't') &&
			    std::isdigit((unsigned char)f[i + 2])) {
				double t = NA;
				auto [p, e] = std::from_chars(f.data() + i + 2, f.data() + f.size(), t);
				(void)p;
				if (e == std::errc{} && t >= 1 && t <= 1500)
					return t;
			}
		return NA;
	}
	double estimateSunsOffset(const std::vector<double> &v)
	{
		if (v.empty())
			return 0;
		const size_t n = std::min(v.size(), std::max<size_t>(5, v.size() / 10));
		double sum = 0;
		size_t cnt = 0;
		for (size_t i = v.size() - n; i < v.size(); ++i)
			if (std::isfinite(v[i])) {
				sum += v[i];
				++cnt;
			}
		return cnt ? sum / double(cnt) : 0;
	}
	ColumnMap defaultMap(size_t columns)
	{
		ColumnMap m;
		m.roles.assign(columns, Role::Ignore);
		if (columns > 0)
			m.roles[0] = Role::Voc;
		if (columns > 1)
			m.roles[1] = Role::Isc;
		return m;
	}
	ColumnMap defaultMap(const std::vector<std::string> &headers)
	{
		ColumnMap m;
		m.roles.assign(headers.size(), Role::Ignore);
		for (size_t k = 0; k < headers.size(); ++k) {
			auto c = canonical(headers[k]);
			if (c == "voc")
				m.roles[k] = Role::Voc;
			else if (c == "suns")
				m.roles[k] = Role::Suns;
			else if (c == "t")
				m.roles[k] = Role::Time;
			else if (c == "isc")
				m.roles[k] = Role::Isc;
			else if (c == "jsc")
				m.roles[k] = Role::Jsc;
		}
		return m;
	}
	Data applyMap(const Data &raw, const ColumnMap &requested)
	{
		Data d = raw;
		d.suns.clear();
		d.voltage_V.clear();
		d.jeq_A_cm2.clear();
		d.isc_A.clear();
		d.time_s.clear();
		d.riseSuns.clear();
		d.riseVoltage_V.clear();
		d.riseTime_s.clear();
		d.rejectedRows = d.duplicateRows = 0;
		ColumnMap map = requested;
		map.roles.resize(raw.columns.size(), Role::Ignore);
		d.map = map;
		auto find = [&](Role r) {
			auto it = std::find(map.roles.begin(), map.roles.end(), r);
			return it == map.roles.end() ? -1 : int(it - map.roles.begin());
		};
		int vi = find(Role::Voc), si = find(Role::Suns), ii = find(Role::Isc), ji = find(Role::Jsc), ti = find(Role::Time);
		require(vi >= 0, "Not available: map one column to Voc [V]");
		require(si >= 0 || ii >= 0 || ji >= 0, "Not available: map a Suns, Isc or Jsc column (illumination)");
		require(ji < 0 || positive(map.area_cm2), "Not available: a Jsc column needs the active area (cm^2)");
		d.sunsFromIsc = si < 0;
		d.voltageColumn = raw.headers[vi];
		const size_t rows = raw.columns.empty() ? 0 : raw.columns.front().size();
		std::vector<double> current(rows, NA);
		double top = 0;
		for (size_t r = 0; r < rows; ++r) {
			if (ii >= 0)
				current[r] = raw.columns[ii][r];
			else if (ji >= 0)
				current[r] = raw.columns[ji][r] * map.area_cm2;
			if (positive(current[r]))
				top = std::max(top, current[r]);
		}
		d.sunsColumn = si >= 0 ? raw.headers[si] : "Isc / max(Isc) (provisional; rescaled by Isc at 1 sun)";
		struct Row {
			double s, v, i, t;
		};
		// Lab flash data: row order in time; subtract the baseline, keep the decay branch only.
		std::vector<size_t> order(rows);
		std::iota(order.begin(), order.end(), size_t(0));
		size_t decayFrom = 0; // position in `order`
		const bool flash = raw.labFormat && si >= 0;
		if (flash) {
			if (ti >= 0)
				std::stable_sort(order.begin(), order.end(),
				                 [&](size_t a, size_t b) { return raw.columns[ti][a] < raw.columns[ti][b]; });
			std::vector<double> inTime;
			for (size_t r : order)
				inTime.push_back(raw.columns[si][r]);
			if (d.useSunsOffset && !std::isfinite(d.sunsOffset))
				d.sunsOffset = estimateSunsOffset(inTime);
			const double off = d.useSunsOffset && std::isfinite(d.sunsOffset) ? d.sunsOffset : 0;
			double best = -std::numeric_limits<double>::infinity();
			for (size_t k = 0; k < order.size(); ++k)
				if (std::isfinite(inTime[k]) && inTime[k] - off > best) {
					best = inTime[k] - off;
					decayFrom = k;
				}
		}
		std::vector<Row> keep;
		for (size_t pos = 0; pos < rows; ++pos) {
			const size_t r = order[pos];
			double v = raw.columns[vi][r];
			double s = si >= 0 ? raw.columns[si][r] : positive(current[r]) && top > 0 ? current[r] / top : NA;
			if (flash && d.useSunsOffset && std::isfinite(d.sunsOffset))
				s -= d.sunsOffset;
			if (flash && pos < decayFrom) {
				if (positive(s) && std::isfinite(v)) {
					d.riseSuns.push_back(s);
					d.riseVoltage_V.push_back(v);
					d.riseTime_s.push_back(ti >= 0 ? raw.columns[ti][r] : NA);
				}
				continue;
			}
			if (!positive(s) || !std::isfinite(v)) {
				++d.rejectedRows;
				continue;
			}
			keep.push_back({s, v, current[r], ti >= 0 ? raw.columns[ti][r] : NA});
		}
		std::stable_sort(keep.begin(), keep.end(), [](auto a, auto b) { return a.s < b.s; });
		for (auto k : keep) {
			if (!d.suns.empty() && d.suns.back() == k.s) {
				++d.duplicateRows;
				continue;
			}
			d.suns.push_back(k.s);
			d.voltage_V.push_back(k.v);
			if (ii >= 0 || ji >= 0)
				d.isc_A.push_back(k.i);
			if (ti >= 0)
				d.time_s.push_back(k.t);
		}
		if (d.suns.size() < 4)
			throw AnalysisError(ErrorCode::InsufficientData, "Fewer than 4 finite positive illumination points");
		return d;
	}
	Data importNumeric(const std::string &path)
	{
		require(path.find('\0') == std::string::npos, "File path contains a NUL character");
		std::ifstream f(Path(std::filesystem::u8path(path)).Native());
		if (!f)
			throw AnalysisError(ErrorCode::InvalidFormat, "Cannot read file: " + path);
		Data d;
		d.source = path;
		d.headerless = true;
		d.suggestedT_K = temperatureFromName(path);
		std::vector<std::vector<double>> rows;
		std::string line;
		size_t cols = 0;
		while (std::getline(f, line)) {
			if (line.find('\t') == std::string::npos) // tab files; also accept blank-separated numbers
				for (char &c : line)
					if (c == ' ')
						c = '\t';
			auto fields = split(line);
			std::vector<double> v;
			for (auto &x : fields)
				v.push_back(number(x));
			if (v.empty() || !std::isfinite(v[0]))
				continue; // blank or text line
			cols = std::max(cols, v.size());
			rows.push_back(std::move(v));
		}
		if (cols < 2 || rows.size() < 4)
			throw AnalysisError(ErrorCode::InvalidFormat,
			                    "Headerless numeric file needs >= 2 columns and >= 4 rows: " + path);
		for (size_t k = 0; k < cols; ++k) {
			d.headers.push_back("col" + std::to_string(k + 1));
			d.columns.emplace_back();
			for (auto &r : rows)
				d.columns[k].push_back(k < r.size() ? r[k] : NA);
		}
		return applyMap(d, defaultMap(cols));
	}
	bool isLabDat(const std::string &path)
	{
		std::string text, error;
		return TextFileIO::Load(Path(std::filesystem::u8path(path)), text, error) &&
		       sst::physics::io::looksLikeLabDat(text);
	}
	Data importLabDat(const std::string &path)
	{
		require(path.find('\0') == std::string::npos, "File path contains a NUL character");
		std::string text, error;
		if (!TextFileIO::Load(Path(std::filesystem::u8path(path)), text, error))
			throw AnalysisError(ErrorCode::InvalidFormat, "Cannot read file: " + error);
		sst::physics::io::LabDat lab;
		try {
			lab = sst::physics::io::parseLabDat(text);
		} catch (const std::invalid_argument &e) {
			throw AnalysisError(ErrorCode::InvalidFormat, e.what());
		}
		Data d;
		d.source = path;
		d.labFormat = d.headerless = true; // headerless = raw columns + role mapping, shared with the numeric import
		for (auto &c : lab.columns) {
			d.headers.push_back(c.name);
			d.columns.push_back(c.values);
		}
		if (auto m = lab.findMeta("Area"))
			if (auto a = sst::physics::io::areaCm2(*m))
				d.suggestedArea_cm2 = *a;
		if (auto m = lab.findMeta("T"))
			if (auto t = sst::physics::io::temperatureK(*m))
				d.suggestedT_K = *t;
		if (auto m = lab.findMeta("Name"))
			d.sampleName = m->text;
		auto map = defaultMap(d.headers);
		map.area_cm2 = std::isfinite(d.suggestedArea_cm2) ? d.suggestedArea_cm2 : 0;
		return applyMap(d, map);
	}
	Fit fitDiodeFixedN(const Data &d, const Inputs &in, size_t b, size_t e, double n)
	{
		checkRange(d, b, e);
		require(positive(in.jsc_A_cm2) && positive(n), "Fixed-A diode fit needs Isc / Jsc and a positive A");
		const double vt = sst::physics::thermalVoltage(in.temperature_K);
		auto sse = [&](double lnj0) {
			double sum = 0;
			for (size_t i = b; i < e; ++i) {
				double r = d.voltage_V[i] - diodeVoltage(d.suns[i], n, std::exp(lnj0), in);
				sum += r * r;
			}
			return sum;
		};
		double x0 = 0;
		for (size_t i = b; i < e; ++i)
			x0 += std::log(in.jsc_A_cm2 * d.suns[i]) - d.voltage_V[i] / (n * vt);
		x0 /= double(e - b);
		// ponytail: ternary search on the unimodal SSE(ln J0); swap for Brent if it ever shows in a profile
		double lo = x0 - 10, hi = x0 + 10;
		for (int it = 0; it < 120; ++it) {
			double m1 = lo + (hi - lo) / 3, m2 = hi - (hi - lo) / 3;
			if (sse(m1) < sse(m2))
				hi = m2;
			else
				lo = m1;
		}
		Fit f;
		f.first = n;
		f.second = std::exp(.5 * (lo + hi));
		f.chi2_V2 = sse(.5 * (lo + hi)) / double(e - b - 1);
		f.converged = positive(f.second);
		f.status = "OK: A fixed to the user value, J0 fitted";
		return f;
	}
	Fit fitRecombination(const Data &d, const Inputs &in, size_t b, size_t e)
	{
		checkRange(d, b, e);
		require(positive(in.thickness_cm) && positive(in.generation_cm3_s),
		        "Enter W (cm) and G at 1 sun (cm^-3 s^-1) for recombination rates");
		const double vt = sst::physics::thermalVoltage(in.temperature_K), gw = in.generation_cm3_s * in.thickness_cm;
		size_t mid = (b + e) / 2;
		double a = gw * d.suns[mid] * std::exp(-d.voltage_V[mid] / vt) * .5;
		double r = gw * d.suns[mid] * std::exp(-d.voltage_V[mid] / (2 * vt)) * .5;
		std::span<const double> x(d.suns.data() + b, e - b), y(d.voltage_V.data() + b, e - b);
		return fromLM(sst::math::fitLM2(x, y, {std::log(a), std::log(r)},
		                                [&](double s, const auto &p) { return voltageLog(s, p[0], p[1], in); }));
	}
	Fit fitDiode(const Data &d, const Inputs &in, size_t b, size_t e)
	{
		checkRange(d, b, e);
		require(positive(in.jsc_A_cm2), "Enter Jsc at 1 sun (A/cm^2) or supply Jeq");
		std::vector<double> logs;
		for (size_t i = b; i < e; ++i)
			logs.push_back(std::log(d.suns[i]));
		std::span<const double> y(d.voltage_V.data() + b, e - b);
		auto line = sst::math::weightedLinearFit(logs, y);
		double n = std::clamp(line.slope / sst::physics::thermalVoltage(in.temperature_K), .1, 10.);
		double logj = std::log(in.jsc_A_cm2) - line.intercept / (n * sst::physics::thermalVoltage(in.temperature_K));
		return fromLM(sst::math::fitLM2(
		    std::span<const double>(d.suns.data() + b, e - b), y, {std::log(n), logj},
		    [&](double s, const auto &p) { return diodeVoltage(s, std::exp(p[0]), std::exp(p[1]), in); }));
	}
	Range autoRange(const Data &d, const Inputs &in)
	{
		validate(in);
		size_t n = d.suns.size(), m = size_t(in.min_points);
		if (n < size_t(in.trim_right) + 2 * m)
			throw AnalysisError(ErrorCode::InsufficientData, "Automatic range needs 2*min_points + trim_right points");
		size_t limit = n - in.trim_right, anchor = limit / 2, base = anchor >= m ? anchor - m : 0;
		auto error = [&](size_t b, size_t e) {
			auto f = positive(in.thickness_cm) && positive(in.generation_cm3_s) ? fitRecombination(d, in, b, e)
			                                                                    : fitDiode(d, in, b, e);
			return f.converged ? f.chi2_V2 : std::numeric_limits<double>::infinity();
		};
		Range r;
		if (error(base, anchor) > in.chi2_max_V2)
			throw AnalysisError(ErrorCode::NoAcceptableRange,
			                    "Middle anchor does not meet chi2 maximum; inspect data or choose manual range");
		// shortcut: bisection assumes contiguous noisy tails; use manual bounds for multiple good islands.
		size_t good = anchor, bad = limit + 1;
		while (bad - good > 1) {
			size_t mid = good + (bad - good) / 2;
			++r.upper_steps;
			if (error(base, mid) <= in.chi2_max_V2)
				good = mid;
			else
				bad = mid;
		}
		r.end = good;
		size_t fail = 0, pass = base;
		if (error(0, r.end) <= in.chi2_max_V2)
			pass = 0;
		else
			while (pass - fail > 1) {
				size_t mid = fail + (pass - fail) / 2;
				++r.lower_steps;
				if (error(mid, r.end) <= in.chi2_max_V2)
					pass = mid;
				else
					fail = mid;
			}
		r.begin = pass;
		r.chi2_V2 = error(r.begin, r.end);
		return r;
	}
	Result analyze(const Data &source, const Inputs &original)
	{
		validate(original);
		require(source.suns.size() == source.voltage_V.size() && source.suns.size() >= 4,
		        "Need matching Suns / voltage arrays with >=4 points");
		require(source.jeq_A_cm2.empty() || source.jeq_A_cm2.size() == source.suns.size(),
		        "Jeq must be empty or match the Suns column length");
		require(source.isc_A.empty() || source.isc_A.size() == source.suns.size(),
		        "Isc must match the Suns column length");
		Inputs in = original;
		Result r;
		std::vector<double> js;
		if (source.jeq_A_cm2.size() == source.suns.size())
			for (size_t i = 0; i < source.suns.size(); ++i)
				if (std::isfinite(source.jeq_A_cm2[i]) && std::abs(1 - source.suns[i]) > .05) {
					double j = source.jeq_A_cm2[i] / (1 - source.suns[i]);
					if (positive(j))
						js.push_back(j);
				}
		if (!js.empty()) {
			std::sort(js.begin(), js.end());
			r.file_jsc_A_cm2 = js[js.size() / 2];
		}
		r.isc = resolveIsc(source, in, &r.file_jsc_A_cm2);
		Data local = source; // Suns of an Isc-only file are rescaled by the chosen Isc at 1 sun
		if (source.sunsFromIsc) {
			require(positive(r.isc.isc_A),
			        r.isc.reason.empty() ? "Not available: Isc at 1 sun is required for Suns = Isc / Isc(1 sun)"
			                             : r.isc.reason + " (needed for Suns = Isc / Isc(1 sun))");
			for (size_t i = 0; i < local.suns.size(); ++i)
				local.suns[i] = source.isc_A[i] / r.isc.isc_A;
		}
		const Data &d = local;
		r.suns = d.suns;
		for (size_t i = 0; i < d.suns.size(); ++i)
			require(positive(d.suns[i]) && std::isfinite(d.voltage_V[i]) && (i == 0 || d.suns[i] > d.suns[i - 1]),
			        "Suns must be finite, positive, strictly increasing; voltage finite");
		in.jsc_A_cm2 = positive(r.isc.jsc_A_cm2) ? r.isc.jsc_A_cm2 : 0;
		if (in.generation_from_jsc) {
			in.generation_cm3_s = 0;
			if (positive(in.jsc_A_cm2) && positive(in.thickness_cm))
				in.generation_cm3_s = in.jsc_A_cm2 / (sst::physics::q * in.thickness_cm);
		}
		r.generation_used_cm3_s = positive(in.generation_cm3_s) ? in.generation_cm3_s : NA;
		r.jsc_A_cm2 = in.jsc_A_cm2;
		r.range.end = d.suns.size();
		if (in.use_threshold) {
			double lower = std::max(in.lower_suns, in.suns_threshold);
			r.range.begin = std::upper_bound(d.suns.begin(), d.suns.end(), lower) - d.suns.begin();
			r.range.end = in.upper_suns > 0
			                  ? std::upper_bound(d.suns.begin(), d.suns.end(), in.upper_suns) - d.suns.begin()
			                  : d.suns.size();
			checkRange(d, r.range.begin, r.range.end);
		} else if (in.automatic)
			r.range = autoRange(d, in);
		else {
			r.range.begin = std::lower_bound(d.suns.begin(), d.suns.end(), in.lower_suns) - d.suns.begin();
			r.range.end = std::upper_bound(d.suns.begin(), d.suns.end(), in.upper_suns) - d.suns.begin();
			checkRange(d, r.range.begin, r.range.end);
		}
		auto b = r.range.begin, e = r.range.end;
		if (positive(in.thickness_cm) && positive(in.generation_cm3_s))
			r.recombination = fitRecombination(d, in, b, e);
		else
			r.recombinationReason = in.generation_from_jsc
			                            ? "Not available: G = Jsc/(q W) needs the chosen Jsc and absorber W"
			                            : "Not available: enter absorber W and generation G at 1 sun";
		if (positive(in.jsc_A_cm2))
			r.diode = fitDiode(d, in, b, e);
		r.n_fitted = r.diode.first;
		if (in.use_user_ideality) {
			if (positive(in.ideality) && positive(in.jsc_A_cm2)) {
				r.diodeUsed = fitDiodeFixedN(d, in, b, e, in.ideality);
				r.ideality_source = "user A";
			} else {
				r.diodeUsed.status = "Not available: type ideality A and choose an Isc source";
				r.ideality_source = r.diodeUsed.status;
			}
		} else if (r.diode.converged) {
			r.diodeUsed = r.diode;
			r.ideality_source = "fitted n";
		}
		r.range.chi2_V2 = std::isfinite(r.recombination.chi2_V2) ? r.recombination.chi2_V2 : r.diode.chi2_V2;
		size_t n = d.suns.size();
		r.fitted_V.resize(n, NA);
		r.diode_V.resize(n, NA);
		r.residual_V.resize(n, NA);
		r.ideality.resize(n);
		r.pseudo_A_cm2.resize(n, NA);
		double sum = 0;
		size_t count = 0;
		for (size_t i = 0; i < n; ++i) {
			if (r.recombination.converged)
				r.fitted_V[i] = recombinationVoltage(d.suns[i], r.recombination.first, r.recombination.second, in);
			if (r.diodeUsed.converged)
				r.diode_V[i] = diodeVoltage(d.suns[i], r.diodeUsed.first, r.diodeUsed.second, in);
			r.residual_V[i] = d.voltage_V[i] - (r.recombination.converged ? r.fitted_V[i] : r.diode_V[i]);
			if (positive(in.jsc_A_cm2))
				r.pseudo_A_cm2[i] = in.jsc_A_cm2 * (1 - d.suns[i]);
			size_t l = i == 0 ? 0 : i == n - 1 ? n - 3 : i - 1;
			double derivative = 0, x = std::log(d.suns[i]);
			for (size_t j = l; j < l + 3; ++j) {
				size_t k = l + (j - l + 1) % 3, h = l + (j - l + 2) % 3;
				double xj = std::log(d.suns[j]), xk = std::log(d.suns[k]), xh = std::log(d.suns[h]);
				derivative += d.voltage_V[j] * (2 * x - xk - xh) / ((xj - xk) * (xj - xh));
			}
			r.ideality[i] = derivative / sst::physics::thermalVoltage(in.temperature_K);
			if (d.jeq_A_cm2.size() == n && std::isfinite(d.jeq_A_cm2[i]) && std::isfinite(r.pseudo_A_cm2[i])) {
				double delta = r.pseudo_A_cm2[i] - d.jeq_A_cm2[i];
				sum += delta * delta;
				++count;
			}
		}
		if (count)
			r.jeq_rms_A_cm2 = std::sqrt(sum / count);
		r.voc_1sun_V = interpolate(d, 1.);
		if (positive(in.jsc_A_cm2) && positive(r.voc_1sun_V)) {
			double maxp = 0, prevV = 0, prevJ = in.jsc_A_cm2;
			auto segment = [&](double v, double j) {
				if (v <= prevV)
					return;
				double slope = (j - prevJ) / (v - prevV), intercept = prevJ - slope * prevV;
				maxp = std::max({maxp, v * j, prevV * prevJ});
				if (slope < 0) {
					double vm = -intercept / (2 * slope);
					if (vm > prevV && vm < v)
						maxp = std::max(maxp, vm * (intercept + slope * vm));
				}
				prevV = v;
				prevJ = j;
			};
			for (size_t i = 0; i < n && d.suns[i] < 1; ++i)
				if (d.voltage_V[i] > 0)
					segment(d.voltage_V[i], r.pseudo_A_cm2[i]);
			segment(r.voc_1sun_V, 0);
			r.pmax_W_cm2 = maxp;
			r.pff = maxp / (r.voc_1sun_V * in.jsc_A_cm2);
			r.efficiency = maxp / .1;
		} else
			r.pseudoReason =
			    "Not available: positive Jsc and measured range bracketing 1 sun required (no extrapolation)";
		auto &a = r.advanced;
		if (r.recombination.converged && positive(in.bandgap_eV) && positive(in.barrier_eV)) {
			double total = r.recombination.first, ri = in.ri0_cm2_s;
			if (!positive(ri) && positive(in.activation_eV) && in.bandgap_eV != in.barrier_eV)
				ri = total * (in.bandgap_eV - in.activation_eV) / (in.bandgap_eV - in.barrier_eV);
			if (positive(ri) && ri < total) {
				a.ri0_cm2_s = ri;
				a.rb0_cm2_s = total - ri;
				a.activation_eV = (ri * in.barrier_eV + a.rb0_cm2_s * in.bandgap_eV) / total;
				if (positive(in.nv_cm3))
					a.sh_cm_s =
					    ri / in.nv_cm3 * std::exp(in.barrier_eV / sst::physics::thermalVoltage(in.temperature_K));
				if (positive(in.nc_cm3) && positive(in.nv_cm3) && positive(in.na_cm3))
					a.tau_e_s = in.thickness_cm * in.nc_cm3 * in.nv_cm3 *
					            std::exp(-in.bandgap_eV / sst::physics::thermalVoltage(in.temperature_K)) /
					            (a.rb0_cm2_s * in.na_cm3);
				a.reason = "S_h needs Nv; tau_e needs Nc, Nv and Na. Split uses independent Ri0 or activation energy.";
			} else
				a.reason = "Not available: phi_b0 and Eg alone cannot split Ri0+Rb0; supply independent Ea between "
				           "phi_b0 and Eg, or 0 < Ri0 < total";
		} else
			a.reason = "Not available: converged rates, Eg and phi_b0 required; split also needs independent Ea or Ri0";
		for (double *v : {&a.sh_cm_s, &a.tau_e_s})
			if (!positive(*v))
				*v = NA;
		r.status = r.recombination.converged ? "OK"
		           : r.diode.converged       ? "Diode only: " + (r.recombinationReason.empty() ? r.recombination.status
		                                                                                       : r.recombinationReason)
		                                     : "Fit failed";
		return r;
	}
} // namespace SST::Prototypes::SunsVocLab
