#pragma once
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace SST::Prototypes::SunsVocLab {
	enum class ErrorCode { InvalidInput, InvalidFormat, InsufficientData, NoAcceptableRange, FitFailed };
	struct AnalysisError : std::runtime_error {
		ErrorCode code;
		AnalysisError(ErrorCode c, const std::string &s) : std::runtime_error(s), code(c) {}
	};
	inline constexpr double NA = std::numeric_limits<double>::quiet_NaN();
	enum class Role { Ignore, Voc, Isc, Jsc, Suns, Time };
	// Default Suns threshold for point selection: below ~0.5 sun the flash tail of the lab data is dark/offset level.
	inline constexpr double kDefaultSunsThreshold = 0.5;
	enum class IscSource { Auto, Manual, Fit, Spectrum };
	enum class SpectrumKind { AM15G, AM0 };
	// Import column mapping for headerless numeric files (area only needed for a Jsc column).
	struct ColumnMap {
		std::vector<Role> roles;
		double area_cm2 = 0;
		bool operator==(const ColumnMap &) const = default;
	};
	struct Data {
		std::vector<double> suns, voltage_V, jeq_A_cm2;
		std::vector<double> isc_A; // per point, same order as suns; empty when the file has no Isc / Jsc column
		bool headerless = false, sunsFromIsc = false; // sunsFromIsc: suns are provisional (Isc / max Isc)
		bool applySuggestedT = true;
		double suggestedT_K = NA;
		// Lab .dat format (3-line header: metadata triples, names, units): metadata editable in the preview.
		bool labFormat = false;
		double suggestedArea_cm2 = NA, threshold_suns = kDefaultSunsThreshold;
		std::string sampleName;
		std::vector<double> time_s; // same order as suns; empty without a time column
		// Lab flash data: Suns_true = Suns - sunsOffset (baseline = mean Suns of the last max(5, N/10) rows in time order;
		// NA = estimate on import). Only the decay branch (Suns maximum -> end of file) is analysed; the rise
		// branch is kept in rise* for the preview only.
		bool useSunsOffset = true;
		double sunsOffset = NA;
		std::vector<double> riseSuns, riseVoltage_V, riseTime_s;
		ColumnMap map;
		std::vector<std::string> headers;
		std::vector<std::vector<double>> columns;
		std::string source, voltageColumn, sunsColumn;
		size_t rejectedRows = 0, duplicateRows = 0;
	};
	struct Inputs {
		double temperature_K = 298.15, area_cm2 = 0, thickness_cm = 0, generation_cm3_s = 0, jsc_A_cm2 = 0;
		double chi2_max_V2 = 1e-6, lower_suns = 0, upper_suns = 0;
		bool automatic = true;
		// Point selection: all points with Suns > suns_threshold (and <= upper_suns when set); skips the bisection.
		bool use_threshold = false;
		double suns_threshold = kDefaultSunsThreshold;
		int trim_right = 2, min_points = 8;
		double bandgap_eV = 0, barrier_eV = 0, nv_cm3 = 0, nc_cm3 = 0, na_cm3 = 0;
		double activation_eV = 0, ri0_cm2_s = 0;
		IscSource isc_source = IscSource::Auto;
		double isc_A = 0, suns_level = 1; // typed Isc [A] at the reference illumination; level in AM suns
		SpectrumKind spectrum = SpectrumKind::AM15G;
		std::vector<double> eqe_nm, eqe; // EQE as fraction 0..1, ascending wavelength
		std::string eqe_name;
		double ideality = 0; // typed A (n); 0 = missing
		bool use_user_ideality = false, generation_from_jsc = false;
		bool operator==(const Inputs &) const = default;
	};
	struct Fit {
		double first = NA, second = NA, first_sigma = NA, second_sigma = NA, chi2_V2 = NA;
		bool converged = false, covariance = false;
		std::string status;
	};
	struct Range {
		size_t begin = 0, end = 0;
		int upper_steps = 0, lower_steps = 0;
		double chi2_V2 = NA;
	};
	struct Advanced {
		double ri0_cm2_s = NA, rb0_cm2_s = NA, sh_cm_s = NA, tau_e_s = NA, activation_eV = NA;
		std::string reason;
	};
	struct IscInfo {
		double isc_A = NA, jsc_A_cm2 = NA, sigma_A = NA;
		std::string source, reason; // reason is set when isc_A is not available
	};
	struct Result {
		Fit recombination, diode, diodeUsed; // diode: n fitted freely; diodeUsed: the n selected by the user
		IscInfo isc;
		std::vector<double> suns; // Suns actually analysed (rescaled from Isc when the file has no Suns column)
		double generation_used_cm3_s = NA, n_fitted = NA;
		std::string ideality_source;
		Range range;
		std::vector<double> fitted_V, diode_V, residual_V, pseudo_A_cm2, ideality;
		double jsc_A_cm2 = NA, file_jsc_A_cm2 = NA, jeq_rms_A_cm2 = NA;
		double voc_1sun_V = NA, pff = NA, efficiency = NA, pmax_W_cm2 = NA;
		Advanced advanced;
		std::string status, recombinationReason, pseudoReason;
	};
	double recombinationVoltage(double suns, double sumR0, double rd0, const Inputs &);
	double diodeVoltage(double suns, double n, double j0_A_cm2, const Inputs &);
	void validate(const Inputs &);
	Data importSinton(const std::string &utf8Path);
	Data importNumeric(const std::string &utf8Path); // headerless tab file, raw columns kept
	bool isLabDat(const std::string &utf8Path);
	Data importLabDat(const std::string &utf8Path); // lab 3-line-header table via sst::physics::io
	double estimateSunsOffset(const std::vector<double> &sunsInTimeOrder); // mean of the last max(5, N/10) values
	ColumnMap defaultMap(size_t columns);
	ColumnMap defaultMap(const std::vector<std::string> &headers); // by column names VOC / SunS / t / Isc / Jsc
	Data applyMap(const Data &raw, const ColumnMap &); // re-derives suns / voltage / isc from raw columns
	double temperatureFromName(const std::string &fileName); // "_T297" -> 297, NA when absent
	struct Spectrum {
		std::vector<double> nm, power_W_m2; // power per bin, SCAPS .spe convention
		std::string name;
	};
	Spectrum parseSpectrum(const std::string &text, const std::string &name);
	Spectrum loadSpectrum(SpectrumKind);
	std::vector<std::pair<double, double>> parseEqe(const std::string &text); // nm, fraction (percent detected)
	double iscFromSpectrum(const Spectrum &, const std::vector<double> &eqeNm, const std::vector<double> &eqe,
	                       double area_cm2);
	IscInfo resolveIsc(const Data &, const Inputs &, double *medianJsc = nullptr);
	Fit fitDiodeFixedN(const Data &, const Inputs &, size_t begin, size_t end, double n);
	Fit fitRecombination(const Data &, const Inputs &, size_t begin, size_t end);
	Fit fitDiode(const Data &, const Inputs &, size_t begin, size_t end);
	Range autoRange(const Data &, const Inputs &);
	Result analyze(const Data &, const Inputs &);
	struct Measurement {
		std::string id, name, sample;
		std::shared_ptr<const Data> data;
		Inputs inputs;
	};
	struct Sample {
		std::string id, name;
		Inputs metadata;
	};
	struct Project {
		std::vector<Sample> samples;
		std::vector<Measurement> measurements;
		std::string selected;
	};
} // namespace SST::Prototypes::SunsVocLab
