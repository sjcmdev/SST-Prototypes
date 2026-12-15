#pragma once
#include "Domain/CapLabAnalysis.hpp"
#include <map>
#include <span>

// Ranking 4: which approved CV / Arrhenius / DLCP / width sources may feed a Walter run on the selected AS measurements.
// A source is Compatible only when sample, treatment / illumination and temperature match; anything weaker is Conditional
// (shown with the reason, never chosen silently) and a mismatch is Incompatible (cannot be chosen). When several sources
// remain the user must choose; nothing is guessed from names. Tolerances are provisional until the lab confirms them.
namespace SST::Prototypes::CapLab {
enum class WalterLinkRole { CVFit, ArrheniusFit, DLCPFit, WidthMeasurement };
enum class WalterLinkFit { Compatible, Conditional, Incompatible };
struct WalterLinkRules {
    double temperature_tolerance_K=2.0;   // provisional: |T_source - T_AS| for V_b / E_F / width
};
struct WalterLinkTargetItem {
    Id measurement_id=0;
    std::optional<double> temperature_K,bias_V;
    std::string treatment,illumination;
};
struct WalterLinkTarget {
    Id sample_id=0;
    std::vector<WalterLinkTargetItem> items;   // the selected AS measurements (one spectrum each)
};
struct WalterLinkCandidate {
    WalterLinkRole role=WalterLinkRole::CVFit;
    Id id=0;                                   // analysis ID (fits) or measurement ID (width)
    WalterLinkFit fit=WalterLinkFit::Incompatible;
    std::vector<std::string> reasons;          // every check that failed or needs a decision
    std::optional<double> temperature_K;
    std::string label;
};
struct WalterLinkProposal {
    std::vector<WalterLinkCandidate> candidates;   // per role: Compatible first, then Conditional, Incompatible; nearest T first
    std::map<WalterLinkRole,std::optional<Id>> proposed;   // set only for exactly one Compatible source and no other usable one
    std::map<WalterLinkRole,bool> needs_choice;            // several usable sources (or only conditional ones)
    std::vector<const WalterLinkCandidate*> For(WalterLinkRole) const;
};
struct WalterLinkChoice {
    std::optional<Id> cv_fit_id,arrhenius_fit_id,dlcp_fit_id,xd_measurement_id;
};
const char* WalterLinkRoleName(WalterLinkRole);
const char* WalterLinkFitName(WalterLinkFit);

std::string IlluminationOf(const MeasurementMetadata&);
WalterLinkTarget MakeWalterLinkTarget(std::span<const MeasurementMetadata> selectedAs);
WalterLinkProposal ProposeWalterLinks(const WalterLinkTarget&,std::span<const AnalysisRecord> analyses,
    std::span<const MeasurementMetadata> measurements,const WalterLinkRules& = {});
// Empty string = the choice may be used; otherwise the reason it is refused (Incompatible or unknown source, wrong role).
std::string CheckWalterLinkChoice(const WalterLinkProposal&,const WalterLinkChoice&);
// Fills the settings a Walter analysis needs from a checked choice (cv_fit_id, arrhenius_fit_id, dlcp_fit_id, x_d source / measurement).
void ApplyWalterLink(AnalysisSettings&,const WalterLinkChoice&);
// Convenience for the UI: target from selected project measurements, proposal from the project analyses.
WalterLinkProposal ProposeWalterLinks(const Project&,std::span<const Id> selectedAsMeasurements,const WalterLinkRules& = {});
}
