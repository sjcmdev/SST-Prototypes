#include "Domain/Analysis.hpp"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <gtest/gtest.h>
#include <iostream>
#include <sst/physics/constants.hpp>

namespace sv = SST::Prototypes::SunsVocLab;
namespace fs = std::filesystem;
namespace {
	std::string cell(int i)
	{
		return (fs::path(SUNSVOC_LABDAT) / ("SunVOC_295K_2_Cell_" + std::to_string(i) + ".dat")).string();
	}
	sv::Inputs inputsFor(const sv::Data &d)
	{
		sv::Inputs in;
		in.temperature_K = d.suggestedT_K;
		in.area_cm2 = d.suggestedArea_cm2;
		in.isc_source = sv::IscSource::Manual;
		in.isc_A = .02 * in.area_cm2; // ASSUMPTION for the numbers: Jsc = 20 mA/cm2 (not in the file)
		in.thickness_cm = 2e-4;       // ASSUMPTION: absorber W = 2 um
		in.generation_from_jsc = true;
		in.use_threshold = true;
		in.suns_threshold = sv::kDefaultSunsThreshold;
		in.chi2_max_V2 = 1e-3;
		return in;
	}
} // namespace

TEST(SunsVocLabDat, DetectionAndImportOfThreeCells)
{
	EXPECT_FALSE(sv::isLabDat((fs::path(SUNSVOC_LAB2026) / "B2_005_IV_SunsVoc_T297.dat").string()));
	for (int i = 1; i <= 3; ++i) {
		ASSERT_TRUE(sv::isLabDat(cell(i)));
		auto d = sv::importLabDat(cell(i));
		EXPECT_TRUE(d.labFormat);
		EXPECT_FALSE(d.sunsFromIsc); // SunS is a measured column
		EXPECT_EQ(d.headers, (std::vector<std::string>{"t", "VOC", "SunS"}));
		EXPECT_EQ(d.map.roles, (std::vector<sv::Role>{sv::Role::Time, sv::Role::Voc, sv::Role::Suns}));
		EXPECT_NEAR(d.suggestedArea_cm2, 0.475, 1e-12); // 47.5 mm^2
		EXPECT_NEAR(d.suggestedT_K, 295.12, .02);
		EXPECT_EQ(d.sampleName, "Cell_" + std::to_string(i));
		EXPECT_EQ(d.time_s.size(), d.suns.size());
		EXPECT_GE(d.suns.size(), 20u); // decay branch only
		EXPECT_TRUE(std::is_sorted(d.suns.begin(), d.suns.end()));
	}
}

TEST(SunsVocLabDat, MappingOverrideStillWorks)
{
	auto raw = sv::importLabDat(cell(1));
	auto map = raw.map;
	map.roles[2] = sv::Role::Ignore; // no illumination column -> clear error, not a silent default
	EXPECT_THROW(sv::applyMap(raw, map), sv::AnalysisError);
	map.roles = {sv::Role::Ignore, sv::Role::Voc, sv::Role::Suns};
	auto d = sv::applyMap(raw, map);
	EXPECT_TRUE(d.time_s.empty());
	EXPECT_EQ(d.suns.size(), raw.suns.size());
}

TEST(SunsVocLabDat, ThresholdSelectsPointsAndRecordsNumbers)
{
	for (int i = 1; i <= 3; ++i) {
		auto raw = sv::importLabDat(cell(i));
		auto in = inputsFor(raw);
		auto r = sv::analyze(raw, in);
		std::cout << "Cell_" << i << ": N=" << raw.suns.size() << " fitted=" << r.range.end - r.range.begin
		          << " (Suns > " << in.suns_threshold << ", " << r.suns[r.range.begin] << ".." << r.suns[r.range.end - 1]
		          << ") Voc(1 sun)=" << r.voc_1sun_V << " V; Ri0+Rb0=" << r.recombination.first
		          << " Rd0=" << r.recombination.second << " ok=" << r.recombination.converged << " chi2="
		          << r.recombination.chi2_V2 << "; n=" << r.n_fitted << " J0=" << r.diode.second << "; pFF=" << r.pff
		          << " (" << r.status << " " << r.pseudoReason << ")\n";
		EXPECT_GT(r.suns[r.range.begin], in.suns_threshold);
		EXPECT_EQ(r.range.end, raw.suns.size()); // no upper bound: everything above the threshold
		EXPECT_TRUE(std::isfinite(r.voc_1sun_V));
		EXPECT_TRUE(r.diode.converged);
		// a higher threshold keeps fewer points; it is a pure selection (begin moves, end stays)
		auto hi = in;
		hi.suns_threshold = 2;
		auto rh = sv::analyze(raw, hi);
		EXPECT_GT(rh.range.begin, r.range.begin);
		EXPECT_GT(rh.suns[rh.range.begin], 2.);
		// optional upper bound
		auto up = in;
		up.upper_suns = 3;
		auto ru = sv::analyze(raw, up);
		EXPECT_LE(ru.suns[ru.range.end - 1], 3.);
		EXPECT_LT(ru.range.end, r.range.end);
		// threshold above the data: clear failure, not a silent fallback
		auto none = in;
		none.suns_threshold = 1e3;
		EXPECT_THROW(sv::analyze(raw, none), sv::AnalysisError);
	}
}

TEST(SunsVocLabDat, ThresholdOffKeepsAutomaticRange)
{
	auto raw = sv::importLabDat(cell(1));
	auto in = inputsFor(raw);
	in.use_threshold = false;
	in.automatic = false;
	in.lower_suns = .5;
	in.upper_suns = 4.5;
	auto r = sv::analyze(raw, in);
	EXPECT_GE(r.suns[r.range.begin], .5);
	EXPECT_LE(r.suns[r.range.end - 1], 4.5);
}

TEST(SunsVocLabDat, OffsetAndDecayBranch)
{
	for (int i = 1; i <= 3; ++i) {
		auto d = sv::importLabDat(cell(i));
		EXPECT_TRUE(d.useSunsOffset);
		EXPECT_TRUE(std::isfinite(d.sunsOffset));
		EXPECT_NEAR(d.sunsOffset, 0.27, 0.15); // flat dark tail of the flash
		EXPECT_FALSE(d.riseSuns.empty());
		// the Suns maximum belongs to the analysed (decay) branch; the rise branch is not used
		EXPECT_LE(d.riseSuns.size() + d.suns.size(), d.columns[0].size());
		for (double s : d.riseSuns)
			EXPECT_LE(s, d.suns.back());
		std::cout << "Cell_" << i << " offset=" << d.sunsOffset << " decay=" << d.suns.size() << " rise=" << d.riseSuns.size() << "\n";
		// disabling the toggle keeps raw Suns and the offset-free branch choice
		auto raw = d;
		raw.useSunsOffset = false;
		auto n = sv::applyMap(raw, raw.map);
		EXPECT_GT(n.suns.back(), d.suns.back());
	}
	EXPECT_NEAR(sv::estimateSunsOffset({5, 4, 3, 1, 1, 1, 1, 1}), 1., 1e-12);
}
