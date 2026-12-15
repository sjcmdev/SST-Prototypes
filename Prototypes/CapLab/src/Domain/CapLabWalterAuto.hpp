#pragma once
#include "Domain/CapLabSpectroscopy.hpp"
#include <limits>
#include <span>

// Ranking 9: Walter Auto = the AS smoothing shared with the AS Auto workflow, the existing Walter kernel and uncertainty
// bands from propagating the capacitance noise. Pure and deterministic (fixed seed, fixed realisation count).
// What the band covers: capacitance noise only (sigma_C from the second differences, or given). V_b, E_F and the emission
// prefactor are taken as exact: their uncertainty is NOT in the band and the result says so. Provisional thresholds.
namespace SST::Prototypes::CapLab {
struct WalterAutoSettings {
    AnalysisSmoothing smoothing;                 // method "none" or "Savitzky-Golay" (same record the AS panel uses)
    std::optional<double> sigma_C_F;             // capacitance noise [F]; empty = estimated per spectrum
    int realizations=64;                         // provisional: noise realisations per spectrum
    unsigned seed=1;
    double band_fraction=0.6827;                 // central fraction of the realisations (1 sigma equivalent)
    double min_valid_fraction=0.8;               // provisional: a point valid in fewer realisations is marked unstable (no band)
    double feature_fraction=0.1;                 // provisional: window edges at this fraction of the peak density
};
struct WalterAutoBand {
    Id measurement_id=0;
    double temperature_K=0,sigma_C_F=0;
    std::vector<double> energy_eV,density,lower,upper,valid_fraction;   // aligned with the spectrum rows; NaN = no band
    std::vector<Id> row_ids;
    int unstable_points=0;
};
struct WalterAutoWindow {
    Id measurement_id=0;
    double lo_eV=0,hi_eV=0;
    bool partial=false;                          // the feature touches the edge of the measured energy coverage
    bool found=false;
};
struct WalterAutoResult {
    AnalysisResult result;                       // the Walter result computed from the smoothed data
    std::vector<WalterAutoBand> bands;
    std::vector<WalterAutoWindow> windows;       // proposed integration window per spectrum (a proposal, never applied)
    std::vector<std::string> warnings;
};
// The measurements are the AS spectra (one temperature each); `options` is a complete Walter setting (sources already linked).
WalterAutoResult RunWalterAuto(const AnalysisMeasurementData& anchor,const AnalysisSettings& options,const AnalysisMeasurementData& xd,
    const std::vector<AnalysisMeasurementData>& measurements,const WalterAutoSettings&,JobContext&);
// Smoothing applied to the capacitance column (the processing the AS panel uses); empty/none leaves the data unchanged.
AnalysisMeasurementData SmoothCapacitance(const AnalysisMeasurementData&,const AnalysisSmoothing&);
}
