#pragma once
#include "Storage/AnalysisRecord.hpp"
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace SST::Prototypes::CapLab {
// Analysis-affecting values of the AS, IS and Walter panels. They are part of the project (saved with it,
// separate per project) instead of function-static locals (M01). Defaults equal the values the panels used before;
// project files without "panel_defaults" load with these defaults.
struct ASPanelDefaults {
    bool smoothing=false;
    int window=5, degree=3;
    bool compare=true, compat=false, useGamma=false;
    double manualT=300, manualF=1000, gamma=0;
    std::string gammaSource;
    bool peakFilter=false, gaussFit=false, gaussBaseline=false, manualMode=false;
    ASPeakSettings peakSettings;
    int maxComponents=4, spectrumChoice=0;
    std::vector<double> manualFrequencies;
    bool operator==(const ASPanelDefaults&) const = default;
};

struct ISPanelDefaults {
    std::string topology="R0-p(R1,C1)";
    double confirmedTemperature=300, confirmedBias=0;
    double startHz=.1, stopHz=1e6, modelTemperature=300., modelBias=0.;
    int density=20, gridMode=0;
    std::string explicitHz="[1, 10, 100, 1000]";
    double floor=1., fmin=0., fmax=1e12;   // weighting floor [Ohm] and fit frequency window [Hz]
    int fitMethod=0, multistart=4;          // 0 Nelder-Mead, 1 Levenberg-Marquardt with DRT starts
    bool useKkSigma=false;
    float muThreshold=.85f, bandPercent=1.f; // Lin-KK
    bool inductance=true, capacitance=false;
    int drtData=0, drtOrder=0;
    bool drtAuto=true;
    float drtLogLambda=-5.f;
    int shortlistArcs=2, shortlistInductor=0;   // inductor: 0 automatic, 1 never, 2 always
    bool operator==(const ISPanelDefaults&) const = default;
};

struct WalterPanelDefaults {
    bool smooth=true;
    int window=9, degree=3, realizations=64;
    int model=0, source=0, policy=0;
    double vb=0, ef=0, prefactor=0, width=1, bias=0;
    double tlo=1, thi=500, flo=100, fhi=1e6, elo=0, ehi=1, ilo=.1, ihi=.5;
    std::string provenance, emissionSource, description, material;
    bool operator==(const WalterPanelDefaults&) const = default;
};

struct CapLabPanelDefaults {
    ASPanelDefaults as;
    ISPanelDefaults is;
    WalterPanelDefaults walter;
    bool operator==(const CapLabPanelDefaults&) const = default;
};

inline nlohmann::json CapLabPanelDefaultsJson(const CapLabPanelDefaults &d) {
    using Json=nlohmann::json;
    const ASPanelDefaults &as=d.as;
    const ISPanelDefaults &is=d.is;
    const WalterPanelDefaults &w=d.walter;
    Json out{
        {"as",{{"smoothing",as.smoothing},{"window",as.window},{"degree",as.degree},{"compare",as.compare},{"compat",as.compat},
            {"use_gamma",as.useGamma},{"manual_T_K",as.manualT},{"manual_f_Hz",as.manualF},{"gamma",as.gamma},{"gamma_source",as.gammaSource},
            {"peak_filter",as.peakFilter},{"gauss_fit",as.gaussFit},{"gauss_baseline",as.gaussBaseline},{"manual_mode",as.manualMode},
            {"peak_settings",{{"min_snr",as.peakSettings.min_snr},{"min_width_decades",as.peakSettings.min_width_decades},
                {"min_persistence",as.peakSettings.min_persistence},{"max_peaks",as.peakSettings.max_peaks}}},
            {"max_components",as.maxComponents},{"spectrum_choice",as.spectrumChoice},{"manual_frequencies_Hz",as.manualFrequencies}}},
        {"is",{{"topology",is.topology},{"confirmed_temperature_K",is.confirmedTemperature},{"confirmed_bias_V",is.confirmedBias},
            {"start_Hz",is.startHz},{"stop_Hz",is.stopHz},{"model_temperature_K",is.modelTemperature},{"model_bias_V",is.modelBias},
            {"points_per_decade",is.density},{"grid_mode",is.gridMode},{"explicit_Hz",is.explicitHz},
            {"weighting_floor_Ohm",is.floor},{"fit_min_Hz",is.fmin},{"fit_max_Hz",is.fmax},
            {"fit_method",is.fitMethod},{"multistart",is.multistart},{"use_kk_sigma",is.useKkSigma},
            {"kk_mu_threshold",is.muThreshold},{"kk_pass_band_percent",is.bandPercent},{"kk_inductance",is.inductance},{"kk_capacitance",is.capacitance},
            {"drt_data",is.drtData},{"drt_order",is.drtOrder},{"drt_auto",is.drtAuto},{"drt_log_lambda",is.drtLogLambda},
            {"shortlist_arcs",is.shortlistArcs},{"shortlist_inductor",is.shortlistInductor}}},
        {"walter",{{"smooth",w.smooth},{"window",w.window},{"degree",w.degree},{"realizations",w.realizations},
            {"model",w.model},{"source",w.source},{"policy",w.policy},{"vb_V",w.vb},{"ef_eV",w.ef},{"prefactor",w.prefactor},{"width_um",w.width},
            {"bias_V",w.bias},{"tlo_K",w.tlo},{"thi_K",w.thi},{"flo_Hz",w.flo},{"fhi_Hz",w.fhi},{"elo_eV",w.elo},{"ehi_eV",w.ehi},
            {"ilo_eV",w.ilo},{"ihi_eV",w.ihi},{"provenance",w.provenance},{"emission_source",w.emissionSource},
            {"description",w.description},{"material",w.material}}}};
    return out;
}

// Missing keys keep the defaults, so older project files load unchanged.
inline CapLabPanelDefaults CapLabPanelDefaultsFromJson(const nlohmann::json &j) {
    CapLabPanelDefaults d;
    if (!j.is_object()) return d;
    if (j.contains("as") && j.at("as").is_object()) {
        const auto &a=j.at("as");
        auto &as=d.as;
        as.smoothing=a.value("smoothing",as.smoothing); as.window=a.value("window",as.window); as.degree=a.value("degree",as.degree);
        as.compare=a.value("compare",as.compare); as.compat=a.value("compat",as.compat); as.useGamma=a.value("use_gamma",as.useGamma);
        as.manualT=a.value("manual_T_K",as.manualT); as.manualF=a.value("manual_f_Hz",as.manualF); as.gamma=a.value("gamma",as.gamma);
        as.gammaSource=a.value("gamma_source",as.gammaSource);
        as.peakFilter=a.value("peak_filter",as.peakFilter); as.gaussFit=a.value("gauss_fit",as.gaussFit);
        as.gaussBaseline=a.value("gauss_baseline",as.gaussBaseline); as.manualMode=a.value("manual_mode",as.manualMode);
        if (a.contains("peak_settings") && a.at("peak_settings").is_object()) {
            const auto &p=a.at("peak_settings");
            as.peakSettings.min_snr=p.value("min_snr",as.peakSettings.min_snr);
            as.peakSettings.min_width_decades=p.value("min_width_decades",as.peakSettings.min_width_decades);
            as.peakSettings.min_persistence=p.value("min_persistence",as.peakSettings.min_persistence);
            as.peakSettings.max_peaks=p.value("max_peaks",as.peakSettings.max_peaks);
        }
        as.maxComponents=a.value("max_components",as.maxComponents); as.spectrumChoice=a.value("spectrum_choice",as.spectrumChoice);
        as.manualFrequencies=a.value("manual_frequencies_Hz",as.manualFrequencies);
    }
    if (j.contains("is") && j.at("is").is_object()) {
        const auto &i=j.at("is");
        auto &is=d.is;
        is.topology=i.value("topology",is.topology);
        is.confirmedTemperature=i.value("confirmed_temperature_K",is.confirmedTemperature); is.confirmedBias=i.value("confirmed_bias_V",is.confirmedBias);
        is.startHz=i.value("start_Hz",is.startHz); is.stopHz=i.value("stop_Hz",is.stopHz);
        is.modelTemperature=i.value("model_temperature_K",is.modelTemperature); is.modelBias=i.value("model_bias_V",is.modelBias);
        is.density=i.value("points_per_decade",is.density); is.gridMode=i.value("grid_mode",is.gridMode);
        is.explicitHz=i.value("explicit_Hz",is.explicitHz);
        is.floor=i.value("weighting_floor_Ohm",is.floor); is.fmin=i.value("fit_min_Hz",is.fmin); is.fmax=i.value("fit_max_Hz",is.fmax);
        is.fitMethod=i.value("fit_method",is.fitMethod); is.multistart=i.value("multistart",is.multistart);
        is.useKkSigma=i.value("use_kk_sigma",is.useKkSigma);
        is.muThreshold=i.value("kk_mu_threshold",is.muThreshold); is.bandPercent=i.value("kk_pass_band_percent",is.bandPercent);
        is.inductance=i.value("kk_inductance",is.inductance); is.capacitance=i.value("kk_capacitance",is.capacitance);
        is.drtData=i.value("drt_data",is.drtData); is.drtOrder=i.value("drt_order",is.drtOrder);
        is.drtAuto=i.value("drt_auto",is.drtAuto); is.drtLogLambda=i.value("drt_log_lambda",is.drtLogLambda);
        is.shortlistArcs=i.value("shortlist_arcs",is.shortlistArcs); is.shortlistInductor=i.value("shortlist_inductor",is.shortlistInductor);
    }
    if (j.contains("walter") && j.at("walter").is_object()) {
        const auto &v=j.at("walter");
        auto &w=d.walter;
        w.smooth=v.value("smooth",w.smooth); w.window=v.value("window",w.window); w.degree=v.value("degree",w.degree);
        w.realizations=v.value("realizations",w.realizations);
        w.model=v.value("model",w.model); w.source=v.value("source",w.source); w.policy=v.value("policy",w.policy);
        w.vb=v.value("vb_V",w.vb); w.ef=v.value("ef_eV",w.ef); w.prefactor=v.value("prefactor",w.prefactor); w.width=v.value("width_um",w.width);
        w.bias=v.value("bias_V",w.bias);
        w.tlo=v.value("tlo_K",w.tlo); w.thi=v.value("thi_K",w.thi); w.flo=v.value("flo_Hz",w.flo); w.fhi=v.value("fhi_Hz",w.fhi);
        w.elo=v.value("elo_eV",w.elo); w.ehi=v.value("ehi_eV",w.ehi); w.ilo=v.value("ilo_eV",w.ilo); w.ihi=v.value("ihi_eV",w.ihi);
        w.provenance=v.value("provenance",w.provenance); w.emissionSource=v.value("emission_source",w.emissionSource);
        w.description=v.value("description",w.description); w.material=v.value("material",w.material);
    }
    return d;
}
}
