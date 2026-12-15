#pragma once
#include "Storage/AnalysisData.hpp"
#include <complex>
#include <limits>
#include <vector>

namespace SST::Prototypes::CapLab {
// Impedance spectrum in Ohm on the measured frequencies (all three IS variants converted to Z), ascending row order kept.
struct ISSpectrum {
    std::vector<double> frequency_Hz;
    std::vector<std::complex<double>> z;
    std::size_t size() const { return frequency_Hz.size(); }
};
// Throws std::runtime_error for a non-IS measurement, missing columns/units or a non-finite / non-invertible point.
ISSpectrum ISSpectrumFromMeasurement(const AnalysisMeasurementData &measurement);
// Keeps the points with lower <= f <= upper.
ISSpectrum ISSpectrumInRange(const ISSpectrum &spectrum, double lowerHz, double upperHz);
}
