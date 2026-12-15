#pragma once
#include "Storage/AnalysisRecord.hpp"
#include <functional>
#include <span>
#include <string>
#include <vector>

// AS peak quality (noise floor, prominence, width, persistence) and multi-Gaussian fit of the spectrum against ln f.
// Pure functions over spans; no defect assignment (the user assigns points). Thresholds are experimental settings.
namespace SST::Prototypes::CapLab {
struct ASPeakInfo {
    std::size_t index=0;                 // sample index in the input arrays
    double frequency_Hz=0,height=0,prominence=0,snr=0,width_decades=0,f_low_Hz=0,f_high_Hz=0,persistence=0;
    bool accepted=false;
    std::string reason;                  // why rejected, or a short acceptance note
};
struct ASPeakDetection {
    double noise_sigma=0;                // robust white-noise sigma of the spectrum (same unit as the spectrum)
    std::vector<ASPeakInfo> peaks;       // accepted first (by prominence), then rejected (by prominence)
};
// spectrum = -dC/dln f or G/omega on strictly increasing positive frequencies; NaN samples are skipped (not interpolated).
ASPeakDetection DetectASPeaks(std::span<const double> frequency_Hz,std::span<const double> spectrum,const ASPeakSettings&);
// Starts from accepted peaks (BIC over 1..max_components) or from settings.component_frequencies_Hz (manual list).
// A fit refused for noise-level / unresolved components is not eligible for BIC selection. Never throws on bad data:
// the returned status says why ("ok", "no_peaks", "fit_failed", "too_few_points", "cancelled").
ASGaussianFit FitASGaussians(std::span<const double> frequency_Hz,std::span<const double> spectrum,const ASPeakDetection&,
    const ASGaussianSettings&,const std::function<bool()>& cancelled={});
}
