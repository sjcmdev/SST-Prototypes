#pragma once
#include "Storage/HistoricalRecord.hpp"
#include <variant>

namespace SST::Prototypes::CapLab {
using Id=sst::plotlab::Id;
// Immutable numeric buffers are shared by jobs, history and Python views.
using AnalysisNumbers=std::shared_ptr<const std::vector<double>>;
using AnalysisCovariance=std::optional<std::variant<AnalysisNumbers,std::vector<AnalysisNumbers>>>;
template<class T> bool SameAnalysisField(const T&,const T&);
#define CAPLAB_EQUAL_ANALYSIS_FIELD(name) if(!SameAnalysisField(name,other.name))return false;
struct AnalysisRecord;
struct AnalysisDiagnostic : RecordFields {
    std::string code{};
    std::string message{};
    std::string severity{};
    std::optional<Id> row_id{};
    std::optional<Id> measurement_id{};
#define CAPLAB_ANALYSISDIAGNOSTIC_FIELDS(F) F(code) F(message) F(severity) F(row_id) F(measurement_id)
    CAPLAB_RECORD_FIELDS(CAPLAB_ANALYSISDIAGNOSTIC_FIELDS)
    bool operator==(const AnalysisDiagnostic& other) const {
        if(!RecordFields::operator==(other))return false;
        CAPLAB_ANALYSISDIAGNOSTIC_FIELDS(CAPLAB_EQUAL_ANALYSIS_FIELD)
        return true;
    }
};
struct DefectMovedFrom : RecordFields {
    Id measurement_id=0,row_id=0,sample_id=0;
#define CAPLAB_MOVED_FIELDS(F) F(measurement_id) F(row_id) F(sample_id)
    CAPLAB_RECORD_FIELDS(CAPLAB_MOVED_FIELDS)
    bool operator==(const DefectMovedFrom&) const = default;
};
struct DefectPoint : RecordFields {
    std::optional<DefectMovedFrom> moved_from;
    Id id{};
    std::optional<Id> measurement_id{};
    std::optional<Id> row_id{};
    std::optional<Id> analysis_id{};
    std::optional<double> temperature_K{};
    std::optional<double> frequency_Hz{};
    std::optional<double> D_F{};
    std::string provenance{};
    bool enabled{};
    // Standard error of ln(f) from the Gaussian fit; Arrhenius weights points with it when every enabled point has one.
    std::optional<double> ln_frequency_standard_error{};
#define CAPLAB_DEFECTPOINT_FIELDS(F) F(moved_from) F(id) F(measurement_id) F(row_id) F(analysis_id) F(temperature_K) F(frequency_Hz) F(D_F) F(provenance) F(enabled) F(ln_frequency_standard_error)
    CAPLAB_RECORD_FIELDS(CAPLAB_DEFECTPOINT_FIELDS)
    bool operator==(const DefectPoint& other) const {
        if(!RecordFields::operator==(other))return false;
        CAPLAB_DEFECTPOINT_FIELDS(CAPLAB_EQUAL_ANALYSIS_FIELD)
        return true;
    }
};
struct DefectRecord : RecordFields {
    Id id{};
    Id sample_id{};
    std::string name{};
    std::vector<DefectPoint> points{};
#define CAPLAB_DEFECTRECORD_FIELDS(F) F(id) F(sample_id) F(name) F(points)
    CAPLAB_RECORD_FIELDS(CAPLAB_DEFECTRECORD_FIELDS)
    bool operator==(const DefectRecord& other) const {
        if(!RecordFields::operator==(other))return false;
        CAPLAB_DEFECTRECORD_FIELDS(CAPLAB_EQUAL_ANALYSIS_FIELD)
        return true;
    }
};
struct AnalysisSmoothing : RecordFields {
    std::string method{};
    int window{};
    int degree{};
#define CAPLAB_ANALYSISSMOOTHING_FIELDS(F) F(method) F(window) F(degree)
    CAPLAB_RECORD_FIELDS(CAPLAB_ANALYSISSMOOTHING_FIELDS)
    bool operator==(const AnalysisSmoothing& other) const {
        if(!RecordFields::operator==(other))return false;
        CAPLAB_ANALYSISSMOOTHING_FIELDS(CAPLAB_EQUAL_ANALYSIS_FIELD)
        return true;
    }
};
struct AnalysisMaterial : RecordFields {
    std::string name{};
    std::string source{};
    std::optional<std::string> reference_band{};
    std::optional<std::string> reference_source{};
    std::optional<double> N_ref_m3{};
    double eps_r{};
#define CAPLAB_ANALYSISMATERIAL_FIELDS(F) F(name) F(source) F(reference_band) F(reference_source) F(N_ref_m3) F(eps_r)
    CAPLAB_RECORD_FIELDS(CAPLAB_ANALYSISMATERIAL_FIELDS)
    bool operator==(const AnalysisMaterial& other) const {
        if(!RecordFields::operator==(other))return false;
        CAPLAB_ANALYSISMATERIAL_FIELDS(CAPLAB_EQUAL_ANALYSIS_FIELD)
        return true;
    }
};
struct AnalysisWidth : RecordFields {
    std::optional<std::string> source{};
    std::string policy{};
    std::string description{};
    std::string uncertainty_status{};
    std::string estimator{};
    std::optional<double> value_m{};
    std::optional<double> standard_error_m{};
    std::optional<double> temperature_K{};
    std::optional<double> frequency_Hz{};
    std::optional<double> bias_V{};
    std::optional<Id> measurement_id{};
    std::optional<Id> fit_id{};
#define CAPLAB_ANALYSISWIDTH_FIELDS(F) F(source) F(policy) F(description) F(uncertainty_status) F(estimator) F(value_m) F(standard_error_m) F(temperature_K) F(frequency_Hz) F(bias_V) F(measurement_id) F(fit_id)
    CAPLAB_RECORD_FIELDS(CAPLAB_ANALYSISWIDTH_FIELDS)
    bool operator==(const AnalysisWidth& other) const {
        if(!RecordFields::operator==(other))return false;
        CAPLAB_ANALYSISWIDTH_FIELDS(CAPLAB_EQUAL_ANALYSIS_FIELD)
        return true;
    }
};
struct AnalysisFitParameter : RecordFields {
    std::string element{};
    std::string field{};
    std::string unit{};
    double min{};
    double max{};
    double start{};
    double fitted{};
    bool free{};
    std::optional<double> sigma{};
#define CAPLAB_ANALYSISFITPARAMETER_FIELDS(F) F(element) F(field) F(unit) F(min) F(max) F(start) F(fitted) F(free) F(sigma)
    CAPLAB_RECORD_FIELDS(CAPLAB_ANALYSISFITPARAMETER_FIELDS)
    bool operator==(const AnalysisFitParameter& other) const {
        if(!RecordFields::operator==(other))return false;
        CAPLAB_ANALYSISFITPARAMETER_FIELDS(CAPLAB_EQUAL_ANALYSIS_FIELD)
        return true;
    }
};
struct AnalysisFrequencySweep : RecordFields {
    double start_Hz{};
    double stop_Hz{};
    double points_per_decade{};
#define CAPLAB_ANALYSISFREQUENCYSWEEP_FIELDS(F) F(start_Hz) F(stop_Hz) F(points_per_decade)
    CAPLAB_RECORD_FIELDS(CAPLAB_ANALYSISFREQUENCYSWEEP_FIELDS)
    bool operator==(const AnalysisFrequencySweep& other) const {
        if(!RecordFields::operator==(other))return false;
        CAPLAB_ANALYSISFREQUENCYSWEEP_FIELDS(CAPLAB_EQUAL_ANALYSIS_FIELD)
        return true;
    }
};
struct ASGaussianComponent : RecordFields {
    double amplitude_F=0,mean_ln_f=0,sigma_ln_f=0,frequency_Hz=0,fwhm_decades=0;
    std::optional<double> amplitude_standard_error_F,mean_standard_error,sigma_standard_error,ln_frequency_standard_error,frequency_standard_error_Hz;
#define CAPLAB_ASGAUSSIANCOMPONENT_FIELDS(F) F(amplitude_F) F(mean_ln_f) F(sigma_ln_f) F(frequency_Hz) F(fwhm_decades) F(amplitude_standard_error_F) F(mean_standard_error) F(sigma_standard_error) F(ln_frequency_standard_error) F(frequency_standard_error_Hz)
    CAPLAB_RECORD_FIELDS(CAPLAB_ASGAUSSIANCOMPONENT_FIELDS)
    ASGaussianComponent() { fields([&](const char* key,const auto&){include(key);}); }
    bool operator==(const ASGaussianComponent& other) const {
        if(!RecordFields::operator==(other))return false;
        CAPLAB_ASGAUSSIANCOMPONENT_FIELDS(CAPLAB_EQUAL_ANALYSIS_FIELD)
        return true;
    }
};
// Multi-Gaussian fit of the AS spectrum against ln f. covariance order per component: amplitude, mean, sigma (then baseline).
struct ASGaussianFit : RecordFields {
    std::string status,spectrum,selection,covariance_status,uncertainty_scope;
    int components_selected=0,dof=0;
    double rss=0,noise_sigma=0,baseline=0,bic=0;
    std::vector<double> bic_by_count;
    std::vector<ASGaussianComponent> components;
    AnalysisNumbers ln_frequency,spectrum_values,fitted,residuals,covariance;
    std::vector<std::string> notes;
#define CAPLAB_ASGAUSSIANFIT_FIELDS(F) F(status) F(spectrum) F(selection) F(covariance_status) F(uncertainty_scope) F(components_selected) F(dof) F(rss) F(noise_sigma) F(baseline) F(bic) F(bic_by_count) F(components) F(ln_frequency) F(spectrum_values) F(fitted) F(residuals) F(covariance) F(notes)
    CAPLAB_RECORD_FIELDS(CAPLAB_ASGAUSSIANFIT_FIELDS)
    ASGaussianFit() { fields([&](const char* key,const auto&){include(key);}); }
    bool operator==(const ASGaussianFit& other) const {
        if(!RecordFields::operator==(other))return false;
        CAPLAB_ASGAUSSIANFIT_FIELDS(CAPLAB_EQUAL_ANALYSIS_FIELD)
        return true;
    }
};
struct AnalysisCandidate : RecordFields {
    Id measurement_id{};
    Id row_id{};
    std::optional<double> temperature_K{};
    double frequency_Hz{};
    double D_F{};
    std::string provenance{};
    // Quality of an automatically detected peak / fitted component (absent for plain candidates).
    std::optional<bool> accepted{};
    std::optional<std::string> reason{};
    std::optional<double> snr{},prominence_F{},width_decades{},persistence{},ln_frequency_standard_error{};
#define CAPLAB_ANALYSISCANDIDATE_FIELDS(F) F(measurement_id) F(row_id) F(temperature_K) F(frequency_Hz) F(D_F) F(provenance) F(accepted) F(reason) F(snr) F(prominence_F) F(width_decades) F(persistence) F(ln_frequency_standard_error)
    CAPLAB_RECORD_FIELDS(CAPLAB_ANALYSISCANDIDATE_FIELDS)
    bool operator==(const AnalysisCandidate& other) const {
        if(!RecordFields::operator==(other))return false;
        CAPLAB_ANALYSISCANDIDATE_FIELDS(CAPLAB_EQUAL_ANALYSIS_FIELD)
        return true;
    }
};
struct AnalysisProfile : RecordFields {
    AnalysisNumbers W_m{};
    AnalysisNumbers N_m3{};
    std::vector<std::string> quality{};
#define CAPLAB_ANALYSISPROFILE_FIELDS(F) F(W_m) F(N_m3) F(quality)
    CAPLAB_RECORD_FIELDS(CAPLAB_ANALYSISPROFILE_FIELDS)
    bool operator==(const AnalysisProfile& other) const {
        if(!RecordFields::operator==(other))return false;
        CAPLAB_ANALYSISPROFILE_FIELDS(CAPLAB_EQUAL_ANALYSIS_FIELD)
        return true;
    }
};
struct AnalysisGroup : RecordFields {
    std::optional<double> bias_V{};
    std::optional<double> temperature_K{};
    std::optional<double> frequency_Hz{};
    std::optional<double> x_e_m{};
    std::optional<double> N_DL_m3{};
    std::optional<double> x_e_standard_error_m{};
    std::optional<double> N_DL_standard_error_m3{};
    AnalysisNumbers coefficients{};
    AnalysisNumbers residuals{};
    AnalysisCovariance covariance{};
    std::vector<std::string> coefficient_units{};
    std::string covariance_scaling{};
    std::string residual_unit{};
    std::string status{};
    std::string uncertainty_scope{};
    int dof{};
    std::vector<Id> row_ids{};
#define CAPLAB_ANALYSISGROUP_FIELDS(F) F(bias_V) F(temperature_K) F(frequency_Hz) F(x_e_m) F(N_DL_m3) F(x_e_standard_error_m) F(N_DL_standard_error_m3) F(coefficients) F(residuals) F(covariance) F(coefficient_units) F(covariance_scaling) F(residual_unit) F(status) F(uncertainty_scope) F(dof) F(row_ids)
    CAPLAB_RECORD_FIELDS(CAPLAB_ANALYSISGROUP_FIELDS)
    bool operator==(const AnalysisGroup& other) const {
        if(!RecordFields::operator==(other))return false;
        CAPLAB_ANALYSISGROUP_FIELDS(CAPLAB_EQUAL_ANALYSIS_FIELD)
        return true;
    }
};
struct AnalysisFit : RecordFields {
    std::string model{};
    std::string prefactor_unit{};
    std::string covariance_scaling{};
    std::string uncertainty_scope{};
    double slope{};
    double intercept{};
    double E_a_eV{};
    double prefactor{};
    double sum_squared_residuals{};
    std::optional<double> sigma_cm2{};
    std::optional<double> E_a_standard_error_eV{};
    std::optional<double> prefactor_standard_error{};
    AnalysisNumbers inverse_temperature_K{};
    AnalysisNumbers log_rate{};
    AnalysisNumbers residuals{};
    std::vector<Id> point_ids{};
    std::vector<std::string> covariance_order{};
    std::vector<std::string> linear_covariance_order{};
    AnalysisCovariance covariance{};
    AnalysisCovariance linear_covariance{};
    int dof{};
    std::map<std::string,ImportExtensionValue> assumptions{};
#define CAPLAB_ANALYSISFIT_FIELDS(F) F(model) F(prefactor_unit) F(covariance_scaling) F(uncertainty_scope) F(slope) F(intercept) F(E_a_eV) F(prefactor) F(sum_squared_residuals) F(sigma_cm2) F(E_a_standard_error_eV) F(prefactor_standard_error) F(inverse_temperature_K) F(log_rate) F(residuals) F(point_ids) F(covariance_order) F(linear_covariance_order) F(covariance) F(linear_covariance) F(dof) F(assumptions)
    CAPLAB_RECORD_FIELDS(CAPLAB_ANALYSISFIT_FIELDS)
    bool operator==(const AnalysisFit& other) const {
        if(!RecordFields::operator==(other))return false;
        CAPLAB_ANALYSISFIT_FIELDS(CAPLAB_EQUAL_ANALYSIS_FIELD)
        return true;
    }
};
struct AnalysisIntegral : RecordFields {
    std::string semantics{};
    std::vector<double> range_eV{};
    std::optional<double> density_cm3{};
#define CAPLAB_ANALYSISINTEGRAL_FIELDS(F) F(semantics) F(range_eV) F(density_cm3)
    CAPLAB_RECORD_FIELDS(CAPLAB_ANALYSISINTEGRAL_FIELDS)
    bool operator==(const AnalysisIntegral& other) const {
        if(!RecordFields::operator==(other))return false;
        CAPLAB_ANALYSISINTEGRAL_FIELDS(CAPLAB_EQUAL_ANALYSIS_FIELD)
        return true;
    }
};
struct AnalysisSpectrum : RecordFields {
    std::optional<Id> measurement_id{};
    std::optional<double> temperature_K{};
    AnalysisNumbers energy_eV{};
    AnalysisNumbers density_cm3_eV{};
    AnalysisNumbers frequency_Hz{};
    AnalysisNumbers D_c_F_m2{};
    AnalysisNumbers field_factor_V_m_C{};
    std::vector<std::string> quality{};
    std::vector<Id> row_ids{};
    AnalysisIntegral integral{};
    AnalysisWidth x_d{};
    ImportExtensionValue saved_selection{};
    std::vector<double> saved_range_eV{};
#define CAPLAB_ANALYSISSPECTRUM_FIELDS(F) F(measurement_id) F(temperature_K) F(energy_eV) F(density_cm3_eV) F(frequency_Hz) F(D_c_F_m2) F(field_factor_V_m_C) F(quality) F(row_ids) F(integral) F(x_d) F(saved_selection) F(saved_range_eV)
    CAPLAB_RECORD_FIELDS(CAPLAB_ANALYSISSPECTRUM_FIELDS)
    bool operator==(const AnalysisSpectrum& other) const {
        if(!RecordFields::operator==(other))return false;
        CAPLAB_ANALYSISSPECTRUM_FIELDS(CAPLAB_EQUAL_ANALYSIS_FIELD)
        return true;
    }
};
struct AnalysisConstants : RecordFields {
    double q_C{},eps0_F_m{},kappa_eV_K{},k_B_J_K{};
    std::optional<std::string> source;
#define CAPLAB_ANALYSISCONSTANTS_FIELDS(F) F(q_C) F(eps0_F_m) F(kappa_eV_K) F(k_B_J_K) F(source)
    CAPLAB_RECORD_FIELDS(CAPLAB_ANALYSISCONSTANTS_FIELDS)
    bool operator==(const AnalysisConstants&) const = default;
};
struct CVRangeSettings : RecordFields {
    Id first_row_id=0,last_row_id=0;
    int min_points=8,min_dof=6,max_windows=496,max_candidates=5;
    double min_span_V=.1,max_relative_rms=.02,max_relative_residual=.06;
    double max_curvature=.15,max_slope_relative_se=.1,max_density_sensitivity=.15,max_vbi_sensitivity=.15;
    double max_vint_spread_V=.2;                    // provisional: admissible windows whose Vint differ by more ask for a decision
    std::optional<double> series_resistance_Ohm;    // known Rs enables the omega*Rs*C << 1 check; unknown = not checked
    bool manual_override=false;
    std::string decision="manual",reason;
#define CAPLAB_CVRANGE_FIELDS(F) F(first_row_id) F(last_row_id) F(min_points) F(min_dof) F(max_windows) F(max_candidates) F(min_span_V) F(max_relative_rms) F(max_relative_residual) F(max_curvature) F(max_slope_relative_se) F(max_density_sensitivity) F(max_vbi_sensitivity) F(max_vint_spread_V) F(series_resistance_Ohm) F(manual_override) F(decision) F(reason)
    CAPLAB_RECORD_FIELDS(CAPLAB_CVRANGE_FIELDS)
    CVRangeSettings() { fields([&](const char* key,const auto&){include(key);}); }
    bool operator==(const CVRangeSettings&) const = default;
};
struct CVRangeQuality : RecordFields {
    double relative_rms=0,relative_residual=0,curvature=0,slope_relative_se=0;
    double density_sensitivity=0,vbi_sensitivity=0,span_V=0;
    int points=0,dof=0,neighbors=0;
    bool admissible=false;
    std::vector<std::string> reasons;
#define CAPLAB_CVQUALITY_FIELDS(F) F(relative_rms) F(relative_residual) F(curvature) F(slope_relative_se) F(density_sensitivity) F(vbi_sensitivity) F(span_V) F(points) F(dof) F(neighbors) F(admissible) F(reasons)
    CAPLAB_RECORD_FIELDS(CAPLAB_CVQUALITY_FIELDS)
    CVRangeQuality() { fields([&](const char* key,const auto&){include(key);}); }
    bool operator==(const CVRangeQuality&) const = default;
};
// Peak acceptance: noise floor, prominence, width and persistence under light smoothing (experimental, owner calibrates).
struct ASPeakSettings : RecordFields {
    double min_snr=5,min_width_decades=.2,min_persistence=1;
    int max_peaks=8;
#define CAPLAB_ASPEAK_FIELDS(F) F(min_snr) F(min_width_decades) F(min_persistence) F(max_peaks)
    CAPLAB_RECORD_FIELDS(CAPLAB_ASPEAK_FIELDS)
    ASPeakSettings() { fields([&](const char* key,const auto&){include(key);}); }
    bool operator==(const ASPeakSettings&) const = default;
};
// component_frequencies_Hz non-empty = manual component list (add/remove); empty = number chosen by BIC.
struct ASGaussianSettings : RecordFields {
    std::string spectrum="-dC/dlnf";
    int max_components=4;
    bool baseline=false;
    std::vector<double> component_frequencies_Hz;
#define CAPLAB_ASGAUSSIAN_FIELDS(F) F(spectrum) F(max_components) F(baseline) F(component_frequencies_Hz)
    CAPLAB_RECORD_FIELDS(CAPLAB_ASGAUSSIAN_FIELDS)
    ASGaussianSettings() { fields([&](const char* key,const auto&){include(key);}); }
    bool operator==(const ASGaussianSettings&) const = default;
};
struct AnalysisSettings : RecordFields {
    std::optional<CVRangeSettings> cv_range;
    std::optional<ASPeakSettings> peak_detection;
    std::optional<ASGaussianSettings> gaussian_fit;
    std::string type{};
    std::string material{};
    std::string reference_band{};
    std::string xd_source{};
    std::string xd_policy{};
    std::string xd_description{};
    std::string model{};
    std::string parameter_source{};
    std::string emission_source{};
    std::string gamma_source{};
    std::string vbi_model{};  // CV: "" = not chosen (Vbi unavailable), "kT/q" = Vint + kT/q, "none" = Vint (depletion approximation)
    Id measurement_id{};
    Id sample_id{};
    Id circuit_id{};
    Id defect_id{};
    Id xd_measurement_id{};
    Id cv_fit_id{};
    Id arrhenius_fit_id{};
    Id dlcp_fit_id{};
    Id input_revision{};
    std::vector<Id> measurement_ids{};
    std::vector<Id> excluded_row_ids{};
    std::vector<double> range_V{};
    std::vector<double> range_amplitude_V{};
    std::vector<double> temperature_range_K{};
    std::vector<double> frequency_range_Hz{};
    std::vector<double> energy_range_eV{};
    std::vector<double> integration_range_eV{};
    std::vector<double> frequency_Hz{};
    std::vector<double> sigma_Ohm{};
    std::vector<std::string> models{};
    std::optional<double> as_bias_V{};
    std::optional<double> xd_manual_m{};
    std::optional<double> V_b_V{};
    std::optional<double> E_F_eV{};
    std::optional<double> B_s_1{};
    std::optional<double> zeta_s_1_K_2{};
    std::optional<double> temperature_K{};
    std::optional<double> bias_V{};
    std::optional<double> gamma_cm_2_s_K_2{};
    double Z_floor_Ohm{};
    double score_tolerance{};
    double frequency_min_Hz{};
    double frequency_max_Hz{};
    int degree{};
    int max_iterations{};
    bool fit{};
    std::string fit_method{};   // IS fit: "nelder_mead" (default) or "lm"
    int multistart{};           // IS fit, lm: number of starts incl. the user's (DRT-derived starts), 0/1 = user start only
    bool sigma_absolute{};      // IS fit: sigma_Ohm is a statistical sigma, covariance is not rescaled by the residual
    std::optional<AnalysisSmoothing> smoothing{};
    AnalysisMaterial project_material{};
    AnalysisFrequencySweep frequency_sweep{};
    AnalysisConstants constants{};
    std::vector<AnalysisFitParameter> parameters{};
    DefectRecord defect{};
    std::vector<MeasurementMetadata> measurements{};
    std::vector<MeasurementMetadata> point_inputs{};
    std::vector<AnalysisRecord> source_analyses{};
    std::shared_ptr<const AnalysisRecord> dlcp_fit{};
    HistoricalRecord historical{};
#define CAPLAB_ANALYSISSETTINGS_FIELDS(F) F(cv_range) F(peak_detection) F(gaussian_fit) F(type) F(material) F(reference_band) F(xd_source) F(xd_policy) F(xd_description) F(model) F(parameter_source) F(emission_source) F(gamma_source) F(vbi_model) F(measurement_id) F(sample_id) F(circuit_id) F(defect_id) F(xd_measurement_id) F(cv_fit_id) F(arrhenius_fit_id) F(dlcp_fit_id) F(input_revision) F(measurement_ids) F(excluded_row_ids) F(range_V) F(range_amplitude_V) F(temperature_range_K) F(frequency_range_Hz) F(energy_range_eV) F(integration_range_eV) F(frequency_Hz) F(sigma_Ohm) F(models) F(as_bias_V) F(xd_manual_m) F(V_b_V) F(E_F_eV) F(B_s_1) F(zeta_s_1_K_2) F(temperature_K) F(bias_V) F(gamma_cm_2_s_K_2) F(Z_floor_Ohm) F(score_tolerance) F(frequency_min_Hz) F(frequency_max_Hz) F(degree) F(max_iterations) F(fit) F(fit_method) F(multistart) F(sigma_absolute) F(smoothing) F(project_material) F(frequency_sweep) F(constants) F(parameters) F(defect) F(measurements) F(point_inputs) F(source_analyses) F(dlcp_fit) F(historical)
    CAPLAB_RECORD_FIELDS(CAPLAB_ANALYSISSETTINGS_FIELDS)
    bool operator==(const AnalysisSettings& other) const {
        if(!RecordFields::operator==(other))return false;
        CAPLAB_ANALYSISSETTINGS_FIELDS(CAPLAB_EQUAL_ANALYSIS_FIELD)
        return true;
    }
};
struct AnalysisRecord : RecordFields {
    std::optional<CVRangeQuality> cv_quality;
    std::optional<ASGaussianFit> gaussian_fit;
    std::optional<double> peak_noise_sigma_F;
    Id id{};
    Id sample_id{};
    Id input_revision{};
    std::string type{};
    std::string model{};
    std::string status{};
    std::string computed_status{};
    std::string source{};
    std::string grid_source{};
    std::string optimizer{};
    std::string weighting{};
    std::string score_kind{};
    std::string stop_status{};
    std::string covariance_status{};
    std::string residual_unit{};
    std::string covariance_scaling{};
    std::string uncertainty_scope{};
    std::string emission_unit{};
    std::string quantity{};
    std::string interpretation{};
    std::string historical_limits{};
    std::string compatibility{};
    int kernel_version{};
    int dof{};
    int iterations{};
    int invalid_evaluations{};
    AnalysisSettings settings{};
    AnalysisConstants constants{};
    AnalysisMaterial material{};
    std::vector<MeasurementMetadata> inputs{};
    std::vector<Id> graphs{};
    std::vector<Id> row_ids{};
    std::vector<Id> selected_row_ids{};
    AnalysisNumbers frequency_Hz{};
    AnalysisNumbers capacitance_F{};
    AnalysisNumbers processed_capacitance_F{};
    AnalysisNumbers D_F{};
    AnalysisNumbers raw_D_F{};
    AnalysisNumbers G_over_omega_F{};
    AnalysisNumbers residuals{};
    AnalysisNumbers scale_Ohm{};
    AnalysisNumbers measured_ReZ_Ohm{};
    AnalysisNumbers measured_ImZ_Ohm{};
    AnalysisNumbers model_ReZ_Ohm{};
    AnalysisNumbers model_ImZ_Ohm{};
    AnalysisNumbers residual_ReZ_Ohm{};
    AnalysisNumbers residual_ImZ_Ohm{};
    std::optional<double> temperature_K{};
    std::optional<double> bias_V{};
    std::optional<double> V_int_V{};  // CV: fitted Mott-Schottky intercept; V_b_V only through settings.vbi_model
    std::optional<double> V_int_standard_error_V{};
    std::optional<double> V_b_V{};
    std::optional<double> N_m3{};
    std::optional<double> E_F_eV{};
    std::optional<double> V_b_standard_error_V{};
    std::optional<double> N_standard_error_m3{};
    std::optional<double> B_s_1{};
    std::optional<double> zeta_s_1_K_2{};
    double slope{};
    double intercept{};
    double sum_squared_residuals{};
    double score{};
    double initial_score{};
    double Z_floor_Ohm{};
    AnalysisSmoothing smoothing{};
    AnalysisProfile profile{};
    AnalysisWidth x_d{};
    AnalysisWidth x_d_fit{};
    std::vector<AnalysisGroup> groups{};
    std::vector<AnalysisFit> fits{};
    std::vector<AnalysisSpectrum> spectra{};
    std::vector<AnalysisCandidate> candidates{};
    DefectRecord defect{};
    HistoricalRecord historical{};
    std::vector<AnalysisRecord> source_analyses{};
    AnalysisCovariance covariance{};
    std::vector<AnalysisFitParameter> parameters{};
    std::vector<std::string> coefficient_order{};
    std::vector<std::string> covariance_parameters{};
    std::vector<std::variant<std::string,AnalysisDiagnostic>> diagnostics{};
#define CAPLAB_ANALYSISRECORD_FIELDS(F) F(cv_quality) F(gaussian_fit) F(peak_noise_sigma_F) F(id) F(sample_id) F(input_revision) F(type) F(model) F(status) F(computed_status) F(source) F(grid_source) F(optimizer) F(weighting) F(score_kind) F(stop_status) F(covariance_status) F(residual_unit) F(covariance_scaling) F(uncertainty_scope) F(emission_unit) F(quantity) F(interpretation) F(historical_limits) F(compatibility) F(kernel_version) F(dof) F(iterations) F(invalid_evaluations) F(settings) F(constants) F(material) F(inputs) F(graphs) F(row_ids) F(selected_row_ids) F(frequency_Hz) F(capacitance_F) F(processed_capacitance_F) F(D_F) F(raw_D_F) F(G_over_omega_F) F(residuals) F(scale_Ohm) F(measured_ReZ_Ohm) F(measured_ImZ_Ohm) F(model_ReZ_Ohm) F(model_ImZ_Ohm) F(residual_ReZ_Ohm) F(residual_ImZ_Ohm) F(temperature_K) F(bias_V) F(V_int_V) F(V_int_standard_error_V) F(V_b_V) F(N_m3) F(E_F_eV) F(V_b_standard_error_V) F(N_standard_error_m3) F(B_s_1) F(zeta_s_1_K_2) F(slope) F(intercept) F(sum_squared_residuals) F(score) F(initial_score) F(Z_floor_Ohm) F(smoothing) F(profile) F(x_d) F(x_d_fit) F(groups) F(fits) F(spectra) F(candidates) F(defect) F(historical) F(source_analyses) F(covariance) F(parameters) F(coefficient_order) F(covariance_parameters) F(diagnostics)
    CAPLAB_RECORD_FIELDS(CAPLAB_ANALYSISRECORD_FIELDS)
    bool operator==(const AnalysisRecord& other) const {
        if(!RecordFields::operator==(other))return false;
        CAPLAB_ANALYSISRECORD_FIELDS(CAPLAB_EQUAL_ANALYSIS_FIELD)
        return true;
    }
};
template<class T> bool SameAnalysisField(const T& a,const T& b) {
    if constexpr(requires {typename T::element_type;})return a==b || (a && b && SameAnalysisField(*a,*b));
    else if constexpr(requires {a.has_value();})return a.has_value()==b.has_value() && (!a || SameAnalysisField(*a,*b));
    else if constexpr(requires {typename T::value_type;a.capacity();} && !std::is_same_v<T,std::string>) {
        if(a.size()!=b.size())return false;
        for(std::size_t i=0;i<a.size();++i)if(!SameAnalysisField(a[i],b[i]))return false;
        return true;
    } else if constexpr(requires {std::variant_size<T>::value;})return std::visit([](const auto& x,const auto& y) {
        if constexpr(std::is_same_v<std::decay_t<decltype(x)>,std::decay_t<decltype(y)>>)return SameAnalysisField(x,y);
        else return false;
    },a,b);
    else if constexpr(std::is_floating_point_v<T>)return a==b || (std::isnan(a) && std::isnan(b));
    else return a==b;
}
inline const std::vector<double>& AnalysisValues(const AnalysisNumbers& values) {
    static const std::vector<double> empty;
    return values?*values:empty;
}
inline AnalysisDiagnostic MakeAnalysisDiagnostic(std::string code,std::string message,std::string severity,
    std::optional<Id> row={},std::optional<Id> measurement={}) {
    AnalysisDiagnostic out;out.code=std::move(code);out.message=std::move(message);out.severity=std::move(severity);out.row_id=row;
    out.present={"code","message","severity","row_id"};
    if(measurement){out.measurement_id=measurement;out.include("measurement_id");}
    return out;
}
inline std::string AnalysisDiagnosticMessage(const std::variant<std::string,AnalysisDiagnostic>& value) {
    return std::visit([](const auto& v)->std::string {if constexpr(std::is_same_v<std::decay_t<decltype(v)>,std::string>)return v;else return v.message;},value);
}
// Use the existing record visitors for identity remapping and source relinking.
template<class T,class F> void VisitAnalysisValue(T& value,std::string_view key,F& visit) {
    if constexpr(std::is_base_of_v<RecordFields,T>) {
        value.fields([&](const char* name,auto& field){VisitAnalysisValue(field,name,visit);});
        for(auto& [name,item]:value.extensions)VisitExtensionValue(item,name,visit);
    } else if constexpr(requires {typename T::element_type;}) {
        if constexpr(std::is_base_of_v<RecordFields,typename T::element_type>)if(value) {
            auto copy=*value;VisitAnalysisValue(copy,key,visit);value=std::make_shared<const std::remove_const_t<typename T::element_type>>(std::move(copy));
        }
    } else if constexpr(requires {value.has_value();}) {if(value)VisitAnalysisValue(*value,key,visit);}
    else if constexpr(std::is_same_v<T,ImportExtensionValue>)VisitExtensionValue(value,key,visit);
    else if constexpr(requires {typename T::mapped_type;})for(auto& [name,item]:value)VisitAnalysisValue(item,key=="selections" || key=="plot_browser_settings"?key:std::string_view(name),visit);
    else if constexpr(requires {typename T::value_type;value.capacity();} && !std::is_same_v<T,std::string>)for(auto& item:value)VisitAnalysisValue(item,key,visit);
    else if constexpr(requires {std::variant_size<T>::value;})std::visit([&](auto& item){VisitAnalysisValue(item,key,visit);},value);
    else visit(key,value);
}
template<class T,class F> void RemapAnalysisRecord(T& record,F&& mapped) {
    auto visit=[&](std::string_view key,auto& field) {
        const bool identity=key=="id" || key.ends_with("_id") || key.ends_with("_ids") || key=="graphs" || key=="columns" || key=="selections" || key=="plot_browser_settings";
        using T=std::decay_t<decltype(field)>;
        if constexpr(std::is_same_v<T,Id>) {if(identity)field=mapped(field);}
        else if constexpr(std::is_same_v<T,ImportExtensionValue>)if(identity)if(auto* id=std::get_if<std::uint64_t>(&field.value))*id=mapped(*id);
    };
    VisitAnalysisValue(record,"",visit);
}
inline void RelinkAnalysisRecord(AnalysisRecord& record,const std::string& old,const std::string& replacement) {
    auto visit=[&](std::string_view key,auto& field) {
        using T=std::decay_t<decltype(field)>;
        if constexpr(std::is_same_v<T,std::string>){if(key=="source" && field==old)field=replacement;}
        else if constexpr(std::is_same_v<T,ImportExtensionValue>)if(key=="source")if(auto* text=std::get_if<std::string>(&field.value);text && *text==old)*text=replacement;
    };
    VisitAnalysisValue(record,"",visit);
}
struct ComparisonRecord : RecordFields {
    Id graph_id=0;
    std::vector<Id> analysis_ids;
    std::vector<MeasurementMetadata> inputs;
    std::vector<std::string> diagnostics;
    std::vector<double> frequency_Hz;
    std::string plot_type,grid_policy,requested_view,view_kind,status;
#define CAPLAB_COMPARISON_FIELDS(F) F(graph_id) F(analysis_ids) F(inputs) F(diagnostics) F(frequency_Hz) F(plot_type) F(grid_policy) F(requested_view) F(view_kind) F(status)
    CAPLAB_RECORD_FIELDS(CAPLAB_COMPARISON_FIELDS)
    bool operator==(const ComparisonRecord&) const = default;
};
#undef CAPLAB_EQUAL_ANALYSIS_FIELD
}
