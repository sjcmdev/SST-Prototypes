#include "Domain/ISSpectrum.hpp"
#include <sst/physics/impedance.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace SST::Prototypes::CapLab {
namespace {
const std::vector<double> &Column(const AnalysisMeasurementData &m, const char *name, const char *unit) {
    const auto &names = m.metadata.names;
    const auto it = std::find(names.begin(), names.end(), name);
    if (it == names.end()) throw std::runtime_error(std::string("Missing IS column ") + name);
    const auto i = static_cast<std::size_t>(std::distance(names.begin(), it));
    if (m.metadata.units.at(i) != unit) throw std::runtime_error("Invalid IS SI units");
    return *m.columns.at(i);
}
}
ISSpectrum ISSpectrumFromMeasurement(const AnalysisMeasurementData &m) {
    if (m.metadata.kind != "FrequencySweep") throw std::runtime_error("IS analysis requires a FrequencySweep");
    const std::string variant = m.metadata.variant;
    if (variant != "ReZ_ImZ" && variant != "C_G" && variant != "Cp_Rp") throw std::runtime_error("Unsupported IS variant");
    const auto &f = Column(m, "f", "Hz");
    const auto &a = Column(m, variant == "ReZ_ImZ" ? "ReZ" : "C", variant == "ReZ_ImZ" ? "Ohm" : "F");
    const auto &b = Column(m, variant == "ReZ_ImZ" ? "ImZ" : variant == "C_G" ? "G" : "Rp", variant == "C_G" ? "S" : "Ohm");
    if (a.size() != f.size() || b.size() != f.size()) throw std::runtime_error("Unequal IS columns");
    ISSpectrum out;
    for (std::size_t i = 0; i < f.size(); ++i) {
        if (!std::isfinite(f[i]) || f[i] <= 0) throw std::runtime_error("Invalid IS frequency");
        std::complex<double> z;
        try {
            z = variant == "ReZ_ImZ" ? std::complex<double>{a[i], b[i]} :
                sst::physics::reciprocalImmittance(sst::physics::parallelAdmittance(f[i], a[i], variant == "C_G" ? b[i] : sst::physics::parallelConductance(b[i])));
            (void)sst::physics::reciprocalImmittance(z);
        } catch (const std::exception &) { throw std::runtime_error("Invalid IS measurement point"); }
        out.frequency_Hz.push_back(f[i]);
        out.z.push_back(z);
    }
    return out;
}
ISSpectrum ISSpectrumInRange(const ISSpectrum &s, double lower, double upper) {
    ISSpectrum out;
    for (std::size_t i = 0; i < s.size(); ++i)
        if (s.frequency_Hz[i] >= lower && s.frequency_Hz[i] <= upper) { out.frequency_Hz.push_back(s.frequency_Hz[i]); out.z.push_back(s.z[i]); }
    return out;
}
}
