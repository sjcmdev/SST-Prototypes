#include "Domain/Analysis.hpp"
#include "IO/Workflow.hpp"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <gtest/gtest.h>
#include <iostream>
#include <sst/physics/constants.hpp>

namespace sv = SST::Prototypes::SunsVocLab;
namespace fs = std::filesystem;
namespace {
	fs::path scratch(const std::string &name, const std::string &text)
	{
		static const auto dir = [] {
			auto d = fs::temp_directory_path() / ("SunsVocIsc-" + std::to_string(std::rand()));
			fs::create_directories(d);
			return d;
		}();
		auto p = dir / name;
		std::ofstream(p, std::ios::binary) << text;
		return p;
	}
	std::string table(int rows, bool third)
	{
		std::string t = "\r\n"; // blank first line, no header
		for (int i = 0; i < rows; ++i) {
			double isc = 2e-6 * std::pow(10., 5. * i / (rows - 1));
			double voc = .5 + .1 * std::log10(isc / 2e-6) * .6;
			t += std::to_string(voc) + "\t" + std::to_string(isc * 1e0) + (third ? "\t0.0 \r\n" : "\r\n");
		}
		return t;
	}
	sv::Data synthetic(double k, size_t n = 60)
	{
		sv::Data d;
		for (size_t i = 0; i < n; ++i) {
			double s = std::pow(10., -3 + 3.5 * double(i) / double(n - 1));
			d.suns.push_back(s);
			d.isc_A.push_back(k * s);
			d.voltage_V.push_back(.4 + .06 * std::log10(s));
		}
		return d;
	}
} // namespace
TEST(SunsVocImport, HeaderlessTwoAndThreeColumnsWithMappingAndTemperature)
{
	auto p3 = scratch("S1_T297_IV.dat", table(40, true));
	auto d = sv::importNumeric(p3.string());
	EXPECT_TRUE(d.headerless);
	ASSERT_EQ(d.columns.size(), 3u);
	EXPECT_EQ(d.map.roles, (std::vector<sv::Role>{sv::Role::Voc, sv::Role::Isc, sv::Role::Ignore}));
	EXPECT_EQ(d.suns.size(), 40u);
	EXPECT_TRUE(d.sunsFromIsc);
	EXPECT_NEAR(d.suns.back(), 1., 1e-12); // provisional Isc / max Isc
	EXPECT_DOUBLE_EQ(d.suggestedT_K, 297);
	auto p2 = scratch("S2_nameWithoutT.dat", table(40, false));
	auto d2 = sv::importNumeric(p2.string());
	ASSERT_EQ(d2.columns.size(), 2u);
	EXPECT_TRUE(std::isnan(d2.suggestedT_K));
	// remap column 2 as Suns: no longer provisional
	auto m = d.map;
	m.roles = {sv::Role::Voc, sv::Role::Suns, sv::Role::Ignore};
	auto e = sv::applyMap(d, m);
	EXPECT_FALSE(e.sunsFromIsc);
	EXPECT_TRUE(e.isc_A.empty());
	EXPECT_NEAR(e.suns.back(), 1e-6 * 0 + 2e-6 * 1e5, 1e-3);
	// Jsc needs area, Voc is required
	m.roles = {sv::Role::Voc, sv::Role::Jsc, sv::Role::Ignore};
	EXPECT_THROW(sv::applyMap(d, m), sv::AnalysisError);
	m.area_cm2 = 0.5;
	EXPECT_NEAR(sv::applyMap(d, m).isc_A.back(), .5 * d.columns[1].back(), 1e-12);
	m.roles = {sv::Role::Ignore, sv::Role::Isc, sv::Role::Ignore};
	EXPECT_THROW(sv::applyMap(d, m), sv::AnalysisError);
	EXPECT_DOUBLE_EQ(sv::temperatureFromName("D:/x/B2_005_IV_SunsVoc_T297.dat"), 297);
}
TEST(SunsVocImport, SintonStillImportsAndPreviewFallsBackToNumeric)
{
	std::string sinton = "Suns\tVoltage_V\tJeq\n";
	for (int i = 0; i < 10; ++i)
		sinton += std::to_string(.01 * (i + 1)) + "\t" + std::to_string(.5 + .02 * i) + "\t0.01\n";
	auto d = sv::importSinton(scratch("sinton.tsv", sinton).string());
	EXPECT_FALSE(d.headerless);
	EXPECT_EQ(d.suns.size(), 10u);
	EXPECT_TRUE(d.isc_A.empty());
	EXPECT_FALSE(d.sunsFromIsc);
	EXPECT_THROW(sv::importSinton(scratch("lab.dat", table(10, true)).string()), sv::AnalysisError);
}
TEST(SunsVocIsc, FitTypedAndSpectrumSources)
{
	auto d = synthetic(.02);
	sv::Inputs in;
	in.area_cm2 = 2;
	in.isc_source = sv::IscSource::Fit;
	auto r = sv::resolveIsc(d, in);
	EXPECT_NEAR(r.isc_A, .02, 1e-15);
	EXPECT_NEAR(r.sigma_A, 0, 1e-12);
	EXPECT_NEAR(r.jsc_A_cm2, .01, 1e-15);
	EXPECT_EQ(r.source, "fit Isc = k*Suns");
	in.suns_level = 2;
	EXPECT_NEAR(sv::resolveIsc(d, in).isc_A, .04, 1e-15);
	// noisy: slope within its own uncertainty
	auto noisy = d;
	for (size_t i = 0; i < noisy.isc_A.size(); ++i)
		noisy.isc_A[i] *= 1 + .01 * ((i % 2) ? 1 : -1);
	in.suns_level = 1;
	auto rn = sv::resolveIsc(noisy, in);
	EXPECT_GT(rn.sigma_A, 0);
	EXPECT_NEAR(rn.isc_A, .02, 5 * rn.sigma_A);
	// Isc-only file: Fit is not available, with a reason
	auto provisional = d;
	provisional.sunsFromIsc = true;
	auto rp = sv::resolveIsc(provisional, in);
	EXPECT_TRUE(std::isnan(rp.isc_A));
	EXPECT_NE(rp.reason.find("Not available"), std::string::npos);
	// typed
	in.isc_source = sv::IscSource::Manual;
	EXPECT_NE(sv::resolveIsc(d, in).reason.find("Not available"), std::string::npos);
	in.isc_A = .123;
	EXPECT_DOUBLE_EQ(sv::resolveIsc(d, in).isc_A, .123);
	EXPECT_DOUBLE_EQ(sv::resolveIsc(d, in).jsc_A_cm2, .123 / 2);
	in.area_cm2 = 0;
	EXPECT_NE(sv::resolveIsc(d, in).reason.find("area"), std::string::npos);
	// spectrum x EQE: one 100 W/m2 bin at 500 nm, EQE 0.8, area 2 cm2
	auto spectrum = sv::parseSpectrum("> comment\n500\t100\n600\t0\n", "synthetic");
	const double photons = 100 * 500e-9 / (6.62607015e-34 * 299792458.0);
	const double expected = sst::physics::q * photons * .8 * 2e-4;
	EXPECT_NEAR(sv::iscFromSpectrum(spectrum, {400, 700}, {.8, .8}, 2) / expected, 1, 1e-12);
	// percent EQE is detected
	auto rows = sv::parseEqe("300\t80\n900\t90\n");
	EXPECT_NEAR(rows[0].second, .8, 1e-15);
	// shipped AM1.5G and AM0 spectra, EQE = 1: current density in a physical window
	in.isc_source = sv::IscSource::Spectrum;
	in.area_cm2 = 1;
	in.eqe_nm = {250, 5000};
	in.eqe = {1, 1};
	auto am15 = sv::resolveIsc(d, in), am0 = (in.spectrum = sv::SpectrumKind::AM0, sv::resolveIsc(d, in));
	ASSERT_TRUE(std::isfinite(am15.isc_A)) << am15.reason;
	ASSERT_TRUE(std::isfinite(am0.isc_A)) << am0.reason;
	EXPECT_GT(am15.isc_A, .05);
	EXPECT_LT(am15.isc_A, .25);
	EXPECT_GT(am0.isc_A, am15.isc_A);
	EXPECT_EQ(am15.source, "spectrum AM1.5G x EQE");
}
TEST(SunsVocIsc, UserIdealityIsUsedAndFittedNKept)
{
	sv::Inputs in;
	in.jsc_A_cm2 = .03;
	sv::Data d;
	for (int i = 0; i < 40; ++i) {
		double s = std::pow(10., -3 + 3.2 * i / 39);
		d.suns.push_back(s);
		d.voltage_V.push_back(sv::diodeVoltage(s, 1.45, 2e-10, in));
	}
	auto free = sv::analyze(d, in);
	EXPECT_NEAR(free.diodeUsed.first, 1.45, 1e-5);
	EXPECT_EQ(free.ideality_source, "fitted n");
	in.use_user_ideality = true;
	in.ideality = 1.45;
	auto exact = sv::analyze(d, in);
	EXPECT_DOUBLE_EQ(exact.diodeUsed.first, 1.45);
	EXPECT_NEAR(exact.diodeUsed.second / 2e-10, 1, 1e-3);
	EXPECT_EQ(exact.ideality_source, "user A");
	in.ideality = 1.2;
	auto other = sv::analyze(d, in);
	EXPECT_DOUBLE_EQ(other.diodeUsed.first, 1.2);
	EXPECT_NEAR(other.n_fitted, 1.45, 1e-5); // fitted n kept for comparison
	EXPECT_NE(other.diodeUsed.second, other.diode.second);
	EXPECT_GT(other.diodeUsed.chi2_V2, exact.diodeUsed.chi2_V2);
	in.ideality = 0;
	auto missing = sv::analyze(d, in);
	EXPECT_FALSE(missing.diodeUsed.converged);
	EXPECT_NE(missing.ideality_source.find("Not available"), std::string::npos);
}
TEST(SunsVocLab2026, RecombinationAndPseudoJvOnBothFiles)
{
	for (const char *name : {"B2_005_IV_SunsVoc_T297.dat", "B3_003_IV_SunsVoc_T297.dat"}) {
		auto raw = sv::importNumeric((fs::path(SUNSVOC_LAB2026) / name).string());
		ASSERT_TRUE(raw.sunsFromIsc) << name;
		EXPECT_DOUBLE_EQ(raw.suggestedT_K, 297);
		sv::Inputs in;
		in.temperature_K = 297;
		in.area_cm2 = 1; // ASSUMPTION for the numbers: Isc [A] == Jsc [A/cm2]
		in.isc_source = sv::IscSource::Manual;
		in.isc_A = .1; // ASSUMPTION: Isc at the 1 sun reference (meaning of column 2 is not confirmed)
		in.thickness_cm = 2e-4;
		in.generation_from_jsc = true;
		in.use_user_ideality = true;
		in.ideality = 1.5;
		in.chi2_max_V2 = 1e-3;
		auto r = sv::analyze(raw, in);
		std::cout << name << ": N=" << raw.suns.size() << " range=[" << r.suns[r.range.begin] << ", "
		          << r.suns[r.range.end - 1] << "] Suns, Isc=" << r.isc.isc_A << " A\n  recombination ok="
		          << r.recombination.converged << " Ri0+Rb0=" << r.recombination.first
		          << " Rd0=" << r.recombination.second << " chi2=" << r.recombination.chi2_V2 << " (" << r.status
		          << ")\n  n fitted=" << r.n_fitted << " A used=" << r.diodeUsed.first << " J0=" << r.diodeUsed.second
		          << "\n  Voc(1 sun)=" << r.voc_1sun_V << " pFF=" << r.pff << " pEta=" << r.efficiency * 100
		          << "% Pmax=" << r.pmax_W_cm2 << " W/cm2 m(V) min/max=" << *std::min_element(r.ideality.begin(), r.ideality.end())
		          << "/" << *std::max_element(r.ideality.begin(), r.ideality.end()) << "\n";
		EXPECT_DOUBLE_EQ(r.isc.isc_A, .1);
		EXPECT_EQ(r.suns.size(), raw.suns.size());
		EXPECT_TRUE(r.diodeUsed.converged);
		EXPECT_DOUBLE_EQ(r.diodeUsed.first, 1.5);
		EXPECT_TRUE(r.recombination.converged) << r.recombination.status << r.recombinationReason;
		EXPECT_NEAR(r.generation_used_cm3_s, .1 / (sst::physics::q * 2e-4), 1e-3 * r.generation_used_cm3_s);
		EXPECT_TRUE(std::isfinite(r.pff) && r.pff > 0 && r.pff < 1) << r.pseudoReason;
		EXPECT_TRUE(std::isfinite(r.efficiency));
		// without Isc the Isc-only file is analysable only with a clear reason
		sv::Inputs none;
		none.chi2_max_V2 = 1e-3;
		EXPECT_THROW(sv::analyze(raw, none), sv::AnalysisError);
	}
}
