#pragma once
#include "Domain/CapLabAnalysis.hpp"
#include <functional>
#include <limits>
#include <span>

// Ranking 5: Arrhenius branch tracking over temperature from the AS Gaussian components (f_t(T) with the ln f standard
// error of the fit), with proposed outliers. Everything here is a proposal: nothing is assigned to a defect, no point is
// disabled, no missing measurement is invented, and branches that cross or stay ambiguous are reported as such.
// The thresholds are provisional engineering defaults (not calibrated on lab labels); the UI shows them as such.
namespace SST::Prototypes::CapLab {
struct BranchPoint {
    Id analysis_id=0,measurement_id=0,row_id=0;
    double temperature_K=0,frequency_Hz=0;
    double ln_f_standard_error=std::numeric_limits<double>::quiet_NaN();   // NaN = unavailable
    double snr=0,width_decades=0;
};
struct BranchSettings {
    // Optional user seeds (T, f): without seeds the most prominent unassigned component starts each branch.
    std::vector<std::pair<double,double>> seeds;
    double gate_sigma=3.0;               // step accepted within this many combined sigmas of the running fit
    double sigma_floor_ln_f=0.1;         // unmodelled scatter added to every point's sigma (ln f units)
    double seed_tolerance_ln_f=1.0;      // a seed must have a component this close (ln f units)
    double max_activation_energy_eV=1.0; // first step of a branch: implied Ea must be in (0, this]
    int max_missing_layers=1;            // consecutive temperatures without a hit before the branch stops
    int min_points=3;                    // fewer points: branch is listed as too short, not proposed
    double outlier_sigma=2.0;            // leave-one-out residual flagged as a proposed outlier; beyond gate_sigma a point is not taken into a branch at all
    int max_branches=4;
};
enum class BranchStatus { Proposed, NeedsReview, TooShort };
struct BranchPointInfo {
    BranchPoint point;
    double inverse_temperature_K=0,log_rate=0;                    // x = 1/T, y = ln(omega / T^2)
    double residual=0;                                            // y - fitted y (all points)
    double loo_standardised=std::numeric_limits<double>::quiet_NaN();   // leave-one-out, NaN with fewer than 4 points
    bool proposed_outlier=false,ambiguous=false;
    std::string note;
};
struct BranchFit {
    double E_a_eV=0,prefactor=0;
    std::optional<double> E_a_standard_error_eV,prefactor_standard_error;
    int dof=0;
    bool weighted=false;
    double reduced_chi2=std::numeric_limits<double>::quiet_NaN();
};
struct ArrheniusBranch {
    int index=0;
    BranchStatus status=BranchStatus::TooShort;
    std::vector<BranchPointInfo> points;              // ascending temperature
    std::optional<BranchFit> fit;                     // all points of the branch
    std::optional<BranchFit> fit_without_outliers;    // only when outliers are proposed
    std::vector<std::string> notes;
};
struct BranchProposal {
    std::vector<ArrheniusBranch> branches;
    std::vector<BranchPoint> unassigned;
    std::vector<std::string> warnings;
    int layers=0;                                     // distinct AS measurements seen
};
// Pure function over the component list; deterministic (ties break by temperature, measurement ID, row ID).
BranchProposal TrackArrheniusBranches(std::span<const BranchPoint>,const BranchSettings& = {});
const char* BranchStatusName(BranchStatus);

// Gaussian components of the accepted, valid AS analyses of one sample (candidates with provenance "Gaussian component").
// An optional filter restricts the series (for example one bias).
std::vector<BranchPoint> CollectBranchPoints(const std::vector<AnalysisRecord>& analyses,Id sample,const std::function<bool(const AnalysisRecord&)>& filter={});

// What the user approved for one branch: becomes one defect with these points (one Undo step).
struct BranchApprovalPoint { Id analysis_id=0,measurement_id=0,row_id=0; bool enabled=true; std::optional<double> ln_frequency_standard_error; };
struct BranchApproval {
    Id sample_id=0;
    std::string name,provenance;
    std::vector<BranchApprovalPoint> points;
};
BranchApproval MakeBranchApproval(const ArrheniusBranch&,Id sample,std::string name,bool includeProposedOutliers);
// Creates the defect and its points on the project (validated like a manual defect edit). includeProposedOutliers=false adds them disabled, never drops them.
void ApproveBranch(Project&,const BranchApproval&);
}
