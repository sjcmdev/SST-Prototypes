#pragma once
#include "Storage/AnalysisData.hpp"
#include "Core/JobSystem/JobContext.hpp"

namespace SST::Prototypes::CapLab {
struct CVBranch { Id first_row_id=0,last_row_id=0; double first_V=0,last_V=0; };
struct CVRangeCandidate {
    AnalysisSettings settings;
    CVRangeQuality quality;
    double N_m3=0,V_b_V=0,slope=0,intercept=0;
    // 1 standard error of this window (residual covariance; area/material fixed); empty without residual dof.
    std::optional<double> N_standard_error_m3,V_b_standard_error_V;
};
enum class CVProposalStatus { Ready, NeedsInput };
struct CVRangeProposal {
    CVProposalStatus status=CVProposalStatus::NeedsInput;
    AnalysisSettings settings;
    std::vector<CVRangeCandidate> candidates;
    std::vector<std::string> reasons;
    int scanned_windows=0;
    // Selection uncertainty: spread of N and Vb over the admissible candidates (different windows, same data).
    double N_spread_relative=0,V_b_spread_V=0;
    bool experimental=true;
};
std::vector<CVBranch> CVBranches(const AnalysisMeasurementData& measurement);
CVRangeProposal SuggestCVRange(const AnalysisMeasurementData&,const AnalysisSettings&,JobContext&);
AnalysisResult AnalyzeCV(const AnalysisMeasurementData&,const AnalysisSettings&,const AnalysisMeasurementData&,JobContext&);
}
