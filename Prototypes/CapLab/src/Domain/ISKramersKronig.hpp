#pragma once
#include <complex>
#include <span>
#include <string>
#include <vector>

namespace SST::Prototypes::CapLab {
// Lin-KK validity test: Schonleber, Klotz, Ivers-Tiffee, Electrochim. Acta 131 (2014) 20, doi:10.1016/j.electacta.2014.01.034.
// Z(w) = R_ohm [+ j w L] [+ 1/(j w C)] + sum_{k=1..M} R_k / (1 + j w tau_k), tau_k log-spaced on [1/w_max, 1/w_min].
// Linear least squares (Householder QR) on Re/Im weighted by 1/|Z|; no nonlinear fit.
struct LinKKOptions {
    double muThreshold = 0.85;   // provisional: the paper's c = 0.85; M chosen by the mu criterion (largest M with mu > c)
    int minM = 3;
    int maxM = 50;               // also capped at N-2 so that the noise estimate keeps degrees of freedom
    bool fitInductance = true;
    bool fitCapacitance = false;
    double passBand = 0.01;      // provisional: |Z|-relative residual RMS <= 1 % passes
    double systematicFloorMax = 1e-3; // provisional: correlated residuals count above min(passBand/10, this); a looser band never hides drift
    double systematicLag1 = 0.4; // provisional: lag-1 autocorrelation of the residuals above this = systematic (drift), fail
};
enum class LinKKStatus { Ok, TooFewPoints, InvalidInput, SolveFailed };
struct LinKKResult {
    LinKKStatus status = LinKKStatus::InvalidInput;
    int M = 0;
    double mu = 1;
    double Rohm = 0, inductance_H = 0, inverseCapacitance_1_F = 0;
    std::vector<double> tau_s, R_Ohm;
    std::vector<std::complex<double>> fit;
    std::vector<double> residualRe, residualIm;   // (Z - Z_fit) / |Z|, fractions
    double rmsResidual = 0, maxResidual = 0;      // over both parts
    double autocorrelation = 0;                   // mean lag-1 autocorrelation of the Re and Im residuals (white noise: ~0, drift: ~1)
    bool systematic = false;
    double sigmaRelative = 0;                     // sqrt(sum(res^2) / (2N - nParams)): relative noise estimate
    int degreesOfFreedom = 0;
    bool pass = false;
    std::string verdict;
    // Per-point statistical sigma in Ohm for chi^2: sigmaRelative * |Z_i| (valid only when the test passed).
    std::vector<double> SigmaOhm(std::span<const std::complex<double>> z) const;
};
LinKKResult LinKK(std::span<const double> frequencyHz, std::span<const std::complex<double>> z, const LinKKOptions &options = {});
}
