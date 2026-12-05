Frozen compatibility fixture, written by the plmrg1 CapLab codec on 2026-12-05.
It contains three synthetic (frequency Hz, capacitance F, resistance Ohm) points:
(100, 1e-9, 1e5), (1000, 9e-10, 9e4), (10000, 8e-10, 8e4), at 300 K.
No owner measurements or HZB files were used.

The original codec is read from wt-cl/plmrg1/SST-Prototypes; the generator source
and MSVC build evidence are in tools/agents/runs/plimp4c/BaselineCapLabProject.cpp
and build-fixtures.log. Do not regenerate this file with the current codec.
Native and IMP-45 tests resolve it through the same test-data root as other
CapLab fixtures and preserve arbitrary metadata and unknown profile options.
