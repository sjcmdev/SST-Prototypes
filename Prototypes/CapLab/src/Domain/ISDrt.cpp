#include "Domain/ISDrt.hpp"
#include "Domain/ISLinearAlgebra.hpp"
#include <sst/math/signal.hpp>
#include <algorithm>
#include <cmath>
#include <limits>

namespace SST::Prototypes::CapLab {
namespace {
constexpr double kTwoPi = 6.283185307179586476925286766559;
// 5-point Gauss-Legendre on [-1, 1].
constexpr double kNode[5] = {0., .5384693101056831, -.5384693101056831, .9061798459386640, -.9061798459386640};
constexpr double kWeight[5] = {.5688888888888889, .4786286704993665, .4786286704993665, .2369268850561891, .2369268850561891};
// Integrals over one hat function centred at y0 (width delta each side) of the Re / Im kernels at angular frequency w.
void HatKernel(double w, double y0, double delta, double &re, double &im) {
    re = im = 0;
    for (int side = 0; side < 2; ++side) {
        const double a = side ? y0 : y0 - delta, b = side ? y0 + delta : y0;
        for (int g = 0; g < 5; ++g) {
            const double y = .5 * (a + b) + .5 * (b - a) * kNode[g];
            const double hat = 1. - std::abs(y - y0) / delta;
            const double x = w * std::exp(y), d = 1. + x * x;
            re += .5 * (b - a) * kWeight[g] * hat / d;
            im -= .5 * (b - a) * kWeight[g] * hat * x / d;
        }
    }
}
}

DrtResult ComputeDrt(std::span<const double> f, std::span<const std::complex<double>> z, const DrtOptions &o) {
    DrtResult out;
    const std::size_t n = f.size();
    if (z.size() != n || (o.derivativeOrder != 1 && o.derivativeOrder != 2) || o.pointsPerDecade < 3 || o.pointsPerDecade > 40 ||
        !(o.lambda >= 0) || !(o.lambdaMin > 0) || !(o.lambdaMax > o.lambdaMin) || !(o.minPeakProminence >= 0)) return out;
    double scale = 0;
    for (std::size_t i = 0; i < n; ++i) {
        if (!std::isfinite(f[i]) || f[i] <= 0 || !std::isfinite(z[i].real()) || !std::isfinite(z[i].imag())) return out;
        scale = std::max(scale, std::abs(z[i]));
    }
    if (n < 6) { out.status = DrtStatus::TooFewPoints; out.message = "DRT needs at least 6 points"; return out; }
    if (!(scale > 0)) return out;
    const auto [fMin, fMax] = std::minmax_element(f.begin(), f.end());
    if (!(*fMax > *fMin)) { out.status = DrtStatus::TooFewPoints; out.message = "DRT needs a frequency range"; return out; }
    const double ln10 = std::log(10.);
    const double yLow = std::log(1. / (kTwoPi * *fMax)) - .5 * ln10, yHigh = std::log(1. / (kTwoPi * *fMin)) + .5 * ln10;
    const std::size_t K = static_cast<std::size_t>(std::ceil((yHigh - yLow) / (ln10 / o.pointsPerDecade))) + 1;
    const double delta = (yHigh - yLow) / static_cast<double>(K - 1);
    const bool combined = o.data == DrtData::Combined;
    const bool inductance = combined && o.fitInductance;
    const std::size_t p = K + 1 + (inductance ? 1 : 0), nd = combined ? 2 * n : n;
    // Columns: gamma nodes, R_inf, [L]. Rows: Re (and Im) of z / max|Z|.
    DenseMatrix a(nd, p);
    std::vector<double> b(nd);
    for (std::size_t i = 0; i < n; ++i) {
        const double w = kTwoPi * f[i];
        for (std::size_t k = 0; k < K; ++k) {
            double re, im;
            HatKernel(w, yLow + delta * static_cast<double>(k), delta, re, im);
            a(i, k) = re;
            if (combined) a(n + i, k) = im;
        }
        a(i, K) = 1;
        if (inductance) a(n + i, K + 1) = w;
        b[i] = z[i].real() / scale;
        if (combined) b[n + i] = z[i].imag() / scale;
    }
    std::vector<double> norm(p, 1.);
    for (std::size_t j = 0; j < p; ++j) {
        double s = 0;
        for (std::size_t i = 0; i < nd; ++i) s += a(i, j) * a(i, j);
        norm[j] = s > 0 ? std::sqrt(s) : 1.;
        for (std::size_t i = 0; i < nd; ++i) a(i, j) /= norm[j];
    }
    // Penalty rows D x with the column equilibration folded in: D diag(1/norm).
    const std::size_t order = static_cast<std::size_t>(o.derivativeOrder), nr = K - order;
    DenseMatrix d(nr, p);
    for (std::size_t r = 0; r < nr; ++r) {
        if (order == 1) { d(r, r) = -1. / norm[r]; d(r, r + 1) = 1. / norm[r + 1]; }
        else { d(r, r) = 1. / norm[r]; d(r, r + 1) = -2. / norm[r + 1]; d(r, r + 2) = 1. / norm[r + 2]; }
    }
    DenseMatrix gram(p, p), penalty(p, p);
    std::vector<double> atb(p, 0.);
    for (std::size_t i = 0; i < nd; ++i) for (std::size_t j = 0; j < p; ++j) {
        atb[j] += a(i, j) * b[i];
        for (std::size_t k = j; k < p; ++k) gram(j, k) += a(i, j) * a(i, k);
    }
    for (std::size_t r = 0; r < nr; ++r) for (std::size_t j = 0; j < p; ++j) for (std::size_t k = j; k < p; ++k) penalty(j, k) += d(r, j) * d(r, k);
    for (std::size_t j = 0; j < p; ++j) for (std::size_t k = 0; k < j; ++k) { gram(j, k) = gram(k, j); penalty(j, k) = penalty(k, j); }
    double bb = 0;
    for (double v : b) bb += v * v;
    // Regularisation parameter: GCV of the unconstrained problem (as in pyDRTtools), or the caller's value.
    double lambda = o.lambda;
    if (!(lambda > 0)) {
        out.lambdaAuto = true;
        double best = std::numeric_limits<double>::infinity();
        const int steps = static_cast<int>(std::ceil(4 * std::log10(o.lambdaMax / o.lambdaMin)));
        for (int s = 0; s <= steps; ++s) {
            const double l = o.lambdaMin * std::pow(10., .25 * s);
            DenseMatrix m = gram, inv;
            for (std::size_t j = 0; j < p; ++j) { for (std::size_t k = 0; k < p; ++k) m(j, k) += l * penalty(j, k); m(j, j) += 1e-12; }
            if (!InvertSymmetricPositive(m, inv)) continue;
            double rss = bb, trace = 0;
            // rss = |b|^2 - 2 x.atb + x.G.x with x = inv atb; trace(H) = trace(inv G).
            std::vector<double> x(p, 0.);
            for (std::size_t j = 0; j < p; ++j) for (std::size_t k = 0; k < p; ++k) x[j] += inv(j, k) * atb[k];
            for (std::size_t j = 0; j < p; ++j) {
                double gx = 0;
                for (std::size_t k = 0; k < p; ++k) gx += gram(j, k) * x[k];
                rss += x[j] * (gx - 2 * atb[j]);
                for (std::size_t k = 0; k < p; ++k) trace += inv(j, k) * gram(k, j);
            }
            const double denominator = static_cast<double>(nd) - trace;
            if (!(denominator > 1e-9) || !(rss > 0)) continue;
            const double gcv = static_cast<double>(nd) * rss / (denominator * denominator);
            out.lambdaGrid.push_back(l); out.gcv.push_back(gcv);
            if (gcv < best) { best = gcv; lambda = l; }
        }
        if (!(lambda > 0)) { out.status = DrtStatus::SolveFailed; out.message = "GCV found no admissible regularisation parameter"; return out; }
    }
    out.lambda = lambda;
    DenseMatrix aug(nd + nr, p);
    std::vector<double> rhs(nd + nr, 0.);
    const double root = std::sqrt(lambda);
    for (std::size_t i = 0; i < nd; ++i) { for (std::size_t j = 0; j < p; ++j) aug(i, j) = a(i, j); rhs[i] = b[i]; }
    for (std::size_t r = 0; r < nr; ++r) for (std::size_t j = 0; j < p; ++j) aug(nd + r, j) = root * d(r, j);
    const auto sol = SolveNonNegativeLeastSquares(aug, rhs);
    if (!sol.ok) { out.status = DrtStatus::SolveFailed; out.message = "NNLS failed"; return out; }
    std::vector<double> x(p);
    for (std::size_t j = 0; j < p; ++j) x[j] = sol.x[j] / norm[j];
    out.Rinf_Ohm = x[K] * scale;
    out.inductance_H = inductance ? x[K + 1] * scale : 0.;
    for (std::size_t k = 0; k < K; ++k) {
        out.tau_s.push_back(std::exp(yLow + delta * static_cast<double>(k)));
        out.gamma_Ohm.push_back(x[k] * scale);
    }
    double sum = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const double w = kTwoPi * f[i];
        std::complex<double> model{out.Rinf_Ohm, w * out.inductance_H};
        for (std::size_t k = 0; k < K; ++k) {
            double re, im;
            HatKernel(w, yLow + delta * static_cast<double>(k), delta, re, im);
            model += out.gamma_Ohm[k] * std::complex<double>(re, im);
        }
        const double inv = 1. / std::abs(z[i]);
        out.fit.push_back(model);
        out.residualRe.push_back((z[i].real() - model.real()) * inv);
        out.residualIm.push_back((z[i].imag() - model.imag()) * inv);
        sum += out.residualRe.back() * out.residualRe.back() + out.residualIm.back() * out.residualIm.back();
    }
    out.rmsResidual = std::sqrt(sum / (2. * static_cast<double>(n)));
    // Peaks: local maxima of gamma above the prominence threshold; R = area valley to valley.
    const double top = *std::max_element(out.gamma_Ohm.begin(), out.gamma_Ohm.end());
    if (top > 0) {
        const auto candidates = sst::math::findPeaks(out.gamma_Ohm, 1.);
        const auto prominence = sst::math::peakProminences(out.gamma_Ohm, candidates);
        std::vector<std::size_t> kept;
        for (std::size_t c = 0; c < candidates.size(); ++c) if (prominence[c] >= o.minPeakProminence * top) kept.push_back(candidates[c]);
        for (std::size_t c = 0; c < kept.size(); ++c) {
            const std::size_t at = kept[c];
            std::size_t left = 0, right = K - 1;
            if (c > 0) left = static_cast<std::size_t>(std::min_element(out.gamma_Ohm.begin() + kept[c - 1], out.gamma_Ohm.begin() + at + 1) - out.gamma_Ohm.begin());
            if (c + 1 < kept.size()) right = static_cast<std::size_t>(std::min_element(out.gamma_Ohm.begin() + at, out.gamma_Ohm.begin() + kept[c + 1] + 1) - out.gamma_Ohm.begin());
            DrtPeak peak;
            for (std::size_t k = left; k < right; ++k) peak.R_Ohm += .5 * (out.gamma_Ohm[k] + out.gamma_Ohm[k + 1]) * delta;
            double shift = 0;
            if (at > 0 && at + 1 < K) {
                const double lo = out.gamma_Ohm[at - 1], mid = out.gamma_Ohm[at], hi = out.gamma_Ohm[at + 1], curvature = lo - 2 * mid + hi;
                if (curvature < 0) shift = std::clamp(.5 * (lo - hi) / curvature, -1., 1.);
            }
            peak.tau_s = std::exp(yLow + delta * (static_cast<double>(at) + shift));
            peak.frequency_Hz = 1. / (kTwoPi * peak.tau_s);
            peak.gamma_Ohm = out.gamma_Ohm[at];
            peak.atGridEdge = at <= 1 || at + 2 >= K;
            out.peaks.push_back(peak);
        }
    }
    out.status = DrtStatus::Ok;
    return out;
}
}
