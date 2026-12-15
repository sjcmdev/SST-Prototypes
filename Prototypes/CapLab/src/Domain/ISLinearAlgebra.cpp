#include "Domain/ISLinearAlgebra.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace SST::Prototypes::CapLab {
LeastSquaresSolution SolveLeastSquares(const DenseMatrix &a, std::span<const double> b) {
    LeastSquaresSolution out;
    const std::size_t m = a.rows, n = a.cols;
    out.x.assign(n, 0.);
    if (!m || !n || b.size() != m) return out;
    DenseMatrix r = a;
    std::vector<double> qtb(b.begin(), b.end()), scale(n, 0.);
    std::vector<std::size_t> perm(n);
    std::iota(perm.begin(), perm.end(), std::size_t{0});
    for (std::size_t j = 0; j < n; ++j) {
        double s = 0;
        for (std::size_t i = 0; i < m; ++i) s += r(i, j) * r(i, j);
        s = std::sqrt(s);
        if (!std::isfinite(s)) return out;
        scale[j] = s > 0 ? s : 1.;
        for (std::size_t i = 0; i < m; ++i) r(i, j) /= scale[j];
    }
    for (double v : qtb) if (!std::isfinite(v)) return out;
    const std::size_t steps = std::min(m, n);
    for (std::size_t k = 0; k < steps; ++k) {
        std::size_t pivot = k;
        double best = -1;
        for (std::size_t j = k; j < n; ++j) {
            double s = 0;
            for (std::size_t i = k; i < m; ++i) s += r(i, j) * r(i, j);
            if (s > best) { best = s; pivot = j; }
        }
        if (pivot != k) {
            for (std::size_t i = 0; i < m; ++i) std::swap(r(i, k), r(i, pivot));
            std::swap(perm[k], perm[pivot]);
        }
        double alpha = 0;
        for (std::size_t i = k; i < m; ++i) alpha += r(i, k) * r(i, k);
        alpha = std::sqrt(alpha);
        if (!(alpha > 0)) break;
        const double beta = r(k, k) > 0 ? -alpha : alpha;
        std::vector<double> v(m - k);
        for (std::size_t i = k; i < m; ++i) v[i - k] = r(i, k);
        v[0] -= beta;
        double vv = 0;
        for (double e : v) vv += e * e;
        if (vv > 0) {
            for (std::size_t c = k; c < n; ++c) {
                double dot = 0;
                for (std::size_t i = k; i < m; ++i) dot += v[i - k] * r(i, c);
                const double f = 2 * dot / vv;
                for (std::size_t i = k; i < m; ++i) r(i, c) -= f * v[i - k];
            }
            double dot = 0;
            for (std::size_t i = k; i < m; ++i) dot += v[i - k] * qtb[i];
            const double f = 2 * dot / vv;
            for (std::size_t i = k; i < m; ++i) qtb[i] -= f * v[i - k];
        }
    }
    const double threshold = std::numeric_limits<double>::epsilon() * static_cast<double>(std::max(m, n)) * std::abs(r(0, 0));
    std::size_t rank = 0;
    while (rank < steps && std::abs(r(rank, rank)) > threshold) ++rank;
    std::vector<double> y(rank, 0.);
    for (std::size_t k = rank; k-- > 0;) {
        double s = qtb[k];
        for (std::size_t c = k + 1; c < rank; ++c) s -= r(k, c) * y[c];
        y[k] = s / r(k, k);
    }
    for (std::size_t k = 0; k < rank; ++k) out.x[perm[k]] = y[k] / scale[perm[k]];
    out.rank = rank;
    out.ok = std::all_of(out.x.begin(), out.x.end(), [](double v) { return std::isfinite(v); });
    return out;
}

LeastSquaresSolution SolveNonNegativeLeastSquares(const DenseMatrix &a, std::span<const double> b, int maxIterations) {
    LeastSquaresSolution out;
    const std::size_t m = a.rows, n = a.cols;
    out.x.assign(n, 0.);
    if (!m || !n || b.size() != m) return out;
    if (maxIterations <= 0) maxIterations = static_cast<int>(3 * n + 10);
    std::vector<char> passive(n, 0);
    std::vector<double> x(n, 0.), w(n), residual(b.begin(), b.end());
    auto gradient = [&] {
        for (std::size_t i = 0; i < m; ++i) {
            double s = b[i];
            for (std::size_t j = 0; j < n; ++j) s -= a(i, j) * x[j];
            residual[i] = s;
        }
        for (std::size_t j = 0; j < n; ++j) {
            double s = 0;
            for (std::size_t i = 0; i < m; ++i) s += a(i, j) * residual[i];
            w[j] = s;
        }
    };
    gradient();
    double wMax0 = 0;
    for (double v : w) wMax0 = std::max(wMax0, std::abs(v));
    const double tolerance = 1e-12 * std::max(wMax0, std::numeric_limits<double>::min());
    // Solves the unconstrained problem on the passive columns, scattered back into a full-length vector.
    auto passiveSolve = [&](std::vector<double> &s) {
        std::vector<std::size_t> idx;
        for (std::size_t j = 0; j < n; ++j) if (passive[j]) idx.push_back(j);
        DenseMatrix sub(m, idx.size());
        for (std::size_t i = 0; i < m; ++i) for (std::size_t k = 0; k < idx.size(); ++k) sub(i, k) = a(i, idx[k]);
        const auto sol = SolveLeastSquares(sub, b);
        s.assign(n, 0.);
        for (std::size_t k = 0; k < idx.size(); ++k) s[idx[k]] = sol.x[k];
        return sol.ok;
    };
    for (int outer = 0; outer < maxIterations; ++outer) {
        std::size_t t = n;
        double wt = tolerance;
        for (std::size_t j = 0; j < n; ++j) if (!passive[j] && w[j] > wt) { wt = w[j]; t = j; }
        if (t == n) break;
        passive[t] = 1;
        for (int inner = 0; inner < maxIterations; ++inner) {
            std::vector<double> s;
            if (!passiveSolve(s)) return out;
            bool feasible = true;
            for (std::size_t j = 0; j < n; ++j) if (passive[j] && s[j] <= 0) feasible = false;
            if (feasible) { x = s; break; }
            double alpha = 1;
            for (std::size_t j = 0; j < n; ++j) if (passive[j] && s[j] <= 0) alpha = std::min(alpha, x[j] / (x[j] - s[j]));
            for (std::size_t j = 0; j < n; ++j) x[j] += alpha * (s[j] - x[j]);
            for (std::size_t j = 0; j < n; ++j) if (passive[j] && x[j] <= 1e-14 * (1 + std::abs(s[j]))) { passive[j] = 0; x[j] = 0; }
        }
        gradient();
    }
    out.x = x;
    out.rank = static_cast<std::size_t>(std::count(passive.begin(), passive.end(), char{1}));
    out.ok = true;
    return out;
}

namespace {
bool Factor(DenseMatrix &a) {
    const std::size_t n = a.rows;
    for (std::size_t j = 0; j < n; ++j) {
        double d = a(j, j);
        for (std::size_t k = 0; k < j; ++k) d -= a(j, k) * a(j, k);
        if (!(d > 0) || !std::isfinite(d)) return false;
        a(j, j) = std::sqrt(d);
        for (std::size_t i = j + 1; i < n; ++i) {
            double s = a(i, j);
            for (std::size_t k = 0; k < j; ++k) s -= a(i, k) * a(j, k);
            a(i, j) = s / a(j, j);
        }
    }
    return true;
}
void Substitute(const DenseMatrix &l, std::vector<double> &x) {
    const std::size_t n = l.rows;
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t k = 0; k < i; ++k) x[i] -= l(i, k) * x[k];
        x[i] /= l(i, i);
    }
    for (std::size_t i = n; i-- > 0;) {
        for (std::size_t k = i + 1; k < n; ++k) x[i] -= l(k, i) * x[k];
        x[i] /= l(i, i);
    }
}
}
bool SolveSymmetricPositive(DenseMatrix a, std::span<const double> b, std::vector<double> &x) {
    if (a.cols != a.rows || b.size() != a.rows || !Factor(a)) return false;
    x.assign(b.begin(), b.end());
    Substitute(a, x);
    return true;
}

bool InvertSymmetricPositive(const DenseMatrix &a, DenseMatrix &inverse) {
    const std::size_t n = a.rows;
    inverse = DenseMatrix(n, n);
    DenseMatrix l = a;
    if (a.cols != n || !Factor(l)) return false;
    std::vector<double> column(n);
    for (std::size_t j = 0; j < n; ++j) {
        std::fill(column.begin(), column.end(), 0.);
        column[j] = 1;
        Substitute(l, column);
        for (std::size_t i = 0; i < n; ++i) inverse(i, j) = column[i];
    }
    return true;
}
}
