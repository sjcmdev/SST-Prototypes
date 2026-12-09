#include <gtest/gtest.h>
#include "Domain/ISKramersKronig.hpp"
#include "Domain/ISDrt.hpp"
#include "Domain/ISLevenbergMarquardt.hpp"
#include "Domain/ISStarts.hpp"
#include "Domain/ISLinearAlgebra.hpp"
#include "Domain/ISIdentifiability.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>

namespace SST::Prototypes::CapLab {
namespace {
constexpr double kPi = 3.14159265358979323846;
using Complex = std::complex<double>;
struct Spectrum { std::vector<double> f; std::vector<Complex> z; };
std::vector<double> LogGrid(double lo, double hi, int n) {
    std::vector<double> f;
    for (int i = 0; i < n; ++i) f.push_back(lo * std::pow(hi / lo, double(i) / (n - 1)));
    return f;
}
Complex Cpe(double f, double q, double n) { return 1. / (q * std::pow(Complex(0, 2 * kPi * f), n)); }
Complex Parallel(Complex a, Complex b) { return 1. / (1. / a + 1. / b); }
// Rs + R1||C1: the textbook Randles spectrum, tau = 10 ms.
Complex Randles(double f, double r1 = 500) { return 20. + Parallel(r1, 1. / Complex(0, 2 * kPi * f * 20e-6)); }
// Rs + L + (R1||CPE1) + (R2||C2): a CPE arc and an RC arc, plus series inductance.
Complex TwoArcs(double f) {
    return 10. + Complex(0, 2 * kPi * f * 2e-7) + Parallel(300., Cpe(f, 4e-6, .9)) + Parallel(1500., 1. / Complex(0, 2 * kPi * f * 5e-4));
}
template <class F> Spectrum Make(int n, double noise, unsigned seed, F model, double lo = .1, double hi = 1e6) {
    Spectrum s; s.f = LogGrid(lo, hi, n);
    std::mt19937 rng(seed); std::normal_distribution<double> g(0., 1.);
    for (std::size_t i = 0; i < s.f.size(); ++i) {
        const Complex z = model(s.f[i], i);
        s.z.push_back(z + std::abs(z) * noise * Complex(g(rng), g(rng)));
    }
    return s;
}
}

TEST(ISLinearAlgebra, QrSolvesOverdeterminedAndRankDeficientSystems) {
    DenseMatrix a(4, 2); const double col[4] = {1, 2, 3, 4};
    std::vector<double> b;
    for (int i = 0; i < 4; ++i) { a(i, 0) = 1; a(i, 1) = col[i]; b.push_back(2 + 3 * col[i]); }
    auto s = SolveLeastSquares(a, b);
    ASSERT_TRUE(s.ok); EXPECT_EQ(s.rank, 2u); EXPECT_NEAR(s.x[0], 2, 1e-12); EXPECT_NEAR(s.x[1], 3, 1e-12);
    DenseMatrix d(4, 3);  // third column duplicates the second
    for (int i = 0; i < 4; ++i) { d(i, 0) = 1; d(i, 1) = col[i]; d(i, 2) = col[i]; }
    s = SolveLeastSquares(d, b);
    ASSERT_TRUE(s.ok); EXPECT_EQ(s.rank, 2u);
    EXPECT_NEAR(s.x[0], 2, 1e-12); EXPECT_NEAR(s.x[1] + s.x[2], 3, 1e-12);
}
TEST(ISLinearAlgebra, NnlsMatchesKnownActiveSetAndCholeskyInverts) {
    // Data (1, -1, 0) for columns e1+e3 and e2+e3: x >= 0 binds the second coefficient.
    DenseMatrix a(3, 2);
    a(0, 0) = 1; a(0, 1) = 0; a(1, 0) = 0; a(1, 1) = 1; a(2, 0) = 1; a(2, 1) = 1;
    const std::vector<double> b{1, -1, 0};
    const auto s = SolveNonNegativeLeastSquares(a, b);
    ASSERT_TRUE(s.ok);
    EXPECT_NEAR(s.x[1], 0, 1e-12);
    EXPECT_NEAR(s.x[0], 0.5, 1e-12);  // min (x-1)^2 + x^2
    DenseMatrix spd(2, 2), inv; spd(0, 0) = 4; spd(0, 1) = spd(1, 0) = 1; spd(1, 1) = 3;
    ASSERT_TRUE(InvertSymmetricPositive(spd, inv));
    EXPECT_NEAR(inv(0, 0), 3. / 11, 1e-14); EXPECT_NEAR(inv(0, 1), -1. / 11, 1e-14); EXPECT_NEAR(inv(1, 1), 4. / 11, 1e-14);
    spd(1, 1) = -1; EXPECT_FALSE(InvertSymmetricPositive(spd, inv));
}

TEST(ISLinKK, ValidSyntheticSpectraPassAndGiveNoiseEstimate) {
    const struct { const char *name; Spectrum s; double noise; } cases[] = {
        {"Randles noiseless", Make(60, 0, 1, [](double f, std::size_t) { return Randles(f); }), 0},
        {"Randles 0.2% noise", Make(60, .002, 2, [](double f, std::size_t) { return Randles(f); }), .002},
        {"2xRC+CPE+L 0.2% noise", Make(60, .002, 3, [](double f, std::size_t) { return TwoArcs(f); }), .002},
        {"2xRC+CPE+L 0.5% noise", Make(60, .005, 4, [](double f, std::size_t) { return TwoArcs(f); }), .005}};
    for (const auto &c : cases) {
        const auto r = LinKK(c.s.f, c.s.z);
        ASSERT_EQ(r.status, LinKKStatus::Ok) << c.name;
        std::cout << "LinKK " << c.name << ": M=" << r.M << " mu=" << r.mu << " rms=" << r.rmsResidual << " sigma_est=" << r.sigmaRelative << " pass=" << r.pass << '\n';
        EXPECT_TRUE(r.pass) << c.name;
        EXPECT_LE(r.mu, 1.0);
        if (c.noise > 0) {
            // The estimate is a dof-corrected relative RMS of two independent N(0, noise) parts, i.e. noise itself.
            EXPECT_GT(r.sigmaRelative, .6 * c.noise) << c.name; EXPECT_LT(r.sigmaRelative, 1.5 * c.noise) << c.name;
        } else EXPECT_LT(r.rmsResidual, 1e-3);
        const auto sigma = r.SigmaOhm(c.s.z);
        ASSERT_EQ(sigma.size(), c.s.z.size());
        EXPECT_NEAR(sigma[7], r.sigmaRelative * std::abs(c.s.z[7]), 1e-15);
    }
}
TEST(ISLinKK, DriftedSpectrumFails) {
    // The sweep runs from high to low frequency; R1 grows by 30 % during it (a non-stationary cell).
    const int n = 60;
    const auto drift = Make(n, .002, 5, [&](double f, std::size_t i) { return Randles(f, 500 * (1 + .3 * double(n - 1 - int(i)) / (n - 1))); });
    const auto r = LinKK(drift.f, drift.z);
    ASSERT_EQ(r.status, LinKKStatus::Ok);
    std::cout << "LinKK drift: M=" << r.M << " rms=" << r.rmsResidual << " max=" << r.maxResidual << " pass=" << r.pass << '\n';
    EXPECT_FALSE(r.pass);
    EXPECT_TRUE(r.systematic);
    EXPECT_GT(r.autocorrelation, .4);
    LinKKOptions loose; loose.passBand = .25;   // a loose band must not hide drift
    const auto l = LinKK(drift.f, drift.z, loose);
    EXPECT_TRUE(l.systematic); EXPECT_FALSE(l.pass);
    // A step artefact: |Z| jumps by 5 % in the middle of the sweep.
    const auto step = Make(n, .002, 6, [](double f, std::size_t i) { return Randles(f) * (i > 30 ? 1.05 : 1.); });
    const auto s = LinKK(step.f, step.z);
    std::cout << "LinKK step: rms=" << s.rmsResidual << " pass=" << s.pass << '\n';
    EXPECT_FALSE(s.pass);
}
TEST(ISLinKK, OptionsRangeAndInvalidInputAreExplicit) {
    const auto s = Make(40, 0, 1, [](double f, std::size_t) { return Randles(f); });
    LinKKOptions tight; tight.passBand = 1e-9;
    EXPECT_FALSE(LinKK(s.f, s.z, tight).pass);  // band is live-adjustable
    LinKKOptions capacitive; capacitive.fitCapacitance = true; capacitive.fitInductance = false;
    EXPECT_EQ(LinKK(s.f, s.z, capacitive).status, LinKKStatus::Ok);
    EXPECT_EQ(LinKK(std::span(s.f).first(4), std::span(s.z).first(4)).status, LinKKStatus::TooFewPoints);
    auto bad = s.z; bad[3] = {std::nan(""), 0};
    EXPECT_EQ(LinKK(s.f, bad).status, LinKKStatus::InvalidInput);
    EXPECT_EQ(LinKK(s.f, std::span(s.z).first(10)).status, LinKKStatus::InvalidInput);
    // A restricted range is just a sub-span: dropping the lowest points of a valid spectrum leaves it valid.
    EXPECT_TRUE(LinKK(std::span(s.f).subspan(5), std::span(s.z).subspan(5)).pass);
}
TEST(ISLinKK, TimingOn60FrequenciesAndRealCapacitanceFrequencyFixture) {
    const auto s = Make(60, .002, 2, [](double f, std::size_t) { return TwoArcs(f); });
    const auto t0 = std::chrono::steady_clock::now();
    LinKKResult r;
    for (int i = 0; i < 20; ++i) r = LinKK(s.f, s.z);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 20;
    std::cout << "LinKK 60 f: " << ms << " ms per call (M=" << r.M << ")\n";
    EXPECT_LT(ms, 1000.);  // the measured value is reported; this only catches an order-of-magnitude regression
    // Real data: tests/fixtures/cf_100K_7.dat, f / Cp / Rp of a measured sample at 100 K (Z = 1/(1/Rp + j w Cp)).
    std::ifstream file(std::filesystem::path(SST_PROTOTYPE_PYTHON_ROOT).parent_path() / "tests/fixtures/cf_100K_7.dat");
    ASSERT_TRUE(file.good());
    Spectrum real; double f, c, rp;
    while (file >> f >> c >> rp) { real.f.push_back(f); real.z.push_back(1. / Complex(1. / rp, 2 * kPi * f * c)); }
    ASSERT_GE(real.f.size(), 30u);
    const auto k = LinKK(real.f, real.z);
    ASSERT_EQ(k.status, LinKKStatus::Ok);
    std::cout << "LinKK real cf_100K_7 (" << real.f.size() << " pts): M=" << k.M << " mu=" << k.mu << " rms=" << k.rmsResidual
              << " max=" << k.maxResidual << " sigma_est=" << k.sigmaRelative << " pass=" << k.pass << '\n';
}
}

namespace SST::Prototypes::CapLab {
namespace {
// Rs + R1||C1 + R2||C2 with tau1 = 0.1 ms, tau2 = 0.4 s (R1 = 100, R2 = 400): two well separated time constants.
Complex TwoRC(double f) {
    return 10. + Parallel(100., 1. / Complex(0, 2 * kPi * f * 1e-6)) + Parallel(400., 1. / Complex(0, 2 * kPi * f * 1e-3));
}
double Near(double value, double expected) { return std::abs(value / expected - 1); }
}
TEST(ISDrt, TwoWellSeparatedRcArcsGiveTwoPeaksWithRightTauAndResistance) {
    for (const double noise : {.002, .005}) for (const auto data : {DrtData::Combined, DrtData::Real}) {
        const auto s = Make(60, noise, 3, [](double f, std::size_t) { return TwoRC(f); });
        DrtOptions o; o.data = data;
        const auto r = ComputeDrt(s.f, s.z, o);
        ASSERT_EQ(r.status, DrtStatus::Ok);
        std::cout << "DRT 2RC noise=" << noise << (data == DrtData::Real ? " real" : " combined") << ": lambda=" << r.lambda << " Rinf=" << r.Rinf_Ohm
                  << " peaks=" << r.peaks.size();
        for (const auto &p : r.peaks) std::cout << " [tau=" << p.tau_s << " R=" << p.R_Ohm << "]";
        std::cout << '\n';
        ASSERT_EQ(r.peaks.size(), 2u);   // stated tolerance: tau within 15 %, R within 10 %, Rinf within 10 %
        EXPECT_LT(Near(r.peaks[0].tau_s, 1e-4), .15); EXPECT_LT(Near(r.peaks[1].tau_s, .4), .15);
        EXPECT_LT(Near(r.peaks[0].R_Ohm, 100), .10); EXPECT_LT(Near(r.peaks[1].R_Ohm, 400), .10);
        EXPECT_LT(Near(r.Rinf_Ohm, 10), .10);
        EXPECT_TRUE(r.lambdaAuto); EXPECT_FALSE(r.gcv.empty());
        for (double g : r.gamma_Ohm) EXPECT_GE(g, 0.);
    }
}
TEST(ISDrt, RandlesGivesOnePeakAndCpeArcPlusRcGivesTwo) {
    const auto randles = Make(60, .002, 7, [](double f, std::size_t) { return Randles(f); });
    auto r = ComputeDrt(randles.f, randles.z);
    ASSERT_EQ(r.status, DrtStatus::Ok);
    ASSERT_EQ(r.peaks.size(), 1u);
    EXPECT_LT(Near(r.peaks[0].tau_s, 500 * 20e-6), .15); EXPECT_LT(Near(r.peaks[0].R_Ohm, 500), .10); EXPECT_LT(Near(r.Rinf_Ohm, 20), .10);
    // R||CPE(Q=4e-6, n=0.9): tau = (R Q)^(1/n) = 0.6 ms; R||C: tau = 0.75 s. The CPE arc is broader but still one peak.
    const auto cpe = Make(60, .002, 8, [](double f, std::size_t) { return TwoArcs(f); });
    r = ComputeDrt(cpe.f, cpe.z);
    ASSERT_EQ(r.status, DrtStatus::Ok);
    ASSERT_EQ(r.peaks.size(), 2u);
    EXPECT_LT(Near(r.peaks[0].tau_s, std::pow(300 * 4e-6, 1 / .9)), .25); EXPECT_LT(Near(r.peaks[1].tau_s, .75), .15);
    EXPECT_LT(Near(r.peaks[1].R_Ohm, 1500), .15);
    EXPECT_GT(r.inductance_H, 0.);
}
TEST(ISDrt, ManualLambdaOverridesGcvAndSmoothsAndInputIsValidated) {
    const auto s = Make(60, .002, 8, [](double f, std::size_t) { return TwoArcs(f); });
    const auto automatic = ComputeDrt(s.f, s.z);
    DrtOptions strong; strong.lambda = 1.;
    const auto smooth = ComputeDrt(s.f, s.z, strong);
    ASSERT_EQ(smooth.status, DrtStatus::Ok);
    EXPECT_FALSE(smooth.lambdaAuto); EXPECT_EQ(smooth.lambda, 1.); EXPECT_TRUE(smooth.gcv.empty());
    EXPECT_LT(*std::max_element(smooth.gamma_Ohm.begin(), smooth.gamma_Ohm.end()), *std::max_element(automatic.gamma_Ohm.begin(), automatic.gamma_Ohm.end()));
    EXPECT_GT(smooth.rmsResidual, automatic.rmsResidual);   // more smoothing, worse data fit
    DrtOptions second; second.derivativeOrder = 2;
    EXPECT_EQ(ComputeDrt(s.f, s.z, second).status, DrtStatus::Ok);
    DrtOptions bad; bad.derivativeOrder = 3;
    EXPECT_EQ(ComputeDrt(s.f, s.z, bad).status, DrtStatus::InvalidInput);
    EXPECT_EQ(ComputeDrt(std::span(s.f).first(4), std::span(s.z).first(4)).status, DrtStatus::TooFewPoints);
    auto broken = s.z; broken[2] = {std::nan(""), 0};
    EXPECT_EQ(ComputeDrt(s.f, broken).status, DrtStatus::InvalidInput);
}
TEST(ISDrt, TimingOn60FrequenciesAndRealFixture) {
    const auto s = Make(60, .002, 3, [](double f, std::size_t) { return TwoRC(f); });
    const auto t0 = std::chrono::steady_clock::now();
    DrtResult r;
    for (int i = 0; i < 5; ++i) r = ComputeDrt(s.f, s.z);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 5;
    std::cout << "DRT 60 f (GCV + NNLS): " << ms << " ms per call\n";
    DrtOptions manual; manual.lambda = 1e-5;
    const auto t1 = std::chrono::steady_clock::now();
    for (int i = 0; i < 5; ++i) r = ComputeDrt(s.f, s.z, manual);
    std::cout << "DRT 60 f (manual lambda, NNLS only): " << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count() / 5 << " ms per call\n";
    EXPECT_LT(ms, 2000.);
    std::ifstream file(std::filesystem::path(SST_PROTOTYPE_PYTHON_ROOT).parent_path() / "tests/fixtures/cf_100K_7.dat");
    ASSERT_TRUE(file.good());
    Spectrum real; double f, c, rp;
    while (file >> f >> c >> rp) { real.f.push_back(f); real.z.push_back(1. / Complex(1. / rp, 2 * kPi * f * c)); }
    const auto d = ComputeDrt(real.f, real.z);
    ASSERT_EQ(d.status, DrtStatus::Ok);
    std::cout << "DRT real cf_100K_7: lambda=" << d.lambda << " rms=" << d.rmsResidual << " Rinf=" << d.Rinf_Ohm << " peaks=" << d.peaks.size();
    for (const auto &p : d.peaks) std::cout << " [tau=" << p.tau_s << " R=" << p.R_Ohm << (p.atGridEdge ? " edge" : "") << "]";
    std::cout << '\n';
}
}

namespace SST::Prototypes::CapLab {
TEST(ISLevenbergMarquardt, RecoversExponentialAndRespectsBoundsAndInvalidStart) {
    // y = a exp(-b t), a = 3, b = 0.7, noiseless: exact recovery from a poor start.
    std::vector<double> t, y;
    for (int i = 0; i < 20; ++i) { t.push_back(.25 * i); y.push_back(3 * std::exp(-.7 * t.back())); }
    LmResidual model = [&](std::span<const double> p, std::span<double> r) {
        for (std::size_t i = 0; i < t.size(); ++i) r[i] = p[0] * std::exp(-p[1] * t[i]) - y[i];
        return true;
    };
    const std::vector<double> start{1, 2}, lo{0, 0}, hi{10, 10};
    auto r = LevenbergMarquardt(model, t.size(), start, lo, hi);
    EXPECT_TRUE(r.converged); EXPECT_FALSE(r.failed);
    EXPECT_NEAR(r.x[0], 3, 1e-6); EXPECT_NEAR(r.x[1], .7, 1e-6); EXPECT_LT(r.cost, 1e-12);
    // Active bound: the unconstrained optimum a = 3 is cut at 2.
    const std::vector<double> hiTight{2, 10};
    r = LevenbergMarquardt(model, t.size(), start, lo, hiTight);
    EXPECT_NEAR(r.x[0], 2, 1e-12);
    // An invalid start point is reported, an invalid trial point is only rejected.
    LmResidual picky = [&](std::span<const double> p, std::span<double> out) { if (p[0] > 5) return false; return model(p, out); };
    const std::vector<double> farStart{8, 1};
    EXPECT_TRUE(LevenbergMarquardt(picky, t.size(), farStart, lo, hi).failed);
    r = LevenbergMarquardt(picky, t.size(), start, lo, hi);
    EXPECT_FALSE(r.failed); EXPECT_NEAR(r.x[0], 3, 1e-5);
    EXPECT_EQ(LevenbergMarquardt(picky, t.size(), farStart, lo, hi).stop, LmStop::InvalidStart);
}
TEST(ISLevenbergMarquardt, DampingExhaustionIsNotConvergenceButAStationaryPointIs) {
    // r(x) = 1 + x + 1000|x| from x = 0: the central-difference gradient is 1 (points downhill to x < 0), yet every
    // trial step raises the cost because of the kink. Before 12-09 this was reported as converged.
    LmResidual kink = [](std::span<const double> p, std::span<double> r) { r[0] = 1 + p[0] + 1000 * std::abs(p[0]); return true; };
    const std::vector<double> zero{0}, lo{-10}, hi{10};
    auto r = LevenbergMarquardt(kink, 1, zero, lo, hi);
    EXPECT_EQ(r.stop, LmStop::DampingExhausted); EXPECT_FALSE(r.converged); EXPECT_GT(r.projectedGradient, .5);
    EXPECT_STREQ(LmStopName(r.stop), "damping_exhausted");
    // r = (x - 1)^2 + 1 from its minimum x = 1: cost 1 > 0 but the gradient vanishes, a genuine stationary point.
    LmResidual bowl = [](std::span<const double> p, std::span<double> r) { r[0] = (p[0] - 1) * (p[0] - 1) + 1; return true; };
    const std::vector<double> one{1};
    r = LevenbergMarquardt(bowl, 1, one, lo, hi);
    EXPECT_EQ(r.stop, LmStop::Stationary); EXPECT_TRUE(r.converged); EXPECT_NEAR(r.x[0], 1, 1e-12);
    // Reaching the target cost is reported as score_tolerance (the name the IS record already used).
    LmResidual line = [](std::span<const double> p, std::span<double> r) { r[0] = p[0] - 2; r[1] = 2 * (p[0] - 2); return true; };
    r = LevenbergMarquardt(line, 2, zero, lo, hi);
    EXPECT_TRUE(r.converged); EXPECT_NEAR(r.x[0], 2, 1e-8);
}
TEST(ISIdentifiability, DuplicateAndDeadColumnsFormGroupsIndependentColumnsDoNot) {
    // Columns: c0, c1 = -3 c0 (same direction, other scale), c2 independent, c3 = 0 (parameter without effect).
    DenseMatrix j(6, 4);
    for (std::size_t i = 0; i < 6; ++i) { j(i, 0) = std::sin(1. + i); j(i, 1) = -3 * j(i, 0); j(i, 2) = std::cos(.3 * i * i); j(i, 3) = 0; }
    const auto r = AnalyzeIdentifiability(j);
    ASSERT_TRUE(r.ok); EXPECT_EQ(r.rank, 2u); ASSERT_EQ(r.groups.size(), 2u);
    bool pair = false, dead = false;
    for (const auto &g : r.groups) {
        if (g.columns == std::vector<std::size_t>{0, 1}) pair = true;
        if (g.columns == std::vector<std::size_t>{3}) dead = true;
    }
    EXPECT_TRUE(pair); EXPECT_TRUE(dead);
    // Nearly collinear but resolvable (1e-3 apart): rank kept, no group; the small ratio is still reported.
    DenseMatrix k(6, 2);
    for (std::size_t i = 0; i < 6; ++i) { k(i, 0) = std::sin(1. + i); k(i, 1) = k(i, 0) + 1e-3 * std::cos(2. * i); }
    const auto s = AnalyzeIdentifiability(k);
    EXPECT_EQ(s.rank, 2u); EXPECT_TRUE(s.groups.empty()); EXPECT_LT(s.singularRatios.back(), 1e-2);
    DenseMatrix bad(2, 1); bad(0, 0) = std::nan("");
    EXPECT_FALSE(AnalyzeIdentifiability(bad).ok);
}
TEST(ISStarts, RcPairsAreFoundByNodesAndDrtPeaksBecomeStartsInTwoPairings) {
    const auto d = ccui::importString("R0-p(R1,C1)-p(R2,C2)");
    const auto pairs = FindRcPairs(d);
    ASSERT_EQ(pairs.size(), 2u);
    EXPECT_EQ(ccui::importString("R0-R1-C1").elements.size(), 3u);
    EXPECT_TRUE(FindRcPairs(ccui::importString("R0-R1-C1")).empty());   // series, not parallel
    auto spec = [&](const char *name, double value, double lo, double hi) { AnalysisFitParameter s; s.element = name; s.field = "value"; s.unit = "x"; s.start = value; s.min = lo; s.max = hi; s.free = true; return s; };
    // Current tau: pair 1 = 50 ohm * 1 mF = 50 ms, pair 2 = 50 ohm * 1 uF = 50 us (pair 2 is the fast one).
    std::vector<AnalysisFitParameter> specs{spec("R0", 5, 1e-3, 1e3), spec("R1", 50, 1e-3, 1e4), spec("C1", 1e-3, 1e-9, 1), spec("R2", 50, 1e-3, 1e4), spec("C2", 1e-6, 1e-9, 1)};
    DrtResult drt; drt.status = DrtStatus::Ok; drt.Rinf_Ohm = 10;
    drt.peaks = {{1e-4, 1e3, 100, 100, false}, {.4, 1e-1, 400, 400, false}};
    const auto starts = DerivedStarts(d, specs, drt, 4);
    ASSERT_GE(starts.size(), 2u);
    auto value = [&](const std::vector<double> &s, const char *name) { for (std::size_t i = 0; i < specs.size(); ++i) if (specs[i].element == name) return s[i]; return -1.; };
    // First pairing: fast peak to the currently fast pair 2, slow peak to pair 1; C = tau / R, R0 = DRT R_inf.
    EXPECT_NEAR(value(starts[0], "R2"), 100, 1e-9); EXPECT_NEAR(value(starts[0], "C2"), 1e-6, 1e-15);
    EXPECT_NEAR(value(starts[0], "R1"), 400, 1e-9); EXPECT_NEAR(value(starts[0], "C1"), 1e-3, 1e-12);
    EXPECT_NEAR(value(starts[0], "R0"), 10, 1e-9);
    // Second pairing swaps the two arcs.
    EXPECT_NEAR(value(starts[1], "R1"), 100, 1e-9); EXPECT_NEAR(value(starts[1], "C1"), 1e-6, 1e-15);
    // Bounds are respected: a peak resistance above the bound is clamped.
    specs[1].max = 150;
    for (const auto &s : DerivedStarts(d, specs, drt, 4)) EXPECT_LE(value(s, "R1"), 150);
    EXPECT_TRUE(DerivedStarts(d, specs, DrtResult{}, 4).empty());
}
}
