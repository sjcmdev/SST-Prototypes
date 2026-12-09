#pragma once
#include "Domain/CapLabIS.hpp"
#include <string>
#include <vector>

namespace SST::Prototypes::CapLab {
// IS circuit shortlist (isshort1, owner 12-09): fit a small, physically motivated library of thin-film-cell circuits
// to one measured spectrum and rank them. Library: Rs + 1..maxArcs x (R || C or R || CPE), permutation duplicates removed
// (only the number of CPE arcs matters), optionally with a series inductor L when the spectrum is inductive at high f.
// No open topology search. Each candidate is fitted by FitIS (LM, user + DRT starts), so it carries FitIS's
// convergence status and identifiability diagnostics; only candidates that converged, are locally identifiable, have a
// unique minimum across starts and a valid covariance are ranked.
// Ranking: AICc on the 2N real residuals with ONE error model for all candidates:
//   known noise (sigma_absolute): AICc = chi^2 + 2k + 2k(k+1)/(m-k-1)
//   estimated scale (default):    AICc = m ln(RSS/m) + 2k' + 2k'(k'+1)/(m-k'-1), k' = k + 1 (the scale)
// AICc is an approximation for regular identifiable models; ties (Delta AICc < 2) are shown, never broken silently.
// A good fit does not prove a mechanism: several circuits can describe the same spectrum.
struct ISShortlistOptions {
    int maxArcs = 3;                 // 1..3
    int inductor = -1;               // -1 automatic (inductive high-frequency tail), 0 never, 1 always
    int starts = 4;                  // FitIS multistart (user start + DRT assignments)
    double floor_Ohm = 1;
    double frequencyMin_Hz = 0, frequencyMax_Hz = 1e300;
    std::vector<double> sigma_Ohm;   // optional, one per measurement row (e.g. Lin-KK estimate)
    bool sigmaAbsolute = false;      // true only for a stated, known noise level
    bool parallel = true;            // one candidate per worker (independent fits, deterministic results)
};
struct ISShortlistEntry {
    std::string topology;
    std::size_t freeParameters = 0, residuals = 0;
    double score = 0, aicc = 0, deltaAicc = 0, weight = 0, ms = 0;
    std::string stop, covarianceStatus, error;
    std::vector<std::string> flags;   // FitIS diagnostic codes (is_*) of this candidate
    bool eligible = false, tie = false;
    CircuitRecord fitted;
};
std::vector<std::string> ISShortlistTopologies(int maxArcs, bool inductor);
double ISAicc(double score, std::size_t residuals, std::size_t parameters, bool knownNoise);
// Fills eligible/aicc/deltaAicc/weight/tie and sorts: eligible by AICc first, then the rest by score.
void RankISShortlist(std::vector<ISShortlistEntry> &entries, bool knownNoise);
std::vector<ISShortlistEntry> RunISShortlist(const AnalysisMeasurementData &measurement, const ISShortlistOptions &options, JobContext &context);
}
