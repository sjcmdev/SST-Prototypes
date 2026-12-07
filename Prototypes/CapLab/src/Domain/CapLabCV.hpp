#pragma once
#include "Storage/AnalysisData.hpp"
#include "Core/JobSystem/JobContext.hpp"

namespace SST::Prototypes::CapLab {
struct CVBranch { Id first_row_id=0,last_row_id=0; double first_V=0,last_V=0; };
struct CVRangeCandidate {
    AnalysisSettings settings;
    CVRangeQuality quality;
    double N_m3=0,V_b_V=0,slope=0,intercept=0;
};
enum class CVProposalStatus { Ready, NeedsInput };
struct CVRangeProposal {
    CVProposalStatus status=CVProposalStatus::NeedsInput;
    AnalysisSettings settings;
    std::vector<CVRangeCandidate> candidates;
    std::vector<std::string> reasons;
    int scanned_windows=0;
    bool experimental=true;
};
std::vector<CVBranch> CVBranches(const AnalysisMeasurementData& measurement);
CVRangeProposal SuggestCVRange(const AnalysisMeasurementData&,const AnalysisSettings&,JobContext&);
AnalysisResult AnalyzeCV(const AnalysisMeasurementData&,const AnalysisSettings&,const AnalysisMeasurementData&,JobContext&);
}
