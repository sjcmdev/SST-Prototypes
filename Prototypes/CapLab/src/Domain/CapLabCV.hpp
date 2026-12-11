#pragma once
#include "Storage/AnalysisData.hpp"
#include "Core/JobSystem/JobContext.hpp"

namespace SST::Prototypes::CapLab {
struct CVBranch { Id first_row_id=0,last_row_id=0; double first_V=0,last_V=0; };
struct CVRangeCandidate {
    AnalysisSettings settings;
    CVRangeQuality quality;
    // V_int_V: fitted intercept of (A/C)^2 = 0, not a built-in voltage (Vbi needs a named model, see AnalysisSettings::vbi_model).
    double N_m3=0,V_int_V=0,slope=0,intercept=0;
    double extrapolation_V=0;  // distance from the nearest fitted-window edge to V_int_V
    // 1 standard error of this window (residual covariance; area/material fixed); empty without residual dof.
    std::optional<double> N_standard_error_m3,V_int_standard_error_V;
};
enum class CVProposalStatus { Ready, NeedsInput };
struct CVRangeProposal {
    CVProposalStatus status=CVProposalStatus::NeedsInput;
    AnalysisSettings settings;
    std::vector<CVRangeCandidate> candidates;
    std::vector<std::string> reasons;
    int scanned_windows=0;
    // Selection uncertainty: spread of N and Vint over the admissible candidates (different windows, same data).
    double N_spread_relative=0,V_int_spread_V=0;
    bool experimental=true;
    bool conditional=false;  // Ready but Vint holds only under stated conditions (one frequency, no settling time, unchecked Rs)
};
std::vector<CVBranch> CVBranches(const AnalysisMeasurementData& measurement);
CVRangeProposal SuggestCVRange(const AnalysisMeasurementData&,const AnalysisSettings&,JobContext&);
// Vbi from the fitted intercept by the named model; empty when no model is chosen or its input (T) is missing.
std::optional<double> CVBuiltInVoltage(double V_int_V,const std::string& model,std::optional<double> temperature_K,double kappa_eV_K);
AnalysisResult AnalyzeCV(const AnalysisMeasurementData&,const AnalysisSettings&,const AnalysisMeasurementData&,JobContext&);
}
