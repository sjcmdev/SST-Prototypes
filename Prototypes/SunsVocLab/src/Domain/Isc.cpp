#include "Core/IO/TextFileIO.hpp"
#include "Core/Platform/ProcessRunner.hpp"
#include "Domain/Analysis.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <sstream>
#include <sst/physics/constants.hpp>

#ifndef SST_SUNSVOC_SPECTRA_DIR
#define SST_SUNSVOC_SPECTRA_DIR ""
#endif

namespace SST::Prototypes::SunsVocLab {
	namespace {
		constexpr double c_light = 299792458.0;
		bool positive(double x)
		{
			return std::isfinite(x) && x > 0;
		}
		// Splits a line on tabs / spaces / ';' / ','; true only if every field is a number.
		bool numericLine(const std::string &line, std::vector<double> &out)
		{
			out.clear();
			std::string t = line;
			for (char &c : t)
				if (c == ';' || c == ',' || c == '\t' || c == '\r')
					c = ' ';
			std::istringstream in(t);
			std::string f;
			while (in >> f) {
				double v = NA;
				auto [p, e] = std::from_chars(f.data() + (f[0] == '+'), f.data() + f.size(), v);
				if (e != std::errc{} || p != f.data() + f.size() || !std::isfinite(v))
					return false;
				out.push_back(v);
			}
			return !out.empty();
		}
		std::filesystem::path spectraDir()
		{
			if (auto exe = SST::Platform::CurrentExecutablePath()) {
				auto local = exe.Value().parent_path().Native() / "spectra";
				if (std::filesystem::exists(local))
					return local;
			}
			return std::filesystem::path(SST_SUNSVOC_SPECTRA_DIR);
		}
		double interp(const std::vector<double> &x, const std::vector<double> &y, double v)
		{
			if (v < x.front() || v > x.back())
				return 0;
			auto it = std::lower_bound(x.begin(), x.end(), v);
			size_t i = size_t(it - x.begin());
			if (i == 0 || *it == v)
				return y[i];
			double t = (v - x[i - 1]) / (x[i] - x[i - 1]);
			return y[i - 1] + t * (y[i] - y[i - 1]);
		}
	} // namespace
	Spectrum parseSpectrum(const std::string &text, const std::string &name)
	{
		Spectrum s;
		s.name = name;
		std::istringstream in(text);
		std::string line;
		std::vector<double> v;
		while (std::getline(in, line))
			if (!line.empty() && line[0] != '>' && numericLine(line, v) && v.size() >= 2 && v[0] > 0 && v[1] >= 0) {
				s.nm.push_back(v[0]);
				s.power_W_m2.push_back(v[1]);
			}
		if (s.nm.size() < 2 || !std::is_sorted(s.nm.begin(), s.nm.end()))
			throw AnalysisError(ErrorCode::InvalidFormat, "Spectrum needs >= 2 ascending (nm, W/m2) rows: " + name);
		return s;
	}
	Spectrum loadSpectrum(SpectrumKind kind)
	{
		// SCAPS-format spectra shared in SST-Physics/data/spectra (AM1.5G normalised to 1000 W/m2, AM0 = 1360.4 W/m2).
		const char *file = kind == SpectrumKind::AM0 ? "AM0.spe" : "AM1_5G.spe";
		auto path = spectraDir() / file;
		std::string text, error;
		if (!TextFileIO::Load(path, text, error))
			throw AnalysisError(ErrorCode::InvalidFormat, "Spectrum file not found: " + path.string());
		return parseSpectrum(text, kind == SpectrumKind::AM0 ? "AM0" : "AM1.5G");
	}
	std::vector<std::pair<double, double>> parseEqe(const std::string &text)
	{
		std::vector<std::pair<double, double>> rows;
		std::istringstream in(text);
		std::string line;
		std::vector<double> v;
		while (std::getline(in, line))
			if (numericLine(line, v) && v.size() >= 2 && v[0] > 0 && v[1] >= 0)
				rows.push_back({v[0], v[1]});
		if (rows.size() < 2)
			throw AnalysisError(ErrorCode::InvalidFormat, "EQE file needs >= 2 rows of wavelength [nm], EQE");
		std::sort(rows.begin(), rows.end());
		double top = 0;
		for (auto &r : rows)
			top = std::max(top, r.second);
		if (top > 1.5) // percent
			for (auto &r : rows)
				r.second /= 100;
		return rows;
	}
	double iscFromSpectrum(const Spectrum &s, const std::vector<double> &nm, const std::vector<double> &eqe,
	                       double area_cm2)
	{
		if (nm.size() < 2 || nm.size() != eqe.size() || !positive(area_cm2))
			return NA;
		double sum = 0; // A/m2 = q * sum(EQE * P * lambda / (h c))
		for (size_t i = 0; i < s.nm.size(); ++i)
			sum += interp(nm, eqe, s.nm[i]) * s.power_W_m2[i] * s.nm[i] * 1e-9 / (sst::physics::h * c_light);
		return sst::physics::q * sum * area_cm2 * 1e-4;
	}
	IscInfo resolveIsc(const Data &d, const Inputs &in, double *medianJsc)
	{
		IscInfo r;
		double jsc = NA;
		auto typedJsc = [&](const char *label, double value) {
			jsc = value;
			r.source = label;
			if (positive(in.area_cm2))
				r.isc_A = jsc * in.area_cm2;
		};
		switch (in.isc_source) {
		case IscSource::Auto:
			if (positive(in.jsc_A_cm2))
				typedJsc("typed Jsc", in.jsc_A_cm2);
			else if (medianJsc && positive(*medianJsc))
				typedJsc("median Jeq/(1-Suns) from file", *medianJsc);
			else
				r.reason = "Not available: type Isc / Jsc, or choose Fit or Spectrum + EQE as the Isc source";
			break;
		case IscSource::Manual:
			if (positive(in.isc_A)) {
				r.isc_A = in.isc_A;
				r.source = "typed Isc";
			} else if (positive(in.jsc_A_cm2))
				typedJsc("typed Jsc", in.jsc_A_cm2);
			else
				r.reason = "Not available: typed Isc is empty";
			break;
		case IscSource::Fit: {
			double sxy = 0, sxx = 0;
			size_t n = 0;
			const bool pairs = !d.sunsFromIsc && d.isc_A.size() == d.suns.size() && !d.isc_A.empty();
			auto point = [&](size_t i, double &x, double &y) {
				if (pairs) { // Isc = k * Suns through the origin
					x = d.suns[i];
					y = d.isc_A[i];
					return positive(x) && positive(y);
				}
				x = 1 - d.suns[i]; // Jeq = Jsc * (1 - Suns), away from 1 sun
				y = i < d.jeq_A_cm2.size() ? d.jeq_A_cm2[i] : NA;
				return std::isfinite(y) && std::abs(x) > .05;
			};
			double x, y;
			for (size_t i = 0; i < d.suns.size(); ++i)
				if (point(i, x, y)) {
					sxy += x * y;
					sxx += x * x;
					++n;
				}
			if (n < 3 || !(sxx > 0) || !(sxy > 0)) {
				r.reason = "Not available: Fit needs Isc and Suns columns (or Jeq) with a positive slope; with Isc only "
				           "(Suns derived from Isc) type Isc or use Spectrum + EQE";
				break;
			}
			const double k = sxy / sxx;
			double ss = 0;
			for (size_t i = 0; i < d.suns.size(); ++i)
				if (point(i, x, y))
					ss += (y - k * x) * (y - k * x);
			const double sigma = std::sqrt(ss / double(n - 1) / sxx);
			if (pairs) {
				r.isc_A = k * in.suns_level;
				r.sigma_A = sigma * in.suns_level;
				r.source = "fit Isc = k*Suns";
			} else {
				typedJsc("fit Jeq = Jsc*(1-Suns)", k);
				r.sigma_A = positive(in.area_cm2) ? sigma * in.area_cm2 : NA;
			}
			break;
		}
		case IscSource::Spectrum:
			try {
				if (in.eqe_nm.size() < 2)
					r.reason = "Not available: import an EQE file (wavelength [nm], EQE)";
				else if (!positive(in.area_cm2))
					r.reason = "Not available: Isc from spectrum needs the active area";
				else {
					r.isc_A = iscFromSpectrum(loadSpectrum(in.spectrum), in.eqe_nm, in.eqe, in.area_cm2) * in.suns_level;
					r.source = in.spectrum == SpectrumKind::AM0 ? "spectrum AM0 x EQE" : "spectrum AM1.5G x EQE";
				}
			} catch (const std::exception &e) {
				r.reason = std::string("Not available: ") + e.what();
			}
			break;
		}
		if (!positive(jsc) && positive(r.isc_A) && positive(in.area_cm2))
			jsc = r.isc_A / in.area_cm2;
		if (positive(jsc))
			r.jsc_A_cm2 = jsc;
		else if (positive(r.isc_A) && r.reason.empty())
			r.reason = "Not available: Jsc needs the active area to convert Isc [A]";
		if (!positive(r.isc_A) && !positive(r.jsc_A_cm2) && r.reason.empty())
			r.reason = "Not available: Isc could not be determined";
		return r;
	}
} // namespace SST::Prototypes::SunsVocLab
