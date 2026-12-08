#include "Domain/ISLevenbergMarquardt.hpp"
#include "Domain/ISLinearAlgebra.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace SST::Prototypes::CapLab {
LmResult LevenbergMarquardt(const LmResidual &f, std::size_t m, std::span<const double> start,
    std::span<const double> lower, std::span<const double> upper, const LmOptions &o) {
    LmResult out;
    const std::size_t n = start.size();
    out.x.assign(start.begin(), start.end());
    out.cost = std::numeric_limits<double>::infinity();
    if (!f || !m || !n || lower.size() != n || upper.size() != n) { out.failed = true; return out; }
    for (std::size_t j = 0; j < n; ++j) out.x[j] = std::clamp(out.x[j], lower[j], upper[j]);
    std::vector<double> r(m), rp(m), rm(m), rn(m);
    auto cost = [](const std::vector<double> &v) { double s = 0; for (double e : v) s += e * e; return s; };
    ++out.evaluations;
    if (!f(out.x, r)) { out.failed = true; return out; }
    out.cost = cost(r);
    if (!std::isfinite(out.cost)) { out.failed = true; return out; }
    double lambda = 1e-3;
    DenseMatrix jac(m, n);
    for (int it = 0; it < o.maxIterations; ++it) {
        if (out.cost <= o.targetCost) { out.converged = true; break; }
        // Central-difference Jacobian; one-sided at a bound, zero column when the step is invalid.
        for (std::size_t j = 0; j < n; ++j) {
            const double h = 1e-6 * std::max(1., std::abs(out.x[j]));
            std::vector<double> xp = out.x, xm = out.x;
            xp[j] = std::min(upper[j], out.x[j] + h); xm[j] = std::max(lower[j], out.x[j] - h);
            const double span = xp[j] - xm[j];
            out.evaluations += 2;
            const bool okp = span > 0 && f(xp, rp), okm = span > 0 && f(xm, rm);
            for (std::size_t i = 0; i < m; ++i) jac(i, j) = okp && okm ? (rp[i] - rm[i]) / span : 0.;
        }
        std::vector<double> g(n, 0.);
        DenseMatrix jtj(n, n);
        for (std::size_t i = 0; i < m; ++i) for (std::size_t a = 0; a < n; ++a) {
            g[a] += jac(i, a) * r[i];
            for (std::size_t b = a; b < n; ++b) jtj(a, b) += jac(i, a) * jac(i, b);
        }
        for (std::size_t a = 0; a < n; ++a) for (std::size_t b = 0; b < a; ++b) jtj(a, b) = jtj(b, a);
        // Parameters pinned at a bound with the gradient pushing outwards leave the step.
        std::vector<std::size_t> free;
        for (std::size_t a = 0; a < n; ++a) {
            const bool atLow = out.x[a] <= lower[a] && g[a] > 0, atHigh = out.x[a] >= upper[a] && g[a] < 0;
            if (!atLow && !atHigh && jtj(a, a) > 0) free.push_back(a);
        }
        if (free.empty()) { out.converged = true; break; }
        bool accepted = false;
        double biggest = 0, newCost = out.cost;
        for (int attempt = 0; attempt < 14 && !accepted; ++attempt) {
            DenseMatrix a(free.size(), free.size());
            std::vector<double> rhs(free.size()), step;
            for (std::size_t p = 0; p < free.size(); ++p) {
                rhs[p] = -g[free[p]];
                for (std::size_t q = 0; q < free.size(); ++q) a(p, q) = jtj(free[p], free[q]);
                a(p, p) += lambda * std::max(jtj(free[p], free[p]), 1e-30);
            }
            if (!SolveSymmetricPositive(a, rhs, step)) { lambda *= 10; continue; }
            std::vector<double> xn = out.x;
            biggest = 0;
            for (std::size_t p = 0; p < free.size(); ++p) {
                const auto j = free[p];
                xn[j] = std::clamp(out.x[j] + step[p], lower[j], upper[j]);
                biggest = std::max(biggest, std::abs(xn[j] - out.x[j]));
            }
            ++out.evaluations;
            if (f(xn, rn)) {
                newCost = cost(rn);
                if (std::isfinite(newCost) && newCost < out.cost) {
                    accepted = true; out.x = xn; r = rn;
                }
            }
            if (!accepted) lambda *= 4;
        }
        ++out.iterations;
        if (!accepted) { out.converged = true; break; }   // no downhill step at any damping: at a (local) minimum
        const double decrease = out.cost - newCost;
        out.cost = newCost;
        lambda = std::max(lambda / 3, 1e-12);
        if (out.cost <= o.targetCost || decrease <= o.costTolerance * out.cost || biggest <= o.stepTolerance) {
            out.converged = true; break;
        }
    }
    return out;
}
}
