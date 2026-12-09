#include "Domain/ISKramersKronig.hpp"
#include "Domain/ISLinearAlgebra.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace SST::Prototypes::CapLab {
namespace {
constexpr double kTwoPi = 6.283185307179586476925286766559;
struct Fit {
    std::vector<double> x;
    double mu = 1;
    bool ok = false;
};
// Unknown order: R_ohm, R_1..R_M, [L], [1/C].
Fit SolveFixedM(std::span<const double> f, std::span<const std::complex<double>> z, std::span<const double> tau, const LinKKOptions &o) {
    const std::size_t n = f.size(), M = tau.size();
    const std::size_t p = 1 + M + (o.fitInductance ? 1 : 0) + (o.fitCapacitance ? 1 : 0);
    DenseMatrix a(2 * n, p);
    std::vector<double> b(2 * n);
    for (std::size_t i = 0; i < n; ++i) {
        const double w = kTwoPi * f[i], inv = 1. / std::abs(z[i]);
        a(i, 0) = inv;
        for (std::size_t k = 0; k < M; ++k) {
            const double x = w * tau[k], d = 1 + x * x;
            a(i, 1 + k) = inv / d;
            a(n + i, 1 + k) = -inv * x / d;
        }
        std::size_t c = 1 + M;
        if (o.fitInductance) a(n + i, c++) = inv * w;
        if (o.fitCapacitance) a(n + i, c++) = -inv / w;
        b[i] = z[i].real() * inv;
        b[n + i] = z[i].imag() * inv;
    }
    Fit out;
    const auto sol = SolveLeastSquares(a, b);
    if (!sol.ok) return out;
    double negative = 0, positive = 0;
    for (std::size_t k = 0; k < M; ++k) (sol.x[1 + k] < 0 ? negative : positive) += std::abs(sol.x[1 + k]);
    out.mu = positive > 0 ? 1. - negative / positive : 0.;
    out.x = sol.x;
    out.ok = true;
    return out;
}
std::vector<double> TauGrid(double wMin, double wMax, int M) {
    std::vector<double> tau(static_cast<std::size_t>(M));
    const double lo = std::log10(1. / wMax), hi = std::log10(1. / wMin);
    for (int k = 0; k < M; ++k) tau[static_cast<std::size_t>(k)] = std::pow(10., lo + (hi - lo) * k / (M - 1));
    return tau;
}
}

std::vector<double> LinKKResult::SigmaOhm(std::span<const std::complex<double>> z) const {
    std::vector<double> s;
    for (const auto &v : z) s.push_back(sigmaRelative * std::abs(v));
    return s;
}

LinKKResult LinKK(std::span<const double> f, std::span<const std::complex<double>> z, const LinKKOptions &o) {
    LinKKResult out;
    const std::size_t n = f.size();
    if (z.size() != n || o.minM < 2 || o.maxM < o.minM || !(o.muThreshold > 0) || !(o.passBand > 0)) return out;
    for (std::size_t i = 0; i < n; ++i)
        if (!std::isfinite(f[i]) || f[i] <= 0 || !std::isfinite(z[i].real()) || !std::isfinite(z[i].imag()) || std::abs(z[i]) <= 0) return out;
    const int extras = (o.fitInductance ? 1 : 0) + (o.fitCapacitance ? 1 : 0);
    const int maxM = std::min(o.maxM, static_cast<int>(n) - 2 - extras);
    if (n < 5 || maxM < o.minM) { out.status = LinKKStatus::TooFewPoints; out.verdict = "Too few points for Lin-KK"; return out; }
    const auto [fMin, fMax] = std::minmax_element(f.begin(), f.end());
    if (!(*fMax > *fMin)) { out.status = LinKKStatus::TooFewPoints; out.verdict = "Lin-KK needs a frequency range"; return out; }
    const double wMin = kTwoPi * *fMin, wMax = kTwoPi * *fMax;
    // Paper: raise M until mu <= c. mu is not monotonic in M (a few poorly placed RC elements already give negative R_k
    // from misfit), so every M is scanned and the largest M with mu > c is used, i.e. the best fit that is not
    // over-fitted; if no M qualifies, the M with the largest mu. ponytail: provisional deviation from the paper's
    // first-crossing rule; the choice is reported through M and mu.
    Fit best;
    std::vector<double> tau;
    int M = o.minM, bestM = o.minM;
    double bestMu = -1e300;
    bool reached = false;
    for (int m = o.minM; m <= maxM; ++m) {
        const auto trial = SolveFixedM(f, z, TauGrid(wMin, wMax, m), o);
        if (!trial.ok) { out.status = LinKKStatus::SolveFailed; out.verdict = "Lin-KK least squares failed"; return out; }
        if (trial.mu > o.muThreshold) { reached = true; bestM = m; bestMu = trial.mu; }
        else if (!reached && trial.mu > bestMu) { bestM = m; bestMu = trial.mu; }
    }
    M = bestM;
    tau = TauGrid(wMin, wMax, M);
    best = SolveFixedM(f, z, tau, o);
    out.M = M;
    out.mu = best.mu;
    out.tau_s = tau;
    out.Rohm = best.x[0];
    out.R_Ohm.assign(best.x.begin() + 1, best.x.begin() + 1 + M);
    std::size_t c = static_cast<std::size_t>(1 + M);
    if (o.fitInductance) out.inductance_H = best.x[c++];
    if (o.fitCapacitance) out.inverseCapacitance_1_F = best.x[c++];
    double sum = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const double w = kTwoPi * f[i];
        std::complex<double> model{out.Rohm, w * out.inductance_H - out.inverseCapacitance_1_F / w};
        for (int k = 0; k < M; ++k) model += out.R_Ohm[static_cast<std::size_t>(k)] / std::complex<double>(1., w * tau[static_cast<std::size_t>(k)]);
        const double inv = 1. / std::abs(z[i]);
        const double re = (z[i].real() - model.real()) * inv, im = (z[i].imag() - model.imag()) * inv;
        out.fit.push_back(model);
        out.residualRe.push_back(re);
        out.residualIm.push_back(im);
        sum += re * re + im * im;
        out.maxResidual = std::max({out.maxResidual, std::abs(re), std::abs(im)});
    }
    out.rmsResidual = std::sqrt(sum / (2. * static_cast<double>(n)));
    out.degreesOfFreedom = static_cast<int>(2 * n) - (1 + M + extras);
    out.sigmaRelative = out.degreesOfFreedom > 0 ? std::sqrt(sum / out.degreesOfFreedom) : std::numeric_limits<double>::quiet_NaN();
    // Noise is white, a drifting or non-stationary measurement leaves smooth residuals: the lag-1 autocorrelation separates them
    // even when the RMS is small. Ignored when the residual is negligible (noise-free data fitted to numerical precision).
    double ac = 0;
    for (const auto *part : {&out.residualRe, &out.residualIm}) {
        double mean = 0, num = 0, den = 0;
        for (double v : *part) mean += v;
        mean /= static_cast<double>(n);
        for (std::size_t i = 0; i < n; ++i) { den += ((*part)[i] - mean) * ((*part)[i] - mean); if (i + 1 < n) num += ((*part)[i] - mean) * ((*part)[i + 1] - mean); }
        ac += den > 0 ? num / den : 0.;
    }
    out.autocorrelation = ac / 2;
    out.systematic = out.rmsResidual > std::min(o.passBand / 10, o.systematicFloorMax) && out.autocorrelation > o.systematicLag1;   // a looser pass band must not hide drift
    out.pass = out.rmsResidual <= o.passBand && !out.systematic;
    out.status = LinKKStatus::Ok;
    out.verdict = out.pass ? "Kramers-Kronig consistent" : out.systematic ? "Not Kramers-Kronig consistent: systematic residuals (drift, nonlinearity or instability)" : "Residuals above the pass band (noise or inconsistency)";
    return out;
}
}
