#include "Domain/ISLevenbergMarquardt.hpp"
#include "Domain/ISLinearAlgebra.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace SST::Prototypes::CapLab {
const char *LmStopName(LmStop stop) {
    switch (stop) {
    case LmStop::TargetCost: return "score_tolerance";
    case LmStop::CostTolerance: return "cost_tolerance";
    case LmStop::StepTolerance: return "step_tolerance";
    case LmStop::Stationary: return "stationary";
    case LmStop::DampingExhausted: return "damping_exhausted";
    case LmStop::MaxIterations: return "max_iterations";
    case LmStop::InvalidStart: return "invalid_start";
    }
    return "max_iterations";
}
LmResult LevenbergMarquardt(const LmResidual &f, std::size_t m, std::span<const double> start,
    std::span<const double> lower, std::span<const double> upper, const LmOptions &o) {
    LmResult out;
    const std::size_t n = start.size();
    out.x.assign(start.begin(), start.end());
    out.cost = std::numeric_limits<double>::infinity();
    auto invalidStart = [&] { out.failed = true; out.stop = LmStop::InvalidStart; return out; };
    if (!f || !m || !n || lower.size() != n || upper.size() != n) return invalidStart();
    for (std::size_t j = 0; j < n; ++j) out.x[j] = std::clamp(out.x[j], lower[j], upper[j]);
    std::vector<double> r(m), rp(m), rm(m), rn(m);
    auto cost = [](const std::vector<double> &v) { double s = 0; for (double e : v) s += e * e; return s; };
    ++out.evaluations;
    if (!f(out.x, r)) return invalidStart();
    out.cost = cost(r);
    if (!std::isfinite(out.cost)) return invalidStart();
    double lambda = 1e-3;
    DenseMatrix jac(m, n);
    auto finish = [&](LmStop stop) {
        out.stop = stop;
        out.converged = stop == LmStop::TargetCost || stop == LmStop::CostTolerance || stop == LmStop::StepTolerance || stop == LmStop::Stationary;
    };
    finish(LmStop::MaxIterations);
    for (int it = 0; it < o.maxIterations; ++it) {
        if (out.cost <= o.targetCost) { finish(LmStop::TargetCost); break; }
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
        // Scale-free stationarity: cosine between r and each free Jacobian column (independent of units and weights).
        out.projectedGradient = 0;
        for (const auto a : free) out.projectedGradient = std::max(out.projectedGradient, std::abs(g[a]) / std::sqrt(jtj(a, a) * out.cost));
        if (free.empty() || out.projectedGradient <= o.gradientTolerance) { finish(LmStop::Stationary); break; }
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
        // No downhill step at any damping although the gradient is not small: not a minimum (kink, invalid region,
        // or Jacobian noise). Reported as such, never as convergence.
        if (!accepted) { finish(LmStop::DampingExhausted); break; }
        const double decrease = out.cost - newCost;
        out.cost = newCost;
        lambda = std::max(lambda / 3, 1e-12);
        if (out.cost <= o.targetCost) { finish(LmStop::TargetCost); break; }
        if (decrease <= o.costTolerance * out.cost) { finish(LmStop::CostTolerance); break; }
        if (biggest <= o.stepTolerance) { finish(LmStop::StepTolerance); break; }
    }
    return out;
}
}
