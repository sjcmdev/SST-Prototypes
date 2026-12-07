#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace SST::Prototypes::CapLab {
// Lab C-V program table (shared lab .dat reader in SST-Physics). V, C and area are SI;
// the instrument's own x(U) [um] and N(U) [cm^-3] stay in file units and are kept for comparison only
// (the import converts them once, like every other column).
struct LabCvTable {
    std::string sample_name;
    double area_m2=0,temperature_K=0,frequency_Hz=0,eps_r=0;
    std::optional<double> wait_ms;
    std::vector<double> V,C_F,instrument_x_um,instrument_N_cm3;
};
// Cheap: true when the lab .dat header is present and the columns U [V] and C [F] exist.
bool LooksLikeLabCvDat(std::string_view text);
// Throws std::invalid_argument ("Needs input: ...") when area/T/f/eps or the U/C columns are missing or in unsupported units.
LabCvTable ParseLabCvDat(std::string_view text);
}
