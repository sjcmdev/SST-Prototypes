#pragma once
#include "Storage/MeasurementMetadata.hpp"

namespace SST::Prototypes::CapLab {
using HistoricalNumbers=std::shared_ptr<const std::vector<double>>;
template<class T> bool SameAnalysisField(const T&,const T&);
struct HistoricalPoint : RecordFields {
    std::optional<sst::plotlab::Id> measurement_id{};
    std::optional<sst::plotlab::Id> row_id{};
    std::optional<double> temperature_K{};
    std::optional<double> frequency_Hz{};
    std::string origin{};
    std::string reference_status{};
#define CAPLAB_HISTORICALPOINT_FIELDS(F) F(measurement_id) F(row_id) F(temperature_K) F(frequency_Hz) F(origin) F(reference_status)
    CAPLAB_RECORD_FIELDS(CAPLAB_HISTORICALPOINT_FIELDS)
    bool operator==(const HistoricalPoint& other) const {
        if(!RecordFields::operator==(other))return false;
        if(!SameAnalysisField(measurement_id,other.measurement_id))return false;
        if(!SameAnalysisField(row_id,other.row_id))return false;
        if(!SameAnalysisField(temperature_K,other.temperature_K))return false;
        if(!SameAnalysisField(frequency_Hz,other.frequency_Hz))return false;
        if(!SameAnalysisField(origin,other.origin))return false;
        if(!SameAnalysisField(reference_status,other.reference_status))return false;
        return true;
    }
};
struct HistoricalSpectrum : RecordFields {
    HistoricalNumbers E_w{};
    HistoricalNumbers N_T{};
    std::optional<sst::plotlab::Id> measurement_id{};
    ImportExtensionValue as_idx{};
    ImportExtensionValue highlight{};
    std::string status{};
    std::string model{};
    std::string input_status{};
#define CAPLAB_HISTORICALSPECTRUM_FIELDS(F) F(E_w) F(N_T) F(measurement_id) F(as_idx) F(highlight) F(status) F(model) F(input_status)
    CAPLAB_RECORD_FIELDS(CAPLAB_HISTORICALSPECTRUM_FIELDS)
    bool operator==(const HistoricalSpectrum& other) const {
        if(!RecordFields::operator==(other))return false;
        if(!SameAnalysisField(E_w,other.E_w))return false;
        if(!SameAnalysisField(N_T,other.N_T))return false;
        if(!SameAnalysisField(measurement_id,other.measurement_id))return false;
        if(!SameAnalysisField(as_idx,other.as_idx))return false;
        if(!SameAnalysisField(highlight,other.highlight))return false;
        if(!SameAnalysisField(status,other.status))return false;
        if(!SameAnalysisField(model,other.model))return false;
        if(!SameAnalysisField(input_status,other.input_status))return false;
        return true;
    }
};
struct HistoricalFit : RecordFields {
    sst::plotlab::Id id{};
    std::optional<sst::plotlab::Id> measurement_id{};
    HistoricalNumbers coeffs{};
    ImportExtensionValue dl_idx{};
    ImportExtensionValue Nd{};
    ImportExtensionValue Vb{};
    ImportExtensionValue xd{};
    ImportExtensionValue E_finf{};
    std::string name{};
    std::string status{};
    std::string model{};
    std::string input_status{};
#define CAPLAB_HISTORICALFIT_FIELDS(F) F(id) F(measurement_id) F(coeffs) F(dl_idx) F(Nd) F(Vb) F(xd) F(E_finf) F(name) F(status) F(model) F(input_status)
    CAPLAB_RECORD_FIELDS(CAPLAB_HISTORICALFIT_FIELDS)
    bool operator==(const HistoricalFit& other) const {
        if(!RecordFields::operator==(other))return false;
        if(!SameAnalysisField(id,other.id))return false;
        if(!SameAnalysisField(measurement_id,other.measurement_id))return false;
        if(!SameAnalysisField(coeffs,other.coeffs))return false;
        if(!SameAnalysisField(dl_idx,other.dl_idx))return false;
        if(!SameAnalysisField(Nd,other.Nd))return false;
        if(!SameAnalysisField(Vb,other.Vb))return false;
        if(!SameAnalysisField(xd,other.xd))return false;
        if(!SameAnalysisField(E_finf,other.E_finf))return false;
        if(!SameAnalysisField(name,other.name))return false;
        if(!SameAnalysisField(status,other.status))return false;
        if(!SameAnalysisField(model,other.model))return false;
        if(!SameAnalysisField(input_status,other.input_status))return false;
        return true;
    }
};
struct HistoricalDefect : RecordFields {
    sst::plotlab::Id id{};
    std::string name{};
    std::string status{};
    std::string model{};
    HistoricalNumbers fit_coeffs{};
    std::vector<HistoricalNumbers> ft_points{};
    std::vector<HistoricalPoint> points{};
    ImportExtensionValue E_T{};
    ImportExtensionValue sigma{};
#define CAPLAB_HISTORICALDEFECT_FIELDS(F) F(id) F(name) F(status) F(model) F(fit_coeffs) F(ft_points) F(points) F(E_T) F(sigma)
    CAPLAB_RECORD_FIELDS(CAPLAB_HISTORICALDEFECT_FIELDS)
    bool operator==(const HistoricalDefect& other) const {
        if(!RecordFields::operator==(other))return false;
        if(!SameAnalysisField(id,other.id))return false;
        if(!SameAnalysisField(name,other.name))return false;
        if(!SameAnalysisField(status,other.status))return false;
        if(!SameAnalysisField(model,other.model))return false;
        if(!SameAnalysisField(fit_coeffs,other.fit_coeffs))return false;
        if(!SameAnalysisField(ft_points,other.ft_points))return false;
        if(!SameAnalysisField(points,other.points))return false;
        if(!SameAnalysisField(E_T,other.E_T))return false;
        if(!SameAnalysisField(sigma,other.sigma))return false;
        return true;
    }
};
struct HistoricalWalter : RecordFields {
    std::optional<std::vector<HistoricalFit>> fits{};
    std::optional<std::vector<HistoricalSpectrum>> dist{};
    std::optional<HistoricalSpectrum> dist_for_integration{};
    HistoricalNumbers saved_coeff{};
    HistoricalNumbers saved_freq{};
    HistoricalNumbers saved_temps{};
    HistoricalNumbers saved_integration_range{};
    ImportExtensionValue concentration{};
    std::string status{};
    std::string model{};
    std::map<std::string,std::optional<sst::plotlab::Id>> selections{};
    std::map<std::string,ImportExtensionValue::Array> saved_idx{};
#define CAPLAB_HISTORICALWALTER_FIELDS(F) F(fits) F(dist) F(dist_for_integration) F(saved_coeff) F(saved_freq) F(saved_temps) F(saved_integration_range) F(concentration) F(status) F(model) F(selections) F(saved_idx)
    CAPLAB_RECORD_FIELDS(CAPLAB_HISTORICALWALTER_FIELDS)
    bool operator==(const HistoricalWalter& other) const {
        if(!RecordFields::operator==(other))return false;
        if(!SameAnalysisField(fits,other.fits))return false;
        if(!SameAnalysisField(dist,other.dist))return false;
        if(!SameAnalysisField(dist_for_integration,other.dist_for_integration))return false;
        if(!SameAnalysisField(saved_coeff,other.saved_coeff))return false;
        if(!SameAnalysisField(saved_freq,other.saved_freq))return false;
        if(!SameAnalysisField(saved_temps,other.saved_temps))return false;
        if(!SameAnalysisField(saved_integration_range,other.saved_integration_range))return false;
        if(!SameAnalysisField(concentration,other.concentration))return false;
        if(!SameAnalysisField(status,other.status))return false;
        if(!SameAnalysisField(model,other.model))return false;
        if(!SameAnalysisField(selections,other.selections))return false;
        if(!SameAnalysisField(saved_idx,other.saved_idx))return false;
        return true;
    }
};
struct HistoricalData : RecordFields {
    std::optional<std::vector<HistoricalDefect>> defects{};
    std::optional<HistoricalWalter> walter{};
    std::vector<HistoricalPoint> points{};
    std::map<std::string,std::optional<sst::plotlab::Id>> selections{};
    std::optional<std::map<std::string,std::optional<std::vector<ImportExtensionValue>>>> plot_browser_settings{};
#define CAPLAB_HISTORICALDATA_FIELDS(F) F(defects) F(walter) F(points) F(selections) F(plot_browser_settings)
    CAPLAB_RECORD_FIELDS(CAPLAB_HISTORICALDATA_FIELDS)
    bool operator==(const HistoricalData& other) const {
        if(!RecordFields::operator==(other))return false;
        if(!SameAnalysisField(defects,other.defects))return false;
        if(!SameAnalysisField(walter,other.walter))return false;
        if(!SameAnalysisField(points,other.points))return false;
        if(!SameAnalysisField(selections,other.selections))return false;
        if(!SameAnalysisField(plot_browser_settings,other.plot_browser_settings))return false;
        return true;
    }
};
struct HistoricalMovedReference : RecordFields {
    sst::plotlab::Id original_measurement_id{};
    sst::plotlab::Id target_sample_id{};
    std::optional<sst::plotlab::Id> original_row_id{};
#define CAPLAB_HISTORICALMOVEDREFERENCE_FIELDS(F) F(original_measurement_id) F(target_sample_id) F(original_row_id)
    CAPLAB_RECORD_FIELDS(CAPLAB_HISTORICALMOVEDREFERENCE_FIELDS)
    bool operator==(const HistoricalMovedReference& other) const {
        if(!RecordFields::operator==(other))return false;
        if(!SameAnalysisField(original_measurement_id,other.original_measurement_id))return false;
        if(!SameAnalysisField(target_sample_id,other.target_sample_id))return false;
        if(!SameAnalysisField(original_row_id,other.original_row_id))return false;
        return true;
    }
};
struct HistoricalRecord : RecordFields {
    sst::plotlab::Id sample_id{};
    std::size_t sample_index{};
    std::string status{};
    std::string model{};
    std::string source{};
    HistoricalData data{};
    std::shared_ptr<const HistoricalData> source_data{};
    std::vector<HistoricalMovedReference> moved_references{};
#define CAPLAB_HISTORICALRECORD_FIELDS(F) F(sample_id) F(sample_index) F(status) F(model) F(source) F(data) F(source_data) F(moved_references)
    CAPLAB_RECORD_FIELDS(CAPLAB_HISTORICALRECORD_FIELDS)
    bool operator==(const HistoricalRecord& other) const {
        if(!RecordFields::operator==(other))return false;
        if(!SameAnalysisField(sample_id,other.sample_id))return false;
        if(!SameAnalysisField(sample_index,other.sample_index))return false;
        if(!SameAnalysisField(status,other.status))return false;
        if(!SameAnalysisField(model,other.model))return false;
        if(!SameAnalysisField(source,other.source))return false;
        if(!SameAnalysisField(data,other.data))return false;
        if(!SameAnalysisField(source_data,other.source_data))return false;
        if(!SameAnalysisField(moved_references,other.moved_references))return false;
        return true;
    }
};
struct ImportProvenance : RecordFields {
    std::string source{};
    std::string sha256{};
    std::string profile{};
    std::string base_dir{};
    std::string raw_preview{};
    std::optional<std::string> decimal;
    std::vector<HistoricalRecord> historical{};
#define CAPLAB_IMPORTPROVENANCE_FIELDS(F) F(source) F(sha256) F(profile) F(base_dir) F(raw_preview) F(decimal) F(historical)
    CAPLAB_RECORD_FIELDS(CAPLAB_IMPORTPROVENANCE_FIELDS)
    bool operator==(const ImportProvenance& other) const {
        if(!RecordFields::operator==(other))return false;
        if(!SameAnalysisField(source,other.source))return false;
        if(!SameAnalysisField(sha256,other.sha256))return false;
        if(!SameAnalysisField(profile,other.profile))return false;
        if(!SameAnalysisField(base_dir,other.base_dir))return false;
        if(!SameAnalysisField(raw_preview,other.raw_preview))return false;
        if(!SameAnalysisField(decimal,other.decimal))return false;
        if(!SameAnalysisField(historical,other.historical))return false;
        return true;
    }
};
// Walk live historical references; source_data remains immutable provenance.
template<class Data,class F> void HistoricalReferences(Data& data,F&& f) {
    for(auto& p:data.points)f(p);
    if(data.defects)for(auto& d:*data.defects)for(auto& p:d.points)f(p);
    if(data.walter) {
        if(data.walter->fits)for(auto& fit:*data.walter->fits)f(fit);
        if(data.walter->dist)for(auto& spectrum:*data.walter->dist)f(spectrum);
        if(data.walter->dist_for_integration)f(*data.walter->dist_for_integration);
    }
}
}
