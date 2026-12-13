#include "Core/dspch.hpp"
#include "Core/JobSystem/ParallelFor.hpp"

#include "Analysis/JFMFitEngine.hpp"
#include "Analysis/JFMMonteCarloStatistics.hpp"
#include "IO/JFMPythonPrefitBridge.hpp"
#include "IO/JFMImportPaths.hpp"

#include "gpu/gpu_backend.hpp"
#include <sst/math/nelder_mead.hpp>
#include <sst/physics/iv.hpp>
#include "solver/objective.hpp"
#include "solver/fit_solver.hpp"
#include "solver/determinability.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <random>

namespace SST::Prototypes::JFM
{
	namespace FitEngineDetail
	{
		enum ParameterIndex : std::size_t
		{
			I0,
			A,
			Rs,
			Rsh,
			Alpha,
			Rsh2,
			Iph,
			ParameterCount
		};

		using ParameterArray = std::array<double, ParameterCount>;
		using FreeMask = std::array<bool, ParameterCount>;

		constexpr std::array<std::string_view, ParameterCount> ParameterNames = {
			"I0", "A", "Rs", "Rsh", "alpha", "Rsh2", "I_ph"};

		struct ModelSpec
		{
			std::string_view id;
			std::vector<std::string_view> parameters;
			GpuModelType gpuType = GpuModelType::SD0;
		};

		std::size_t IndexOf(std::string_view name)
		{
			const auto found = std::find(ParameterNames.begin(), ParameterNames.end(), name);
			return found == ParameterNames.end() ? ParameterCount : static_cast<std::size_t>(std::distance(ParameterNames.begin(), found));
		}

		bool HasParameter(const ModelSpec &model, std::size_t index)
		{
			return std::find(model.parameters.begin(), model.parameters.end(), ParameterNames[index]) != model.parameters.end();
		}

		ParameterArray Defaults()
		{
			return {1.0e-10, 1.5, 0.0, 1.0e15, 2.0, 1.0e15, 0.0};
		}

		ParameterArray ParametersFrom(const std::unordered_map<std::string, JFMParameterEstimate> &values)
		{
			ParameterArray result = Defaults();
			for (std::size_t index = 0; index < ParameterCount; ++index)
			{
				const auto found = values.find(std::string(ParameterNames[index]));
				if (found != values.end())
					result[index] = found->second.value;
			}
			return result;
		}

		void ApplyTunedMetadata(ParameterArray &parameters, const std::unordered_map<std::string, std::string> &metadata)
		{
			for (std::size_t index = 0; index < ParameterCount; ++index)
			{
				const auto found = metadata.find("tuned." + std::string(ParameterNames[index]));
				if (found == metadata.end())
					continue;
				char *end = nullptr;
				const double value = std::strtod(found->second.c_str(), &end);
				if (end != found->second.c_str() && std::isfinite(value))
					parameters[index] = value;
			}
		}

		const std::array<ModelSpec, 10> Models = {{
			{"SD-0", {"I0", "A"}, GpuModelType::SD0},
			{"SD-Rs", {"I0", "A", "Rs"}, GpuModelType::SDRs},
			{"SD-Rsh", {"I0", "A", "Rsh"}, GpuModelType::SDRsh},
			{"SD-RsRsh", {"I0", "A", "Rs", "Rsh"}, GpuModelType::SDRsRsh},
			{"SD-0-I_ph", {"I0", "A", "I_ph"}, GpuModelType::SD0Iph},
			{"SD-Rs-I_ph", {"I0", "A", "Rs", "I_ph"}, GpuModelType::SDRsIph},
			{"SD-Rsh-I_ph", {"I0", "A", "Rsh", "I_ph"}, GpuModelType::SDRshIph},
			{"SD-RsRsh-I_ph", {"I0", "A", "Rs", "Rsh", "I_ph"}, GpuModelType::SDRsRshIph},
			{"SD-RsRsh-alpha-Rsh2", {"I0", "A", "Rs", "Rsh", "alpha", "Rsh2"}, GpuModelType::SDRsRshAlphaRsh2},
			{"SD-RsRsh-alpha-Rsh2-I_ph", {"I0", "A", "Rs", "Rsh", "alpha", "Rsh2", "I_ph"}, GpuModelType::SDRsRshAlphaRsh2Iph},
		}};

		const ModelSpec *FindModel(std::string_view id)
		{
			const auto model = std::find_if(Models.begin(), Models.end(), [id](const ModelSpec &candidate) {
				return candidate.id == id;
			});
			return model == Models.end() ? nullptr : &*model;
		}

		double Evaluate(const ModelSpec &model, double voltage, double temperature, const ParameterArray &parameters) noexcept
		{
			const double current = lm::current(model.gpuType, voltage, parameters.data(), temperature, nullptr, true);
			return std::isfinite(current) ? current : std::numeric_limits<double>::quiet_NaN();
		}

		double Evaluate(const ModelSpec &model, double voltage, double temperature, const double *parameters) noexcept
		{
			ParameterArray values{};
			std::copy_n(parameters, values.size(), values.begin());
			return Evaluate(model, voltage, temperature, values);
		}

		StructuredError MakeError(std::string details)
		{
			return StructuredError{
				ErrorCategory::Validation,
				Severity::Error,
				"JFM fit failed.",
				std::move(details),
				"Check model, fit range, parameter bounds, and temperature.",
				"JFMFitEngine",
				"jfm.fit"};
		}

		const std::vector<double> &Current(const JFMCharacteristicRecord &characteristic)
		{
			return characteristic.data->currentDensity.empty() ? characteristic.data->current : characteristic.data->currentDensity;
		}

		struct FitData
		{
			std::vector<double> voltage;
			std::vector<double> current;
			std::vector<double> sigma;
            GpuParamLayout objective;
		};

		FitData BuildFitData(const JFMCharacteristicRecord &characteristic, const JFMPrefitState &prefit, const JFMFitMonteCarloSettings &settings)
		{
			FitData result;
			const std::vector<double> &sourceCurrent = Current(characteristic);
			const std::size_t count = characteristic.data->voltage.size();
            if (sourceCurrent.size() != count) return result;
            const double lower = prefit.fitRange.lowerVoltage;
            const double upper = prefit.fitRange.upperVoltage;
            if (!std::isfinite(lower) || !std::isfinite(upper) || upper <= lower)
                return result;
            const double factor = settings.monteCarloNoisePercent / 100.0;
            auto &policy = result.objective;
            // Reverse-current points outside a dark fit must not change its regression weights.
            bool dark = true;
            for (std::size_t i=0;i<count;++i) {
                const double v=characteristic.data->voltage[i];
                if ((!std::isfinite(v) || (v>=lower-1e-12 && v<=upper+1e-12)) && !(sourceCurrent[i]>0)) { dark=false; break; }
            }
            policy.objective = settings.objectiveMode == "signed_sigma" ? JfmObjective::SignedSigma :
                settings.objectiveMode == "isc_shift" || (settings.objectiveMode == "auto" && !dark) ? JfmObjective::IscShift : JfmObjective::LogLegacy;
            policy.sigma_rel = factor; policy.switch_k = settings.objectiveSwitchK;
            if (policy.objective != JfmObjective::LogLegacy) {
                std::vector<double> magnitudes; magnitudes.reserve(sourceCurrent.size());
                for (double y : sourceCurrent) magnitudes.push_back(std::abs(y));
                const double maximum = *std::max_element(magnitudes.begin(),magnitudes.end());
                auto middle = magnitudes.begin()+magnitudes.size()/2;
                std::nth_element(magnitudes.begin(),middle,magnitudes.end());
                // fitfix9: the median stabilizer is only needed where the current crosses zero (light curve near Voc); elsewhere pure
                // relative weights, kept finite by the 1e-12*max|y| guard. A user-set floor always wins.
                bool positive=false,negative=false;
                for (std::size_t i=0;i<count;++i) {
                    const double v=characteristic.data->voltage[i];
                    if (std::isfinite(v) && v>=lower-1e-12 && v<=upper+1e-12) {positive|=sourceCurrent[i]>0;negative|=sourceCurrent[i]<0;}
                }
                const double guard = maximum*1e-12;
                const double scale = std::max(*middle,guard);
                policy.sigma_abs = settings.sigmaAbsolute > 0 ? settings.sigmaAbsolute : positive&&negative ? scale*1e-4 : guard;
                if (policy.objective == JfmObjective::IscShift)
                    policy.shift = lm::iscShift(characteristic.data->voltage.data(), sourceCurrent.data(), static_cast<int>(count));
            }
            for (std::size_t index = 0; index < count; ++index)
            {
                const double voltage = characteristic.data->voltage[index];
                if (std::isfinite(voltage) && (voltage < lower - 1e-12 || voltage > upper + 1e-12))
                    continue;
                result.voltage.push_back(voltage);
                result.current.push_back(sourceCurrent[index]);
                result.sigma.push_back(std::abs(sourceCurrent[index] * factor) + policy.sigma_abs);
            }
			return result;
		}

        std::string ValidateData(const FitData &data)
        {
            if (data.voltage.size() < 2)
                return "Invalid or empty fit range; choose increasing voltage bounds.";
            if (!std::isfinite(data.objective.sigma_rel) || data.objective.sigma_rel < 0 || data.objective.sigma_rel > 1 ||
                !std::isfinite(data.objective.sigma_abs) || data.objective.sigma_abs < 0)
                return "Invalid noise model: sigma must be finite and nonnegative.";
            if (!std::isfinite(data.objective.shift))
                return "Objective domain: isc_shift requires measured data bracketing V=0; use signed_sigma otherwise.";
            if (!(data.objective.switch_k > 0) || !std::isfinite(data.objective.switch_k))
                return "Objective switch k must be finite and positive.";
            for (std::size_t i = 0; i < data.voltage.size(); ++i) {
                if (!std::isfinite(data.voltage[i]) || !std::isfinite(data.current[i]))
                    return "Objective domain: non-finite voltage or current.";
                if (data.objective.objective != JfmObjective::LogLegacy && !(data.sigma[i]>0))
                    return "Cannot infer a nonzero instrument floor from these data; set a positive absolute sigma floor.";
                if (data.objective.objective == JfmObjective::LogLegacy && (!(data.current[i]>0) || data.current[i]==1))
                    return "Objective domain: log_legacy requires positive current different from 1.";
            }
            return {};
        }

		JFMParameterSolverSetting ParameterSetting(const JFMFitMonteCarloSettings &settings, std::size_t index)
		{
			const auto found = settings.parameters.find(std::string(ParameterNames[index]));
			if (found != settings.parameters.end() && std::isfinite(found->second.minimum) && std::isfinite(found->second.maximum) && found->second.minimum < found->second.maximum)
				return found->second;
			const std::array<JFMParameterSolverSetting, ParameterCount> fallback = {{
				{1.0e-300, 1.0, true}, {0.0, 5.0, true}, {0.0, 1.0e9, true},
				{1.0e-6, 1.0e15, true}, {0.1, 10.0, true}, {1.0e-6, 1.0e15, true}, {0.0, 1.0e6, true}}};
			return fallback[index];
		}

		JFMParameterSolverSetting ParameterSettingIncludingValue(const JFMFitMonteCarloSettings &settings, std::size_t index, double value)
		{
			JFMParameterSolverSetting setting = ParameterSetting(settings, index);
			if (!std::isfinite(value))
				return setting;
			const JFMParameterSolverSetting fallback = ParameterSetting(JFMFitMonteCarloSettings{}, index);
			if (value < setting.minimum)
				setting.minimum = std::min(fallback.minimum, value);
			if (value > setting.maximum)
				setting.maximum = std::max(fallback.maximum, value);
			if (setting.minimum == setting.maximum)
				setting.maximum = std::nextafter(setting.minimum, std::numeric_limits<double>::infinity());
			return setting;
		}

        GpuParamLayout Layout(const ModelSpec &model, double temperature, const ParameterArray &start,
            const ParameterArray &fixed, const FreeMask &freeMask, const JFMFitMonteCarloSettings &settings, int count)
        {
            GpuParamLayout layout;
            layout.n_total = ParameterCount; layout.T = temperature;
            for (std::size_t k = 0; k < ParameterCount; ++k) {
                const bool free = HasParameter(model, k) && freeMask[k];
                const double value = free ? start[k] : fixed[k];
                const auto bounds = ParameterSettingIncludingValue(settings, k, value);
                layout.fixed_values[k] = std::clamp(value, bounds.minimum, bounds.maximum);
                if (free) {
                    const int j = layout.n_free++;
                    layout.free_to_total[j] = static_cast<int>(k);
                    layout.min_bounds[j] = bounds.minimum; layout.max_bounds[j] = bounds.maximum;
                }
            }
            layout.dof = std::max(1, count-layout.n_free);
            return layout;
        }
        struct SolverOutput {
            ParameterArray parameters{};
            sst::math::FitResult result;
            lm::FitOutcome outcome;
            std::string backend = "cpu";
        };
        GpuNmConfig FitConfig(const JFMFitMonteCarloSettings &settings, int maxIterations) {
            GpuNmConfig config; config.max_iter = std::max(1, maxIterations); config.reduced_chi2_tol = -1;
            config.recovery = settings.recoveryStrategy == "single_start" ? JfmRecovery::SingleStart : settings.recoveryStrategy == "local2_v1" ? JfmRecovery::Local2V1 : JfmRecovery::HybridV1;
            return config;
        }
        void FillResult(SolverOutput &out, const GpuParamLayout &layout) {
            double full[8]; lm::full(layout, out.outcome.result.p, full);
            std::copy_n(full, ParameterCount, out.parameters.begin());
            out.result.chi2_min = out.outcome.result.chi;
            out.result.reduced_chi2_min = out.result.chi2_min / layout.dof;
            out.result.iterations = out.outcome.result.iterations;
            out.result.converged = out.outcome.result.status == 1 && !out.outcome.flat;
            out.result.stop_reason = lm::stopReason(out.outcome.result.status, out.outcome.flat);
        }
        SolverOutput Solve(const ModelSpec &model, const FitData &data, double temperature,
            ParameterArray start, const ParameterArray &fixed, const FreeMask &freeMask,
            const JFMFitMonteCarloSettings &settings, int maxIterations, uint64_t seed = 0, int sample = 0, double perturb = 0, JobContext* context = nullptr)
        {
            auto layout = Layout(model, temperature, start, fixed, freeMask, settings, static_cast<int>(data.voltage.size()));
            layout.objective = data.objective.objective; layout.shift = data.objective.shift;
            layout.sigma_rel = data.objective.sigma_rel; layout.sigma_abs = data.objective.sigma_abs;
            layout.switch_k = data.objective.switch_k;
            layout.point_sigma = data.sigma.data();
            const GpuNmConfig config = FitConfig(settings, maxIterations);
            SolverOutput out;
            if (settings.preferGpu && JFMGpuAvailable() && layout.n_free > 0) {
                GpuMonteCarloRequest request; request.model_type = model.gpuType; request.layout = layout;
                request.nm_config = config; request.use_lm = settings.fitMethod == "lm";
                request.voltages = data.voltage; request.true_current = data.current;
                request.generate_noise = false; request.sigma = data.sigma; request.n_samples = 1; request.noise_pct = 0;
                request.noise_seed = seed; request.sample_offset = sample;
                request.start_perturbation_pct = perturb;
                auto gpu = gpuRunMonteCarlo(request);
                if (gpu.success && gpu.results.size() == 1) {
                    const auto &r = gpu.results.front(); out.backend = "cuda";
                    std::copy_n(r.best_free_params, layout.n_free, out.outcome.result.p);
                    out.outcome.result.chi = r.objective_chi2; out.outcome.result.status = r.stop_status;
                    out.outcome.result.iterations = r.iterations; out.outcome.lm_status = r.lm_status; out.outcome.restartCount = r.restartCount;
                    out.outcome.fallback = r.lm_fallback != 0; out.outcome.flat = r.flat_directions != 0;
                    out.outcome.minimumStatus = r.minimumStatus;
                }
            }
            if (out.backend == "cpu") {
            out.outcome = lm::fitSample(model.gpuType, layout, config, data.voltage.data(), data.current.data(),
                static_cast<int>(data.voltage.size()), seed, sample, perturb, settings.fitMethod == "lm",
                context ? +[](void* p) { static_cast<JobContext*>(p)->ThrowIfCancellationRequested(); } : nullptr, context);
            }
            FillResult(out, layout);
            return out;
        }

		FreeMask AllModelParameters(const ModelSpec &model)
		{
			FreeMask result{};
			for (std::size_t index = 0; index < ParameterCount; ++index)
				result[index] = HasParameter(model, index);
			return result;
		}

		FreeMask MonteCarloParameters(const ModelSpec &model, const JFMFitMonteCarloSettings &settings)
		{
			FreeMask result{};
			for (std::size_t index = 0; index < ParameterCount; ++index)
				result[index] = HasParameter(model, index) && ParameterSetting(settings, index).monteCarloFree;
			return result;
		}

		std::unordered_map<std::string, double> ParameterMap(const ModelSpec &model, const ParameterArray &values)
		{
			std::unordered_map<std::string, double> result;
			for (std::string_view name : model.parameters)
				result[std::string(name)] = values[IndexOf(name)];
			return result;
		}

		std::vector<double> EvaluateCurve(const ModelSpec &model, const std::vector<double> &voltage, double temperature, const ParameterArray &parameters)
		{
			std::vector<double> current(voltage.size());
			lm::cpu::currents(model.gpuType, voltage.data(), voltage.size(), parameters.data(), temperature, current.data());
			for (double& value : current) if (!std::isfinite(value)) value = std::numeric_limits<double>::quiet_NaN();
			return current;
		}

        JFMObjectiveSummary ObjectiveSummary(const FitData &data, const JFMCharacteristicRecord &record) {
            JFMObjectiveSummary out;
            out.mode = data.objective.objective == JfmObjective::LogLegacy ? "log_legacy" : data.objective.objective == JfmObjective::IscShift ? "isc_shift" : "signed_sigma";
            out.currentUnit = record.data->currentDensity.empty() ? "A" : "A/m2";
            const auto role = record.data->currentDensity.empty() ? "current" : "current_density";
            for (const auto &column : record.info.columns) if (column.role == role && !column.unit.empty()) out.currentUnit = column.unit;
            out.shift = data.objective.shift; out.sigmaAbsolute = data.objective.sigma_abs;
            out.sigmaRelative = data.objective.sigma_rel; out.switchK = data.objective.switch_k;
            for (std::size_t i=0;i<data.current.size();++i)
                if (out.mode == "signed_sigma" || (out.mode == "isc_shift" && data.current[i]+out.shift <= out.switchK*data.sigma[i])) ++out.linearPoints;
                else ++out.logPoints;
            return out;
        }

        JFMDeterminability Diagnose(const ModelSpec& model, const FitData& data, double temperature,
            SolverOutput& solved, const FreeMask& freeMask, const JFMFitMonteCarloSettings& settings, JobContext* context) {
            auto layout=Layout(model,temperature,solved.parameters,solved.parameters,freeMask,settings,static_cast<int>(data.voltage.size()));
            layout.objective=data.objective.objective;layout.point_sigma=data.sigma.data();
            double accepted[8]={};
            for(int j=0;j<layout.n_free;++j)accepted[j]=solved.parameters[layout.free_to_total[j]];
            const auto refitConfig=FitConfig(settings,settings.fitMaxIterations);
            const auto numeric=lm::determinability(model.gpuType,layout,accepted,data.voltage.data(),data.current.data(),
                static_cast<int>(data.voltage.size()),solved.result.chi2_min,solved.outcome.minimumStatus,
                settings.fitMaxIterations,context?+[](void* p){static_cast<JobContext*>(p)->ThrowIfCancellationRequested();}:nullptr,context,
                lm::maxLowerMinimumAdoptions,&refitConfig,settings.fitMethod=="lm");
            // fitfix8: a profile solve found a lower minimum and the full refit from it was adopted; everything below refers to that point.
            if(numeric.adoptedLowerMinima>0) {
                solved.outcome=numeric.pointOutcome;
                FillResult(solved,layout);
                for(int j=0;j<layout.n_free;++j)accepted[j]=numeric.point[j];
            }
            JFMDeterminability out;
            out.adoptedLowerMinima=numeric.adoptedLowerMinima;
            out.screeningMilliseconds=numeric.screeningMilliseconds;out.profileMilliseconds=numeric.profileMilliseconds;
            out.profileSolves=numeric.profileSolves;out.minimumProfileDelta=numeric.minimumProfileDelta;
            for(auto name:model.parameters) {
                auto& p=out.parameters[std::string(name)];p.fixed=!freeMask[IndexOf(name)];
                if(p.fixed) {p.classification=JFMParameterClass::NotDeterminable;p.reason="fixed by settings; not a measured result";}
            }
            for(int j=0;j<layout.n_free;++j) {
                const std::string name(ParameterNames[layout.free_to_total[j]]);
                auto& p=out.parameters[name];const auto& source=numeric.parameters[j];
                p.deltaChiSquared=lm::profileDelta99;p.confidence=lm::profileConfidence;
                p.nuisanceBoundary=source.nuisanceBoundary;
                if(std::isfinite(source.interval68[0]) && std::isfinite(source.interval68[1]))p.profileInterval68=source.interval68;
                if(std::isfinite(source.interval95[0]) && std::isfinite(source.interval95[1]))p.profileInterval95=source.interval95;
                out.parameterNames.push_back(name);out.singularValues.push_back(numeric.singularValues[j]);
                p.classification=static_cast<JFMParameterClass>(source.classification);
                if(std::isfinite(source.relativeCrb))p.relativeCrb=source.relativeCrb;
                p.profiled=source.profiled;p.conductance=layout.free_to_total[j]==3 || layout.free_to_total[j]==5;
                p.lowerClosed=source.lowerClosed;p.upperClosed=source.upperClosed;
                if(source.lowerClosed)p.lower=source.lower;
                if(source.upperClosed)p.upper=source.upper;
                if(std::isfinite(source.bound95[0]))p.bound95Lower=source.bound95[0];
                if(std::isfinite(source.bound95[1]))p.bound95Upper=source.bound95[1];
                p.reason=!numeric.supported?(data.objective.objective!=JfmObjective::SignedSigma?"requires signed_sigma with nonzero instrument noise; refit":
                    data.voltage.size()<=static_cast<std::size_t>(layout.n_free)?"insufficient fit-window points for Fisher screening":"nonfinite Fisher sensitivity or noise; fit unreliable") :
                    solved.outcome.minimumStatus!=JfmMinimumStatus::Passed?"point minimum check failed or unchecked" :
                    numeric.lowerMinimum?"profile found a lower objective; accepted minimum is unreliable" :
                    numeric.profileFailed?"nuisance refit did not converge; profile unresolved" :
                    !p.profiled?"Fisher relative CRB <= 0.5; local two-sided screening" :
                    p.lowerClosed && p.upperClosed?"pilotc1-calibrated profile closed on both sides; empirical worst-group confidence; chi-square(1) nominal 99%, independent coverage pending" :
                    p.lowerClosed || p.upperClosed?"pilotc1-calibrated profile closed on one side; other side reaches physical/search bound" :
                    "pilotc1-calibrated profile open on both sides in the physical/search range";
                for(int k=0;k<layout.n_free;++k)if(k!=j) {
                    double correlation=0;bool sharedNull=false;
                    const double a=numeric.parameters[j].relativeCrb,b=numeric.parameters[k].relativeCrb;
                    for(int direction=0;direction<layout.n_free;++direction) {
                        const double s=numeric.singularValues[direction],u=numeric.directions[j*8+direction],w=numeric.directions[k*8+direction];
                        if(s<=numeric.singularValues[layout.n_free-1]*1e-14)sharedNull|=std::abs(u)>1e-8 && std::abs(w)>1e-8;
                        else if(std::isfinite(a) && std::isfinite(b) && a>0 && b>0)correlation+=(u/s/a)*(w/s/b);
                    }
                    if(sharedNull || std::abs(correlation)>=.8)p.couplingPartners.emplace_back(ParameterNames[layout.free_to_total[k]]);
                }
            }
            for(int direction=0;direction<std::min(2,layout.n_free);++direction)
                for(int j=0;j<layout.n_free;++j)out.weakestDirections.push_back(numeric.directions[j*8+direction]);
            if(numeric.supported && std::abs(solved.parameters[Alpha]-1)<1e-12 && HasParameter(model,Rsh2)) {
                double variance=0;bool invariant=true;
                for(int k=0;k<layout.n_free;++k) {
                    double component=0;
                    for(int j=0;j<layout.n_free;++j)if(layout.free_to_total[j]==Rsh || layout.free_to_total[j]==Rsh2)
                        component-=numeric.directions[j*8+k]/accepted[j];
                    if(numeric.singularValues[k]<=numeric.singularValues[layout.n_free-1]*1e-14)invariant&=std::abs(component)<1e-10*(1/solved.parameters[Rsh]+1/solved.parameters[Rsh2]);
                    else variance+=std::pow(component/numeric.singularValues[k],2);
                }
                const double sum=1/solved.parameters[Rsh]+1/solved.parameters[Rsh2];
                if(invariant && !numeric.lowerMinimum && !numeric.profileFailed && solved.outcome.minimumStatus==JfmMinimumStatus::Passed && std::sqrt(variance)<=.5*sum)
                    {out.shuntSum=sum;out.shuntSumStandardError=std::sqrt(variance);}
            }
            return out;
        }
		double FinalMonteCarloChiSquared(
			const ModelSpec &model,
			const std::vector<double> &voltage,
			const std::vector<double> &trueCurrent,
			double temperature,
			const ParameterArray &parameters,
			double noisePercent, const FitData &data)
		{
			ZoneScopedN("JFM.MC.finalChiSquared");
			const double noise = std::clamp(noisePercent, 0.0, 100.0) / 100.0;
			double chiSquared = 0.0;
			const std::size_t count = std::min(voltage.size(), trueCurrent.size());
			for (std::size_t index = 0; index < count; ++index)
			{
				const double fitCurrent = Evaluate(model, voltage[index], temperature, parameters);
                if (data.objective.objective != JfmObjective::LogLegacy) {
                    if (data.sigma[index] == 0) continue;
                    const double r = lm::statisticalResidual(fitCurrent, trueCurrent[index], data.sigma[index], data.objective);
                    chiSquared += r*r;
                    continue;
                }
				if (!(trueCurrent[index] > 0.0) || !(fitCurrent > 0.0) || !std::isfinite(trueCurrent[index]) || !std::isfinite(fitCurrent))
					return std::numeric_limits<double>::infinity();
				const double residual = (lm::shared_log(fitCurrent) - lm::shared_log(trueCurrent[index])) / (noise == 0.0 ? 1.0 : noise);
				if (!std::isfinite(residual))
					return std::numeric_limits<double>::infinity();
				chiSquared += residual * residual;
			}
			return noise == 0.0 && data.objective.sigma_abs == 0.0 ? 0.0 : chiSquared;
		}
	} // namespace FitEngineDetail

	using namespace FitEngineDetail;

	const std::vector<std::string_view> &JFMModelParameterNames(std::string_view modelId)
	{
		static const std::vector<std::string_view> empty;
		const ModelSpec *model = FindModel(modelId);
		return model == nullptr ? empty : model->parameters;
	}

	double EvaluateJFMCurrent(std::string_view modelId, double voltage, double temperatureK, const std::unordered_map<std::string, double> &parameters) noexcept
	{
		const ModelSpec *model = FindModel(modelId);
		if (model == nullptr)
			return std::numeric_limits<double>::quiet_NaN();
		ParameterArray values = Defaults();
		for (std::size_t index = 0; index < ParameterCount; ++index)
		{
			if (const auto found = parameters.find(std::string(ParameterNames[index])); found != parameters.end())
				values[index] = found->second;
		}
		return Evaluate(*model, voltage, temperatureK, values);
	}

	Result<JFMFitComputation> RunJFMSimplexFit(
		const JFMCharacteristicRecord &characteristic,
		const JFMFitMonteCarloSettings &settings,
		bool useTunedStart, JobContext* context)
	{
		if(settings.recoveryStrategy!="single_start" && settings.recoveryStrategy!="local2_v1" && settings.recoveryStrategy!="hybrid_v1")
            return MakeError("Invalid recovery strategy.");
        if (context) context->ThrowIfCancellationRequested();
        if (characteristic.data == nullptr || characteristic.data->voltage.empty())
			return MakeError("Characteristic data is unavailable.");
		if (!characteristic.info.temperatureK)
			return MakeError("Characteristic temperature is missing.");
		if (!characteristic.info.prefit || characteristic.info.prefit->status != "completed")
			return MakeError("Completed prefit is required as the fit start point.");
		const ModelSpec *model = FindModel(characteristic.info.prefit->modelId);
		if (model == nullptr)
			return MakeError("Unsupported model: " + characteristic.info.prefit->modelId);

		const ParameterArray prefitStart = ParametersFrom(characteristic.info.prefit->parameters);
		ParameterArray tuned = prefitStart;
		ApplyTunedMetadata(tuned, characteristic.info.metadata);
		const ParameterArray start = useTunedStart ? tuned : prefitStart;
		const FitData data = BuildFitData(characteristic, *characteristic.info.prefit, settings);
		if (const auto error = ValidateData(data); !error.empty())
			return MakeError(error);
		if (data.voltage.size() < model->parameters.size() + 2)
			return MakeError("Fit range contains too few points.");
        for (double voltage : data.voltage)
            if (!std::isfinite(Evaluate(*model, voltage, *characteristic.info.temperatureK, start)))
                return MakeError("Model domain: invalid parameters or negative junction voltage with fractional alpha.");
		SolverOutput solved = Solve(*model, data, *characteristic.info.temperatureK, start, tuned, MonteCarloParameters(*model, settings), settings, settings.fitMaxIterations, 0, 0, 0, context);

        if (!std::isfinite(solved.result.chi2_min)) return MakeError("Objective or model domain is non-finite; no fit was accepted.");
        // Diagnose may replace the point by a lower minimum found by the profile (fitfix8), so it runs before the state is filled.
        auto determinability = Diagnose(*model, data, *characteristic.info.temperatureK, solved, MonteCarloParameters(*model, settings), settings, context);
		JFMFitComputation output;
		output.state.objective = ObjectiveSummary(data, characteristic);
		output.state.modelId = std::string(model->id);
		output.state.status = "completed";
		output.state.fitRange = characteristic.info.prefit->fitRange;
		output.state.chiSquared = solved.result.chi2_min;
		output.state.reducedChiSquared = solved.result.reduced_chi2_min;
		output.state.iterations = solved.result.iterations;
		output.state.converged = solved.result.converged;
		output.state.backend = solved.backend;
        output.state.accepted = true;
        if (settings.fitMethod == "nm")
            output.state.warnings.push_back("NM uses LM terminal refinement to verify numerical stationarity.");
        output.state.flatDirections = solved.outcome.flat;
        output.state.fitMethod = settings.fitMethod == "nm" ? "NM" : solved.outcome.fallback ? "LM→NM" : "LM";
        output.state.stopReason = solved.result.stop_reason;
        output.state.lmStatus = solved.outcome.lm_status;
        output.state.restartCount = solved.outcome.restartCount;
        output.state.recoveryStrategy = settings.recoveryStrategy;
        output.state.minimumStatus = static_cast<JFMMinimumStatus>(solved.outcome.minimumStatus);
        if (output.state.restartCount) output.state.warnings.push_back(solved.outcome.result.status == 1
            ? "Recovered after " + std::to_string(output.state.restartCount) + " restarts" : "Restart budget exhausted");
		if (!solved.result.converged)
			output.state.warnings.push_back("Fit stopped: " + solved.result.stop_reason);
		for (std::string_view name : model->parameters)
			output.state.parameters[std::string(name)] = JFMParameterEstimate{solved.parameters[IndexOf(name)], std::nullopt, "fit_" + solved.backend + "_" + settings.fitMethod, {}};
		output.state.determinability=std::move(determinability);
        if(output.state.determinability.adoptedLowerMinima>0)
            output.state.warnings.push_back("Profile found a lower minimum than the point fit; refitted from it ("+std::to_string(output.state.determinability.adoptedLowerMinima)+"x). Parameters and chi-square are from the refit.");
        if(output.state.determinability.minimumProfileDelta < -1e-9*std::max(1.,std::abs(output.state.chiSquared))) {
            output.state.minimumStatus=JFMMinimumStatus::Failed;
            output.state.warnings.push_back("Profile found a lower objective; fit unreliable. Refit before interpreting parameters.");
        }
		output.curve.voltage = characteristic.data->voltage;
		output.curve.current = EvaluateCurve(*model, output.curve.voltage, *characteristic.info.temperatureK, solved.parameters);
		return output;
	}

	bool JFMGpuAvailable(std::string *message)
	{
		const GpuDeviceStatus status = gpuQueryDevice();
		if (message != nullptr)
			*message = status.message.empty() ? status.name : status.message;
		return status.available;
	}

	std::vector<double> JFMMonteCarloNoisyCurve(const JFMMonteCarloResult &result, std::size_t sample)
	{
		const auto points=result.voltage.size();
		if (sample >= result.samples.size() || points == 0) return {};
		if (sample < result.noisyCurrent.size()/points)
			return {result.noisyCurrent.begin()+sample*points,result.noisyCurrent.begin()+(sample+1)*points};
		if (!result.noiseSeed || result.noiseAmplitude.size()!=points || result.idealCurrent.size()!=points
            || (result.noiseRecipeVersion!=1 && result.noiseRecipeVersion!=2)) return {};
		std::vector<double> curve(points);
		for (std::size_t point=0;point<points;++point) {
            const auto noise=result.noiseRecipeVersion==1 ?
                lm::legacyNormal(*result.noiseSeed+sample*0xD1B54A32D192ED03ULL,static_cast<int>(point)) :
                lm::normal(*result.noiseSeed,static_cast<int>(result.firstSampleId.value_or(0)+sample),
                    result.noisePointIndices.empty()?static_cast<int>(point):result.noisePointIndices.at(point));
			curve[point]=result.idealCurrent[point]+noise*result.noiseAmplitude[point];
        }
		return curve;
	}

	int JFMMonteCarloSampleLimit(std::string_view modelId)
	{
		const auto &parameters = JFMModelParameterNames(modelId);
		// Scatter plots and the Python API consume full parameter samples, capped at 64 MiB.
		return parameters.empty() ? 0 : static_cast<int>((64 * 1024 * 1024) /
			(sizeof(JFMMonteCarloSample) + parameters.size() * sizeof(double) + 128));
	}

	Result<JFMMonteCarloComputation> RunJFMMonteCarlo(
		const JFMCharacteristicRecord &characteristic,
		const JFMPrefitState &prefit,
		const JFMFitState &fit,
		const JFMFitMonteCarloSettings &settings, JobContext* context, std::optional<std::uint64_t> firstSampleId)
	{
        if (context) context->ThrowIfCancellationRequested();
        if(settings.recoveryStrategy!="single_start" && settings.recoveryStrategy!="local2_v1" && settings.recoveryStrategy!="hybrid_v1")
            return MakeError("Invalid recovery strategy.");
		if (characteristic.data == nullptr || !characteristic.info.temperatureK)
			return MakeError("Characteristic data or temperature is unavailable.");
		const ModelSpec *model = FindModel(fit.modelId);
		if (model == nullptr || prefit.modelId != fit.modelId)
			return MakeError("Prefit and fit models do not match.");
		ParameterArray prefitValues = ParametersFrom(prefit.parameters);
		ParameterArray fitValues = ParametersFrom(fit.parameters);
		const FreeMask freeMask = MonteCarloParameters(*model, settings);
		JFMFitMonteCarloSettings monteCarloSolverSettings = settings;
        monteCarloSolverSettings.recoveryStrategy = fit.recoveryStrategy;
        monteCarloSolverSettings.preferGpu = false;
		monteCarloSolverSettings.fitReducedChiSquaredTolerance = -1.0;

		if (firstSampleId && (*firstSampleId > INT32_MAX
            || settings.monteCarloSamples < 1 || static_cast<std::uint64_t>(settings.monteCarloSamples) > std::uint64_t{INT32_MAX}+1-*firstSampleId))
            return MakeError("Invalid FP64 chunk range; RNG v2 uses nonnegative 31-bit sample IDs.");
        JFMMonteCarloComputation output;
        output.result.firstSampleId = firstSampleId;
        output.result.pointMinimumStatus = fit.minimumStatus;
        output.result.adoptedLowerMinima = fit.determinability.adoptedLowerMinima;
        for(auto name:model->parameters) {
            const auto found=fit.determinability.parameters.find(std::string(name));
            output.result.determinability.push_back(found==fit.determinability.parameters.end()?JFMParameterDeterminability{}:found->second);
        }
        output.result.estimatorParity = true;
		output.state.modelId = fit.modelId;
		output.state.sampleCount = settings.monteCarloSamples;
		output.state.noisePercent = settings.monteCarloNoisePercent;
        output.state.startPerturbationPercent = 0;
		output.state.seed = settings.monteCarloSeed;
		for (std::string_view name : model->parameters)
			output.result.parameterNames.emplace_back(name);
		output.result.freeParameterCount = static_cast<int>(std::count(freeMask.begin(), freeMask.end(), true));
		auto attachCurvesToResult = [&output]() {
            if (output.state.acceptedCount == 0) {
                output.state.status = "failed";
                output.state.warnings.push_back("No accepted Monte Carlo samples: non-finite objective or model domain.");
            }
            if (!output.result.confidenceAvailable)
                output.state.warnings.push_back("Zero noise variance: chi_squared=0 is a sentinel; confidence classes are unavailable.");
		};

		const FitData source = BuildFitData(characteristic, prefit, settings);
		output.result.fitPointCount = static_cast<int>(source.voltage.size());
        if (const auto error = ValidateData(source); !error.empty())
            return MakeError(error);
        if (settings.monteCarloSamples <= 0 || !std::isfinite(settings.monteCarloNoisePercent) || settings.monteCarloNoisePercent < 0.0
            || !std::isfinite(settings.sigmaAbsolute) || settings.sigmaAbsolute < 0)
            return MakeError("Invalid Monte Carlo sample count or noise percent.");
        // Full parameter samples are consumed by scatter plots and the Python API.
        // Bound them at 64 MiB; counters aggregate during fitting, with no S x N scratch.
        const int sampleLimit = JFMMonteCarloSampleLimit(fit.modelId);
        if (settings.monteCarloSamples > sampleLimit)
            return MakeError("Monte Carlo parameter results exceed the 64 MiB memory budget; reduce the sample count to at most " + std::to_string(sampleLimit) + ".");
        output.state.objective = ObjectiveSummary(source, characteristic);
        output.result.currentUnit = output.state.objective.currentUnit;
        output.result.confidenceAvailable = settings.monteCarloNoisePercent > 0.0 || settings.sigmaAbsolute > 0;
        output.result.voltage = characteristic.data->voltage;
        {
            int outside=static_cast<int>(source.voltage.size());
            std::size_t sourcePoint=0;
            for(double voltage:output.result.voltage) {
                const bool inWindow=sourcePoint<source.voltage.size() && voltage==source.voltage[sourcePoint];
                output.result.noisePointIndices.push_back(inWindow?static_cast<int>(sourcePoint++):outside++);
            }
            if(source.voltage.size()==output.result.voltage.size())output.result.noisePointIndices.clear();
        }
		output.result.idealCurrent = EvaluateCurve(*model, output.result.voltage, *characteristic.info.temperatureK, fitValues);
        for (auto name:model->parameters) {
            const auto k=IndexOf(name);
            const auto bounds=ParameterSettingIncludingValue(settings,k,freeMask[k] ? prefitValues[k] : fitValues[k]);
            output.result.parameterLowerBounds.push_back(bounds.minimum);
            output.result.parameterUpperBounds.push_back(bounds.maximum);
            output.result.parameterFree.push_back(freeMask[k]);
        }
        std::vector<std::size_t> conditionedPoints;
        for (std::size_t point=0;point<output.result.idealCurrent.size();++point) {
            double& current=output.result.idealCurrent[point];
            const bool inWindow=output.result.noisePointIndices.empty() || output.result.noisePointIndices[point]<source.voltage.size();
            if(!std::isfinite(current))current=Evaluate(*model,output.result.voltage[point],*characteristic.info.temperatureK,fitValues);
            // shortcut: condition on unmodelled context; a reverse-bias model is needed to resample it.
            if(!std::isfinite(current) && !inWindow && std::isfinite(Current(characteristic)[point])) {
                current=Current(characteristic)[point];conditionedPoints.push_back(point);
            }
            if (!std::isfinite(current) || (inWindow && source.objective.objective == JfmObjective::LogLegacy && (!(current > 0.0) || current == 1.0)))
                return MakeError("Model domain: non-finite or non-positive current (possibly negative junction voltage with fractional alpha). Choose a positive fit range and valid parameters.");
        }
        if(!conditionedPoints.empty())output.state.warnings.push_back("Model is undefined at "+std::to_string(conditionedPoints.size())+" points outside the fit window; those measurements are held fixed during full-curve MC prefit.");
        const double factor = std::clamp(settings.monteCarloNoisePercent, 0.0, 100.0) / 100.0;
		output.result.currentSigma.resize(output.result.idealCurrent.size());
		for (std::size_t index = 0; index < output.result.idealCurrent.size(); ++index)
            // Generation follows the instrument recipe; the observed stabilizer belongs only to estimator weights.
			output.result.currentSigma[index] = std::abs(output.result.idealCurrent[index] * factor) + settings.sigmaAbsolute;

        output.result.noiseSeed=settings.monteCarloSeed;
        output.result.noiseAmplitude.resize(output.result.voltage.size());
        for (std::size_t point=0;point<output.result.voltage.size();++point)
            output.result.noiseAmplitude[point]=source.objective.objective==JfmObjective::LogLegacy ? output.result.idealCurrent[point]*factor : output.result.currentSigma[point];
        for(auto point:conditionedPoints)output.result.noiseAmplitude[point]=0;
        const auto savedLimit=settings.savedSampleLimit>0 ? std::min(settings.monteCarloSamples,settings.savedSampleLimit) : settings.monteCarloSamples;
        constexpr std::size_t noisyBudget=16*1024*1024;
        const auto retainedCurves=settings.saveSamples ? std::min(static_cast<std::size_t>(savedLimit),noisyBudget/sizeof(double)/output.result.voltage.size()) : 0;
        output.result.noisyCurrent.reserve(retainedCurves*output.result.voltage.size());

        output.result.samples.resize(settings.monteCarloSamples);
        output.result.noisyCurrent.resize(retainedCurves*output.result.voltage.size());
        struct PreparedDraw { FitData data; ParameterArray start; };
        const auto pythonRoot=prefit.recomputeForMonteCarlo ? ResolveJFMPythonRoot(ApplicationConfig{}) : Path{};
        const auto prepareDraw=[&](const std::vector<double>& current) {
            if(context)context->ThrowIfCancellationRequested();
            JFMCharacteristicRecord synthetic;synthetic.info=characteristic.info;synthetic.info.prefit=prefit;
            auto data=CreateRef<JFMCharacteristicData>();data->voltage=output.result.voltage;
            if(characteristic.data->currentDensity.empty())data->current=current;else data->currentDensity=current;
            synthetic.data=std::move(data);
            if(prefit.recomputeForMonteCarlo) {
                const JFMPythonPrefitBridge bridge(pythonRoot);
                auto fresh=prefit.autoModelSelection?bridge.RunAuto(synthetic):bridge.Run(synthetic);
                if(!fresh)throw std::runtime_error(fresh.Error().technicalDetails);
                if(fresh->state.modelId!=fit.modelId)throw std::runtime_error("MC prefit selected a different model; this draw remains unavailable in the original parameter space.");
                synthetic.info.prefit=std::move(fresh->state);
            }
            if(context)context->ThrowIfCancellationRequested();
            PreparedDraw prepared{BuildFitData(synthetic,*synthetic.info.prefit,settings),ParametersFrom(synthetic.info.prefit->parameters)};
            if(const auto error=ValidateData(prepared.data);!error.empty())throw std::runtime_error(error);
            if(prepared.data.voltage.size()<model->parameters.size()+2)throw std::runtime_error("MC prefit window has too few points.");
            return prepared;
        };
        FitData generation;generation.objective=source.objective;generation.sigma.resize(source.voltage.size());
        std::vector<double> referenceCurrent(source.voltage.size());
        for(std::size_t i=0;i<output.result.voltage.size();++i) {
            const auto oldIndex=output.result.noisePointIndices.empty()?i:static_cast<std::size_t>(output.result.noisePointIndices[i]);
            if(oldIndex<source.voltage.size()){referenceCurrent[oldIndex]=output.result.idealCurrent[i];generation.sigma[oldIndex]=output.result.currentSigma[i];}
        }
        const auto runRange = [&](int begin, int end) {
        std::vector<double> noisyCurrent(output.result.idealCurrent.size());
		for (int run = begin; run < end; ++run)
		{
            if (context) context->ThrowIfCancellationRequested();
			for (std::size_t point = 0; point < output.result.idealCurrent.size(); ++point)
			{
                const double noiseAmplitude = output.result.noiseAmplitude[point];
				noisyCurrent[point] = output.result.idealCurrent[point] + lm::normal(settings.monteCarloSeed, static_cast<int>(firstSampleId.value_or(0)+run), output.result.noisePointIndices.empty()?static_cast<int>(point):output.result.noisePointIndices[point]) * noiseAmplitude;
				if (static_cast<std::size_t>(run)<retainedCurves) output.result.noisyCurrent[static_cast<std::size_t>(run)*output.result.voltage.size()+point] = noisyCurrent[point];
			}
            try {
            auto prepared=prepareDraw(noisyCurrent);
            const auto& noisyData=prepared.data;
            const SolverOutput solved = Solve(*model, noisyData, *characteristic.info.temperatureK, prepared.start, fitValues, freeMask, monteCarloSolverSettings, settings.fitMaxIterations, settings.monteCarloSeed, static_cast<int>(firstSampleId.value_or(0)+run), 0, context);
			const double finalChiSquared = FinalMonteCarloChiSquared(*model, source.voltage, referenceCurrent, *characteristic.info.temperatureK, solved.parameters, settings.monteCarloNoisePercent, generation);
			JFMMonteCarloSample sample;
			for (std::string_view name : model->parameters)
				sample.parameters.push_back(solved.parameters[IndexOf(name)]);
			sample.chiSquared = finalChiSquared;
			sample.reducedChiSquared = source.objective.objective == JfmObjective::LogLegacy ? finalChiSquared : finalChiSquared / std::max(1, output.result.freeParameterCount);
			sample.iterations = solved.result.iterations;
            sample.converged = sample.accepted = std::isfinite(finalChiSquared) && std::isfinite(solved.result.chi2_min);
            sample.solverConverged = sample.accepted && solved.result.converged;
            sample.flatDirections = solved.outcome.flat;
            sample.fitMethod = settings.fitMethod == "nm" ? "NM" : solved.outcome.fallback ? "LM→NM" : "LM";
            sample.lmStatus = solved.outcome.lm_status; sample.restartCount = solved.outcome.restartCount;
            sample.objectiveChiSquared = solved.result.chi2_min;
            sample.minimumStatus=static_cast<JFMMinimumStatus>(solved.outcome.minimumStatus);
            const auto branches = ObjectiveSummary(noisyData, characteristic);
            sample.linearPoints = branches.linearPoints; sample.logPoints = branches.logPoints;
            sample.stopReason = !sample.accepted ? "non_finite" : solved.result.stop_reason;
            output.result.samples[run] = std::move(sample);
            } catch(const JobCancelledException&) {throw;}
              catch(const std::exception& error) {
                auto& failed=output.result.samples[run];failed.parameters.assign(model->parameters.size(),std::numeric_limits<double>::quiet_NaN());
                failed.stopReason=std::string("prefit_failed: ")+error.what();failed.minimumStatus=JFMMinimumStatus::Failed;
                failed.chiSquared=failed.objectiveChiSquared=std::numeric_limits<double>::infinity();
            }
		}
        };
        const auto workStarted=std::chrono::steady_clock::now();
        const auto finishSamples=[&] {
            output.state.acceptedCount=0; output.state.convergedCount=0;
            for (const auto& sample:output.result.samples) {
                output.state.convergedCount+=sample.solverConverged ? 1 : 0;
                output.state.acceptedCount+=sample.accepted ? 1 : 0;
            }
            output.state.status="completed";
            output.result.uncertainty=CalculateJFMUncertainty(output.result);
            attachCurvesToResult();
        };
		std::string gpuMessage;
		if (settings.preferGpu && JFMGpuAvailable(&gpuMessage))
		{
			GpuMonteCarloRequest request;
			request.model_type = model->gpuType;
			request.voltages = output.result.voltage;
			request.true_current = output.result.idealCurrent;
			request.n_samples = settings.monteCarloSamples;
			request.noise_pct = settings.monteCarloNoisePercent;
			request.noise_seed = settings.monteCarloSeed;
            request.start_perturbation_pct = 0;
            request.noise_amplitude=output.result.noiseAmplitude;
            request.noise_point_indices=output.result.noisePointIndices;
            const auto referenceBegin=std::find(output.result.voltage.begin(),output.result.voltage.end(),source.voltage.front());
            request.reference_first=static_cast<int>(referenceBegin-output.result.voltage.begin());request.reference_count=static_cast<int>(source.voltage.size());
            request.prepare_sample=[&](const std::vector<double>& current) {
                if(referenceBegin==output.result.voltage.end() || request.reference_first+source.voltage.size()>output.result.voltage.size()
                    || !std::equal(source.voltage.begin(),source.voltage.end(),referenceBegin))throw std::runtime_error("Noncontiguous reference window requires CPU fitting.");
                auto prepared=prepareDraw(current);
                GpuPreparedSample sample;
                sample.layout=Layout(*model,*characteristic.info.temperatureK,prepared.start,fitValues,freeMask,settings,static_cast<int>(prepared.data.voltage.size()));
                sample.layout.objective=prepared.data.objective.objective;sample.layout.shift=prepared.data.objective.shift;
                sample.layout.sigma_rel=prepared.data.objective.sigma_rel;sample.layout.sigma_abs=prepared.data.objective.sigma_abs;sample.layout.switch_k=prepared.data.objective.switch_k;
                const auto begin=std::find(output.result.voltage.begin(),output.result.voltage.end(),prepared.data.voltage.front());
                sample.first_point=static_cast<int>(begin-output.result.voltage.begin());sample.point_count=static_cast<int>(prepared.data.voltage.size());
                if(begin==output.result.voltage.end() || sample.first_point+sample.point_count>output.result.voltage.size()
                    || !std::equal(prepared.data.voltage.begin(),prepared.data.voltage.end(),begin))throw std::runtime_error("Noncontiguous MC window requires CPU fitting.");
                return sample;
            };
			request.use_lm = settings.fitMethod == "lm";
            request.layout = Layout(*model, *characteristic.info.temperatureK, prefitValues, fitValues, freeMask, settings, static_cast<int>(output.result.voltage.size()));
            request.layout.objective = source.objective.objective; request.layout.shift = source.objective.shift;
            request.layout.sigma_rel = source.objective.sigma_rel; request.layout.sigma_abs = source.objective.sigma_abs;
            request.layout.switch_k = source.objective.switch_k; request.sigma = output.result.currentSigma;
			request.nm_config.max_iter = settings.fitMaxIterations;
            request.nm_config.recovery = monteCarloSolverSettings.recoveryStrategy == "single_start" ? JfmRecovery::SingleStart : monteCarloSolverSettings.recoveryStrategy == "local2_v1" ? JfmRecovery::Local2V1 : JfmRecovery::HybridV1;
			request.nm_config.reduced_chi2_tol = monteCarloSolverSettings.fitReducedChiSquaredTolerance;
            const auto plan = gpuPlanMonteCarlo(request);
            const int chunkSize = plan.chunk_size;
            if (context) context->LogInfo(plan.message);
            bool gpuFailed = chunkSize == 0;
            if (gpuFailed) output.state.warnings.push_back(plan.message + "; CPU fallback used.");
            const int calibrationSamples=0;
            const float totalWork=static_cast<float>(settings.monteCarloSamples);

            const auto writeGpu=[&](int offset,const GpuMonteCarloOutput& gpu) {
                if (gpu.results.size()!=static_cast<std::size_t>(request.n_samples))
                    throw std::runtime_error("CUDA returned an incomplete MC chunk.");
                const auto keep=std::min(gpu.noisy_current.size(),
                    retainedCurves>static_cast<std::size_t>(offset) ? (retainedCurves-offset)*output.result.voltage.size() : 0);
                if (keep) std::copy_n(gpu.noisy_current.begin(),keep,output.result.noisyCurrent.begin()+offset*output.result.voltage.size());
				for (std::size_t local=0;local<gpu.results.size();++local)
				{
					const auto& gpuSample=gpu.results[local];
                    JFMMonteCarloSample sample; sample.usedGpu=true;
					int freeIndex = 0;
					for (std::string_view name : model->parameters)
					{
						const std::size_t index = IndexOf(name);
						sample.parameters.push_back(freeMask[index] ? gpuSample.best_free_params[freeIndex++] : fitValues[index]);
					}
					sample.chiSquared = gpuSample.chi2_min;
					sample.reducedChiSquared = gpuSample.reduced_chi2_min;
					sample.iterations = gpuSample.iterations;
                    sample.converged = sample.accepted = gpuSample.converged != 0;
                    sample.solverConverged = sample.accepted && gpuSample.solver_converged != 0;
                    sample.flatDirections = gpuSample.flat_directions != 0;
                    sample.fitMethod = settings.fitMethod == "nm" ? "NM" : gpuSample.lm_fallback ? "LM→NM" : "LM";
                    sample.lmStatus = gpuSample.lm_status; sample.restartCount = gpuSample.restartCount;
                    sample.objectiveChiSquared = gpuSample.objective_chi2;
                    sample.minimumStatus=static_cast<JFMMinimumStatus>(gpuSample.minimumStatus);
                    sample.linearPoints = gpuSample.linear_points; sample.logPoints = gpuSample.log_points;
                    sample.stopReason = !sample.accepted ? "non_finite" : lm::stopReason(gpuSample.stop_status, sample.flatDirections);
                    output.result.samples[offset+local]=std::move(sample);
				}
            };
            if (!gpuFailed && settings.useCpuWithGpu && context && context->GetWorkerCount()>1 && settings.monteCarloSamples>1) {
                // Size the throughput probe for device occupancy, keeping work for the CPU.
                const int pilot=std::min({128*std::max(1,gpuQueryDevice().multiprocessors),chunkSize,std::max(1,settings.monteCarloSamples/4)});
                std::atomic_int next{pilot}, cpuDone{0}, gpuDone{0};
                const auto splitStarted=std::chrono::steady_clock::now();
                std::string failure;
                const auto claim=[&](int count) {
                    int begin=next.load();
                    while (begin<settings.monteCarloSamples && !next.compare_exchange_weak(begin,std::min(settings.monteCarloSamples,begin+count))) {}
                    return begin;
                };
                const auto work=[&](std::size_t worker) {
                    if (worker==0) {
                        int begin=0, count=pilot;
                        double rate=0;
                        while (begin<settings.monteCarloSamples) {
                            context->ThrowIfCancellationRequested();
                            request.n_samples=count; request.noisy_samples=static_cast<int>(std::min<std::size_t>(count,
                                retainedCurves>static_cast<std::size_t>(begin) ? retainedCurves-begin : 0));
                            request.sample_offset=static_cast<int>(firstSampleId.value_or(0))+begin;
                            const auto started=std::chrono::steady_clock::now();
                            auto gpu=gpuRunMonteCarlo(request);
                            context->ThrowIfCancellationRequested();
                            if (gpu.success) { writeGpu(begin,gpu); gpuDone+=count; }
                            else { failure=gpu.message; runRange(begin,begin+count); cpuDone+=count; break; }
                            const auto seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
                            rate=count/std::max(seconds,1e-6);
                            const auto elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-splitStarted).count();
                            const double cpuRate=cpuDone.load()/std::max(elapsed,1e-6);
                            const auto remaining=std::max(0,settings.monteCarloSamples-next.load());
                            const auto balanced=static_cast<int>(remaining*rate/std::max(1.,rate+cpuRate));
                            if (balanced<std::max(1,pilot/2)) break;
                            // Keep the device populated; cap the last claim by measured relative throughput.
                            count=std::min({chunkSize,balanced,std::max(pilot,static_cast<int>(rate*.2))});
                            begin=claim(count); count=std::min(count,settings.monteCarloSamples-begin);
                        }
                    }
                    const int begin=claim(8);
                    if (begin<settings.monteCarloSamples) {
                        const auto end=std::min(settings.monteCarloSamples,begin+8);
                        runRange(begin,end); cpuDone+=end-begin;
                    }
                };
                JobContext workersContext(
                    [&](float,float) { context->SetProgress(float(calibrationSamples+cpuDone.load()+gpuDone.load()),totalWork); },
                    {}, {}, {}, [&] { return context->IsCancellationRequested(); },
                    [&](const Ref<IJob>& job,JobPriority priority) { return context->SubmitJob(job,priority); },
                    [&](JobId id) { return context->WaitForJob(id); },context->GetWorkerCount(),context->GetStopToken());
                (void)ParallelFor(workersContext,1+(settings.monteCarloSamples+7)/8,work);
                context->ThrowIfCancellationRequested();
                if (!failure.empty()) output.state.warnings.push_back(failure+"; failed CUDA range retried on CPU.");
                output.state.backend=gpuDone>0 ? "cpu+cuda" : "cpu";
                output.state.totalMilliseconds=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-workStarted).count();
                context->LogInfo("MC split CPU="+std::to_string(cpuDone.load())+" CUDA="+std::to_string(gpuDone.load()));
                finishSamples(); return output;
            }

            // Global sample indices preserve streams at every chunk size.

            for (int offset=0;!gpuFailed && offset<settings.monteCarloSamples;offset+=request.n_samples) {
            if (context) context->ThrowIfCancellationRequested();
            request.n_samples=std::min(chunkSize,settings.monteCarloSamples-offset);
            request.noisy_samples=static_cast<int>(std::min(static_cast<std::size_t>(request.n_samples),
                retainedCurves > static_cast<std::size_t>(offset) ? retainedCurves-offset : 0));
            request.sample_offset=static_cast<int>(firstSampleId.value_or(0))+offset;
            GpuMonteCarloOutput gpu = gpuRunMonteCarlo(request);
            if (context) context->ThrowIfCancellationRequested();
			if (!gpu.success)
				{ output.state.warnings.push_back(gpu.message + "; CPU fallback used."); gpuFailed=true; break; }
			else
			{
				output.state.backend = "cuda";
				output.state.totalMilliseconds += gpu.total_ms;
                writeGpu(offset,gpu);
            }
                if (context) context->SetProgress(static_cast<float>(calibrationSamples) + static_cast<float>(offset+request.n_samples), totalWork);
            }
            if (!gpuFailed) {
                if (context) context->ThrowIfCancellationRequested();
                finishSamples(); return output;
            }
            output.result.samples.assign(settings.monteCarloSamples,{}); output.result.noisyCurrent.assign(retainedCurves*output.result.voltage.size(),0.);
            output.state.acceptedCount=0; output.state.convergedCount=0;
		}
		else if (settings.preferGpu && !gpuMessage.empty())
		{
			output.state.warnings.push_back(gpuMessage + "; CPU fallback used.");
		}

        output.state.backend="cpu";
        constexpr int chunkSize=8;
        const auto chunks=(settings.monteCarloSamples+chunkSize-1)/chunkSize;
        const auto runChunk=[&](std::size_t chunk) { runRange(static_cast<int>(chunk)*chunkSize,std::min(settings.monteCarloSamples,static_cast<int>(chunk+1)*chunkSize)); };
        if (context) {
            (void)ParallelFor(*context,chunks,runChunk);
            context->ThrowIfCancellationRequested();
        } else for (int chunk=0;chunk<chunks;++chunk) runChunk(chunk);
        output.state.totalMilliseconds=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-workStarted).count();
        finishSamples();
		return output;
	}
Result<JFMMonteCarloComputation> RunJFMMonteCarloChunk(const JFMCharacteristicRecord& characteristic,
        const JFMPrefitState& prefit, const JFMFitState& fit, const JFMFitMonteCarloSettings& settings,
        std::uint64_t firstSampleId, int count, JobContext* context) {
        if (settings.monteCarloSamples < 1 || count < 1 || firstSampleId > static_cast<std::uint64_t>(std::max(0,settings.monteCarloSamples))
            || static_cast<std::uint64_t>(count) > static_cast<std::uint64_t>(settings.monteCarloSamples)-firstSampleId)
            return MakeError("Chunk is outside the requested population.");
        auto chunk=settings;chunk.monteCarloSamples=count;
        return RunJFMMonteCarlo(characteristic,prefit,fit,chunk,context,firstSampleId);
    }
} // namespace SST::Prototypes::JFM
