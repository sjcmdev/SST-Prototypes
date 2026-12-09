#pragma once
#include "Domain/ISDrt.hpp"
#include "Storage/AnalysisRecord.hpp"
#include "CircuitDocument.h"
#include <span>
#include <vector>

namespace SST::Prototypes::CapLab {
// Start values for the user's circuit from the DRT: every R || C or R || CPE pair (resistor and capacitive element between
// the same two nodes) takes one DRT peak (R_i, tau_i -> C = tau/R, CPE Q = tau^n / R with the current n); a single unpaired
// resistor takes the high-frequency limit R_inf, an unpaired inductor the DRT inductance. Which peak belongs to which pair
// is not known, so up to `maxStarts` assignments are returned (pairs ordered by their current tau, reversed, circuit order,
// reversed circuit order). Each result has one physical value per entry of `specs` (specs not derived keep their start).
// Only parameters named in `specs` with field "value" (or "secondary" for the CPE exponent) are touched; bounds are respected.
struct RcPair { std::size_t resistor = 0, capacitive = 0; bool cpe = false; };
std::vector<RcPair> FindRcPairs(const ccui::CircuitDocument &document);
std::vector<std::vector<double>> DerivedStarts(const ccui::CircuitDocument &document, std::span<const AnalysisFitParameter> specs,
    const DrtResult &drt, std::size_t maxStarts);
}
