#pragma once
#include "Domain/CapLabSpectroscopy.hpp"
#include "Domain/CapLabBundleImport.hpp"
#include "Domain/CapLabIS.hpp"
#include <cmath>
#include <complex>
#include <random>

namespace SST::Prototypes::CapLab::ISFixture {
// Synthetic IS spectra with known parameters (independent ideal-element equations, no CircuitCore involved).
struct Truth { double Rs = 20, R1 = 500, C1 = 20e-6, R2 = 0, C2 = 0; };
inline std::complex<double> Impedance(double f, const Truth &t) {
    using C = std::complex<double>;
    const double w = 2 * 3.14159265358979323846 * f;
    C z = t.Rs + 1. / (1. / t.R1 + C(0, w * t.C1));
    if (t.R2 > 0) z += 1. / (1. / t.R2 + C(0, w * t.C2));
    return z;
}
// 60 log-spaced points 0.1 Hz .. 1 MHz; relative Gaussian noise on both parts; optional drift: R1 grows by `drift` during a high-to-low sweep.
inline AnalysisMeasurementData Measurement(const Truth &t, double noise, unsigned seed, double drift = 0, Id id = 1) {
    std::mt19937 rng(seed); std::normal_distribution<double> g(0, 1);
    AnalysisMeasurementData m;
    m.metadata.id = id; m.metadata.sample_id = 2; m.metadata.area_m2 = 1e-6; m.metadata.kind = "FrequencySweep"; m.metadata.variant = "ReZ_ImZ";
    m.metadata.names = {"f", "ReZ", "ImZ"}; m.metadata.units = {"Hz", "Ohm", "Ohm"};
    m.metadata.temperature_K = 300; m.metadata.bias_V = 0; m.metadata.profile = "synthetic_is";
    m.metadata.source = "synthetic.is"; m.metadata.sha256 = "synthetic-is";
    std::vector<double> f, re, im; std::vector<Id> rows; std::vector<std::size_t> source;
    const int n = 60;
    for (int i = 0; i < n; ++i) {
        const double hz = .1 * std::pow(1e7, double(i) / (n - 1));
        auto tt = t; tt.R1 *= 1 + drift * double(n - 1 - i) / (n - 1);
        const auto z = Impedance(hz, tt);
        f.push_back(hz); re.push_back(z.real() + std::abs(z) * noise * g(rng)); im.push_back(z.imag() + std::abs(z) * noise * g(rng));
        rows.push_back(100 + i); source.push_back(i + 1);
    }
    m.metadata.present = {"id", "sample_id", "area_m2", "frequency_Hz", "kind", "profile", "temperature_K", "bias_V", "names", "units", "source", "sha256", "source_rows", "variant"};
    m.columns = {std::make_shared<const std::vector<double>>(f), std::make_shared<const std::vector<double>>(re), std::make_shared<const std::vector<double>>(im)};
    m.rowIds = std::make_shared<const std::vector<Id>>(rows); m.metadata.source_rows = std::make_shared<const std::vector<std::size_t>>(source);
    return m;
}
// A project with one sample, one IS sweep and one "R0-p(R1,C1)" circuit (values at the schematic defaults).
inline Project ProjectWithIS(const AnalysisMeasurementData &m, const char *topology = "R0-p(R1,C1)", const Truth *start = nullptr) {
    ImportedSample sample; sample.name = "Synthetic IS"; sample.areaM2 = 1e-6;
    ImportedMeasurement imported; imported.metadata = m.metadata; imported.columns = m.columns; sample.measurements.push_back(std::move(imported));
    ImportData data; data.metadata.include("historical"); data.bundle = true; data.samples.push_back(std::move(sample));
    Project p; BundleChange change(p, data);
    CircuitEdit edit; edit.name = "Circuit"; edit.schematic = CircuitSchematicFromDocument(ccui::importString(topology)); edit.sample_id = p.samples.front().id;
    if (start) for (auto &e : edit.schematic->elements) {   // R0 = Rs, R1, C1: start values of the fit (the schematic default is 100 Ohm / 1 uF)
        const double v = e.name == "R0" ? start->Rs : e.name == "R1" ? start->R1 : e.name == "C1" ? start->C1 : 0.;
        if (v > 0) { CircuitParameter(e, "value") = v; e.include("value"); }
    }
    EditCircuit(p, edit);
    return p;
}
}
