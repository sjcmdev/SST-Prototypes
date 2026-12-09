#pragma once
#include <functional>
#include <span>
#include <vector>

namespace SST::Prototypes::CapLab {
// Bounded Levenberg-Marquardt (Marquardt diagonal scaling, projected steps) for min sum r_i(x)^2.
// The Jacobian is taken by central differences (the circuit evaluator has no analytic derivatives).
// The residual callback returns false for an invalid point (treated as a rejected step); it may throw to cancel.
using LmResidual = std::function<bool(std::span<const double>, std::span<double>)>;
struct LmOptions {
    int maxIterations = 200;
    double costTolerance = 1e-12;   // relative cost decrease
    double stepTolerance = 1e-10;   // max |step| in the caller's coordinates
    double targetCost = 0;          // stop when the cost reaches this value
    double gradientTolerance = 1e-6; // stationary when every free column of J is this close to orthogonal to r (cosine)
};
// Why the iteration stopped. Only the first four are convergence; DampingExhausted means no damping produced a
// downhill step while the projected gradient was still large (rough/invalid region), so the point is NOT a minimum.
enum class LmStop { TargetCost, CostTolerance, StepTolerance, Stationary, DampingExhausted, MaxIterations, InvalidStart };
const char *LmStopName(LmStop stop);
struct LmResult {
    std::vector<double> x;
    double cost = 0;
    double projectedGradient = 0;              // max |J_j . r| / (|J_j| |r|) over parameters not pinned at a bound (scale-free)
    int iterations = 0, evaluations = 0;
    LmStop stop = LmStop::MaxIterations;
    bool converged = false, failed = false;   // failed: the start point itself was invalid
};
LmResult LevenbergMarquardt(const LmResidual &residual, std::size_t residualCount, std::span<const double> start,
    std::span<const double> lower, std::span<const double> upper, const LmOptions &options = {});
}
