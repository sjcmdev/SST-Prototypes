#pragma once
#include "Domain/ISLinearAlgebra.hpp"
#include <cstddef>
#include <vector>

namespace SST::Prototypes::CapLab {
// Local structural identifiability of a least-squares fit from its Jacobian (rows = weighted residuals, cols = free
// parameters). Columns are normalised to unit length first, so the answer does not depend on units or coordinates
// (ln p vs p/scale), then a one-sided Jacobi SVD (accurate for small singular values, unlike eigenvalues of J^T J).
// A direction v with sigma / sigma_max <= tolerance is a parameter combination the data cannot resolve; the
// parameters carrying it (|v_j| >= share) are reported as one group, e.g. {R1, R2} for two RC arcs with equal tau.
// Practical determinability against noise is NOT judged here: that is the covariance (relative sigma, correlation).
struct NonIdentifiableGroup {
    std::vector<std::size_t> columns;   // indices into the Jacobian columns
    double singularRatio = 0;           // sigma_k / sigma_max of the unresolved direction
};
struct IdentifiabilityResult {
    std::vector<double> singularRatios;   // sorted descending, sigma_k / sigma_max
    std::vector<NonIdentifiableGroup> groups;
    std::size_t rank = 0;
    bool ok = false;                      // false: empty or non-finite Jacobian
};
IdentifiabilityResult AnalyzeIdentifiability(const DenseMatrix &jacobian, double tolerance = 1e-7, double share = .2);
}
