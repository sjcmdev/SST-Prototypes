#include "Domain/Analysis.hpp"
#include "Core/Utils/Path.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <fstream>
#include <numeric>
#include <sst/math/linear_fit.hpp>
#include <sst/math/lm2.hpp>
#include <sst/physics/constants.hpp>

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
		                 in.bandgap_eV, in.barrier_eV, in.nv_cm3, in.nc_cm3, in.na_cm3, in.activation_eV, in.ri0_cm2_s})
			require(std::isfinite(v) && v >= 0, "Physical inputs must be finite and nonnegative; zero means missing");
		if (!in.automatic)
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
	Result analyze(const Data &d, const Inputs &original)
	{
		validate(original);
		require(d.suns.size() == d.voltage_V.size() && d.suns.size() >= 4,
		        "Need matching Suns / voltage arrays with >=4 points");
		require(d.jeq_A_cm2.empty() || d.jeq_A_cm2.size() == d.suns.size(),
		        "Jeq must be empty or match the Suns column length");
		for (size_t i = 0; i < d.suns.size(); ++i)
			require(positive(d.suns[i]) && std::isfinite(d.voltage_V[i]) && (i == 0 || d.suns[i] > d.suns[i - 1]),
			        "Suns must be finite, positive, strictly increasing; voltage finite");
		Inputs in = original;
		Result r;
		std::vector<double> js;
		if (d.jeq_A_cm2.size() == d.suns.size())
			for (size_t i = 0; i < d.suns.size(); ++i)
				if (std::isfinite(d.jeq_A_cm2[i]) && std::abs(1 - d.suns[i]) > .05) {
					double j = d.jeq_A_cm2[i] / (1 - d.suns[i]);
					if (positive(j))
						js.push_back(j);
				}
		if (!js.empty()) {
			std::sort(js.begin(), js.end());
			r.file_jsc_A_cm2 = js[js.size() / 2];
		}
		if (!positive(in.jsc_A_cm2) && positive(r.file_jsc_A_cm2))
			in.jsc_A_cm2 = r.file_jsc_A_cm2;
		r.jsc_A_cm2 = in.jsc_A_cm2;
		r.range.end = d.suns.size();
		if (in.automatic)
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
			r.recombinationReason = "Not available: enter absorber W and generation G at 1 sun";
		if (positive(in.jsc_A_cm2))
			r.diode = fitDiode(d, in, b, e);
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
			if (r.diode.converged)
				r.diode_V[i] = diodeVoltage(d.suns[i], r.diode.first, r.diode.second, in);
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
