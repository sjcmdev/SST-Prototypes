#pragma once
#include <complex>
#include <span>
#include <string>
#include <vector>

namespace SST::Prototypes::CapLab {
// Distribution of relaxation times, Tikhonov-regularised and non-negative (Wan, Saccoccio, Chen, Ciucci, Electrochim. Acta 184 (2015) 483):
// Z(w) = R_inf [+ j w L] + integral gamma(ln tau) / (1 + j w tau) d ln tau, gamma >= 0, gamma(ln tau) = sum_k x_k hat_k(ln tau)
// (piecewise-linear hats on a uniform ln tau grid), min ||A x - z||^2 + lambda ||D x||^2 by Lawson-Hanson NNLS.
// z is normalised by max|Z| so that lambda is dimensionless.
enum class DrtData { Real, Combined };   // real part only, or Re and Im stacked
struct DrtOptions {
    DrtData data = DrtData::Combined;
    int derivativeOrder = 1;            // penalty on the 1st (default) or 2nd difference of gamma
    double lambda = 0;                  // > 0: manual regularisation; 0: chosen by GCV on the unconstrained problem
    double lambdaMin = 1e-8, lambdaMax = 1e1;   // GCV search range (log grid, 4 points per decade)
    int pointsPerDecade = 10;           // tau grid; extended by half a decade beyond 1/w_max and 1/w_min
    bool fitInductance = true;          // Combined only
    double minPeakProminence = .05;     // provisional: peak prominence relative to the largest gamma
};
struct DrtPeak {
    double tau_s = 0, frequency_Hz = 0;
    double R_Ohm = 0;                   // integral of gamma over the peak (valley to valley)
    double gamma_Ohm = 0;               // gamma at the apex
    bool atGridEdge = false;
};
enum class DrtStatus { Ok, TooFewPoints, InvalidInput, SolveFailed };
struct DrtResult {
    DrtStatus status = DrtStatus::InvalidInput;
    std::vector<double> tau_s, gamma_Ohm;   // gamma per unit ln tau [Ohm]
    double Rinf_Ohm = 0, inductance_H = 0;
    double lambda = 0;
    bool lambdaAuto = false;
    std::vector<double> lambdaGrid, gcv;    // the GCV curve (empty for a manual lambda)
    std::vector<std::complex<double>> fit;
    std::vector<double> residualRe, residualIm;   // (Z - Z_fit) / |Z|
    double rmsResidual = 0;
    std::vector<DrtPeak> peaks;             // ascending tau; their count is the number of time constants
    std::string message;
};
DrtResult ComputeDrt(std::span<const double> frequencyHz, std::span<const std::complex<double>> z, const DrtOptions &options = {});
}
