#include "Domain/ISIdentifiability.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace SST::Prototypes::CapLab {
IdentifiabilityResult AnalyzeIdentifiability(const DenseMatrix &jacobian, double tolerance, double share) {
    IdentifiabilityResult out;
    const std::size_t m = jacobian.rows, n = jacobian.cols;
    if (!m || !n) return out;
    DenseMatrix a = jacobian, v(n, n);
    for (std::size_t j = 0; j < n; ++j) {
        double norm = 0;
        for (std::size_t i = 0; i < m; ++i) {
            if (!std::isfinite(a(i, j))) return out;
            norm += a(i, j) * a(i, j);
        }
        norm = std::sqrt(norm);
        for (std::size_t i = 0; i < m; ++i) a(i, j) = norm > 0 ? a(i, j) / norm : 0.;   // a zero column stays zero
        v(j, j) = 1;
    }
    // One-sided Jacobi (Hestenes): rotate column pairs until all are orthogonal; then |a_j| = sigma_j, V = right vectors.
    const double eps = std::numeric_limits<double>::epsilon();
    for (int sweep = 0; sweep < 60; ++sweep) {
        bool rotated = false;
        for (std::size_t p = 0; p + 1 < n; ++p) for (std::size_t q = p + 1; q < n; ++q) {
            double alpha = 0, beta = 0, gamma = 0;
            for (std::size_t i = 0; i < m; ++i) { alpha += a(i, p) * a(i, p); beta += a(i, q) * a(i, q); gamma += a(i, p) * a(i, q); }
            if (std::abs(gamma) <= eps * std::sqrt(alpha * beta) || gamma == 0) continue;
            rotated = true;
            const double zeta = (beta - alpha) / (2 * gamma);
            const double t = (zeta >= 0 ? 1. : -1.) / (std::abs(zeta) + std::sqrt(1 + zeta * zeta));
            const double c = 1 / std::sqrt(1 + t * t), s = c * t;
            for (std::size_t i = 0; i < m; ++i) { const double x = a(i, p), y = a(i, q); a(i, p) = c * x - s * y; a(i, q) = s * x + c * y; }
            for (std::size_t i = 0; i < n; ++i) { const double x = v(i, p), y = v(i, q); v(i, p) = c * x - s * y; v(i, q) = s * x + c * y; }
        }
        if (!rotated) break;
    }
    std::vector<double> sigma(n, 0.);
    for (std::size_t j = 0; j < n; ++j) { for (std::size_t i = 0; i < m; ++i) sigma[j] += a(i, j) * a(i, j); sigma[j] = std::sqrt(sigma[j]); }
    std::vector<std::size_t> order(n);
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](std::size_t x, std::size_t y) { return sigma[x] > sigma[y]; });
    const double top = sigma[order.front()];
    out.ok = true;
    for (const auto k : order) {
        const double ratio = top > 0 ? sigma[k] / top : 0.;
        out.singularRatios.push_back(ratio);
        if (ratio > tolerance) { ++out.rank; continue; }
        NonIdentifiableGroup g; g.singularRatio = ratio;
        for (std::size_t j = 0; j < n; ++j) if (std::abs(v(j, k)) >= share) g.columns.push_back(j);
        out.groups.push_back(std::move(g));
    }
    return out;
}
}
