#include <gtest/gtest.h>
#include "Analysis/JFMLightSeries.hpp"

using namespace SST;
using namespace SST::Prototypes::JFM;

namespace {
// Single diode, I = I0 (exp(V/(n Vt)) - 1) - Iph with Iph = 0.02 * X^alpha (measured sign: generated current negative).
JFMCharacteristicRecord Curve(CharacteristicId id, double x, double alpha, double n, double temperatureK, bool decreasing = false, double scale = 1)
{
    const double vt = 8.617333262145e-5 * temperatureK, i0 = 1e-12, iph = 0.02 * std::pow(x, alpha);
    auto data = std::make_shared<JFMCharacteristicData>();
    for (int k = -100; k <= 1200; ++k) {
        const double v = k * 1e-3;
        data->voltage.push_back(v);
        data->current.push_back(scale * (i0 * std::expm1(v / (n * vt)) - iph));
    }
    if (decreasing) { std::reverse(data->voltage.begin(), data->voltage.end()); std::reverse(data->current.begin(), data->current.end()); }
    JFMCharacteristicRecord record;
    record.info.id = id; record.info.name = "c" + std::to_string(id); record.info.temperatureK = temperatureK;
    record.info.metadata["suns"] = std::to_string(x) + "suns";
    record.info.sweep.direction = decreasing ? "decreasing" : "increasing";
    record.data = data;
    return record;
}
}

TEST(JFMLightSeries, IdealityAndAlphaFromKnownDiode)
{
    std::vector<JFMCharacteristicRecord> records;
    CharacteristicId id = 1;
    for (double x : {0.01, 0.03, 0.1, 0.3, 1.0}) records.push_back(Curve(id++, x, 0.95, 1.5, 300));
    records.push_back(JFMCharacteristicRecord{});   // no data, no variable: ignored
    EXPECT_EQ(JFMLightSeriesVariables(records), std::vector<std::string>{"suns"});
    const auto r = AnalyzeJFMLightSeries(records, "suns");
    ASSERT_EQ(r.points.size(), 5u);
    ASSERT_TRUE(r.vocLnX && r.lnIscLnX && r.ideality && r.temperatureK);
    // Voc = n Vt ln(Iph/I0 + 1) with Iph ~ X^0.95: dVoc/dlnX = 0.95 n Vt, so the series reports 0.95*1.5.
    EXPECT_NEAR(*r.ideality, 0.95 * 1.5, 2e-3);
    EXPECT_NEAR(r.lnIscLnX->slope, 0.95, 1e-9);
    EXPECT_GT(r.vocLnX->rSquared, 0.99999);
    EXPECT_NEAR(*r.temperatureK, 300, 1e-12);
    EXPECT_GT(*r.idealityStd, 0);
}

TEST(JFMLightSeries, MixedTemperatureGivesSlopeWithoutIdeality)
{
    std::vector<JFMCharacteristicRecord> records{Curve(1, .1, 1, 1, 300), Curve(2, .3, 1, 1, 300), Curve(3, 1, 1, 1, 310)};
    const auto r = AnalyzeJFMLightSeries(records, "suns");
    ASSERT_TRUE(r.vocLnX);
    EXPECT_FALSE(r.ideality);
    EXPECT_FALSE(r.temperatureK);
    EXPECT_FALSE(AnalyzeJFMLightSeries({Curve(1, .1, 1, 1, 300), Curve(2, 1, 1, 1, 300)}, "suns").vocLnX);   // 2 points: no uncertainty
}

TEST(JFMLightSeries, HysteresisPairsConsecutiveOppositeSweeps)
{
    auto fwd = Curve(1, 1, 1, 1.5, 300), rev = Curve(2, 1, 1, 1.8, 300, true), lone = Curve(3, 1, 1, 1.5, 300);
    fwd.info.sourcePath = rev.info.sourcePath = lone.info.sourcePath = Path("a.dat");
    fwd.info.sourceRecordKey = "sweeps:0:1:0:0"; rev.info.sourceRecordKey = "sweeps:0:1:0:1"; lone.info.sourceRecordKey = "sweeps:0:1:1:0";
    ASSERT_TRUE(AnalyzeJFMLight(*fwd.data) && AnalyzeJFMLight(*rev.data));   // Voc inside the 1.2 V grid
    const auto pairs = PairJFMHysteresis({rev, lone, fwd});
    ASSERT_EQ(pairs.size(), 1u);
    EXPECT_EQ(pairs[0].forward, CharacteristicId{1}); EXPECT_EQ(pairs[0].reverse, CharacteristicId{2});
    const double pf = AnalyzeJFMLight(*fwd.data)->pmaxW, pr = AnalyzeJFMLight(*rev.data)->pmaxW;
    EXPECT_GT(pr, pf);   // same I0: higher n raises Voc and Pmax, so HI > 0
    EXPECT_NEAR(pairs[0].hysteresisIndex, (pr - pf) / pr, 1e-15);
    rev.info.sweep.direction = "increasing";
    EXPECT_TRUE(PairJFMHysteresis({fwd, rev}).empty());
}

TEST(JFMLightSeries, MixedSweepDirectionsGiveNoFit)
{
    // resultsui1 12-09: forward and reverse sweeps of the same intensities must not share one n/alpha fit.
    std::vector<JFMCharacteristicRecord> records;
    CharacteristicId id = 1;
    for (double x : {0.1, 0.3, 1.0}) { records.push_back(Curve(id++, x, 1, 1.5, 300)); records.push_back(Curve(id++, x, 1, 1.8, 300, true)); }
    const auto mixed = AnalyzeJFMLightSeries(records, "suns");
    EXPECT_TRUE(mixed.mixedDirections);
    EXPECT_EQ(mixed.points.size(), 6u);
    EXPECT_FALSE(mixed.vocLnX || mixed.lnIscLnX || mixed.ideality);
    std::erase_if(records, [](const auto &r) { return r.info.sweep.direction != "increasing"; });
    const auto forward = AnalyzeJFMLightSeries(records, "suns");
    EXPECT_FALSE(forward.mixedDirections);
    ASSERT_TRUE(forward.ideality);
    EXPECT_NEAR(*forward.ideality, 1.5, 2e-3);
}
