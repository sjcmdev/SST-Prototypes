#pragma once
#include <cstddef>
#include <span>
#include <vector>

namespace SST::Prototypes::CapLab {
// Small dense helpers for the IS automation (Lin-KK, DRT, LM). Row-major, no allocation per call beyond the result.
// ponytail: these are generic numerics; candidates for SST-Math once a second consumer exists.
struct DenseMatrix {
    std::size_t rows = 0, cols = 0;
    std::vector<double> a;
    DenseMatrix() = default;
    DenseMatrix(std::size_t r, std::size_t c) : rows(r), cols(c), a(r * c, 0.) {}
    double &operator()(std::size_t r, std::size_t c) { return a[r * cols + c]; }
    double operator()(std::size_t r, std::size_t c) const { return a[r * cols + c]; }
};
struct LeastSquaresSolution {
    std::vector<double> x;
    std::size_t rank = 0;
    bool ok = false;
};
// min ||A x - b||_2 by Householder QR with column pivoting. Columns are equilibrated first; columns beyond the
// numerical rank (|R_ii| <= eps*max(m,n)*|R_00|, the numpy.linalg.lstsq threshold) get x = 0 (basic solution).
LeastSquaresSolution SolveLeastSquares(const DenseMatrix &a, std::span<const double> b);
// Lawson-Hanson active-set NNLS: min ||A x - b||_2 subject to x >= 0.
LeastSquaresSolution SolveNonNegativeLeastSquares(const DenseMatrix &a, std::span<const double> b, int maxIterations = 0);
// Cholesky solve of the symmetric positive definite system A x = b. Returns false when A is not positive definite.
bool SolveSymmetricPositive(DenseMatrix a, std::span<const double> b, std::vector<double> &x);
// Inverse of a symmetric positive definite matrix; false when not positive definite.
bool InvertSymmetricPositive(const DenseMatrix &a, DenseMatrix &inverse);
}
