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
	struct Data {
		std::vector<double> suns, voltage_V, jeq_A_cm2;
		std::vector<std::string> headers;
		std::vector<std::vector<double>> columns;
		std::string source, voltageColumn, sunsColumn;
		size_t rejectedRows = 0, duplicateRows = 0;
	};
	struct Inputs {
		double temperature_K = 298.15, area_cm2 = 0, thickness_cm = 0, generation_cm3_s = 0, jsc_A_cm2 = 0;
		double chi2_max_V2 = 1e-6, lower_suns = 0, upper_suns = 0;
		bool automatic = true;
		int trim_right = 2, min_points = 8;
		double bandgap_eV = 0, barrier_eV = 0, nv_cm3 = 0, nc_cm3 = 0, na_cm3 = 0;
		double activation_eV = 0, ri0_cm2_s = 0;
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
	struct Result {
		Fit recombination, diode;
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
