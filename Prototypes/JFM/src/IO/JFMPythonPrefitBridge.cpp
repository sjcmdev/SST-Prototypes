#include "Core/dspch.hpp"
#include "ScientificRuntime/Python/PythonGilScope.hpp"

#include "IO/JFMPythonPrefitBridge.hpp"

#include "IO/JFMPythonRuntime.hpp"
#include "ScientificRuntime/Python/PythonApi.hpp"
#include "ScientificRuntime/Python/PythonBridgeBuildConfig.hpp"

#if DS_PYTHON_CAPI_AVAILABLE
#include "ScientificRuntime/Python/PythonInterpreter.hpp"

#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>

#include <mutex>
#endif

namespace SST::Prototypes::JFM
{
	namespace
	{
		StructuredError makePrefitError(std::string details)
		{
			return StructuredError{
				ErrorCategory::Python,
				Severity::Error,
				"JFM prefit failed.",
				std::move(details),
				"Check the characteristic data, temperature, and embedded Python environment.",
				"JFMPythonPrefitBridge",
				"jfm.python_prefit"};
		}

#if DS_PYTHON_CAPI_AVAILABLE
		namespace nb = nanobind;


        using Array = nb::ndarray<nb::numpy, const double, nb::ndim<1>, nb::c_contig>;

        nb::object inputArray(const std::vector<double>& values, Ref<const JFMCharacteristicData> data) {
            auto* held = new Ref<const JFMCharacteristicData>(std::move(data));
            nb::capsule owner(held, [](void* p) noexcept { delete static_cast<Ref<const JFMCharacteristicData>*>(p); });
            return nb::cast(Array(values.data(), {values.size()}, owner));
        }

        std::vector<double> outputArray(nb::handle value) {
            const auto array = nb::cast<Array>(value);
            return {array.data(), array.data() + array.size()};
        }

        Result<JFMPrefitBridgeResult> runWithPython(const Path& pythonRoot,
            const JFMCharacteristicRecord& characteristic, bool automatic = false,
            const JFMAutoPrefitSettings& autoPrefit = {}) {
            if (!characteristic.data || characteristic.data->voltage.empty())
                return makePrefitError("Raw characteristic arrays are unavailable.");
            if (!characteristic.info.temperatureK)
                return makePrefitError("Characteristic temperature is missing.");
            if (!ConfigureJFMPythonPaths(pythonRoot))
                return makePrefitError("Could not configure Python paths for " + pythonRoot.Utf8());
            // Prefit may be the first Python call; ndarray needs initialized nanobind internals.
            (void)nb::module_::import_("sst_jfm");
            const JFMPrefitState requested = characteristic.info.prefit.value_or(JFMPrefitState{});
            const bool density = !characteristic.data->currentDensity.empty();
            const auto& current = density ? characteristic.data->currentDensity : characteristic.data->current;
            if (current.size() != characteristic.data->voltage.size())
                return makePrefitError("Voltage and current arrays have different lengths.");
            nb::dict options, rangeOptions;
            if (!automatic && requested.manualLowerVoltage && requested.manualUpperVoltage) {
                rangeOptions["manual_lower_voltage"] = *requested.manualLowerVoltage;
                rangeOptions["manual_upper_voltage"] = *requested.manualUpperVoltage;
                options["range_options"] = rangeOptions;
            }
            if (automatic) {
                // Field names mirror jfm_prefit.types.ResidualOptions (local_window_*).
                nb::dict residualOptions;
                residualOptions["local_window_fraction"] = autoPrefit.residualWindowFraction;
                residualOptions["local_window_min"] = autoPrefit.residualWindowMinPoints;
                residualOptions["local_window_max"] = autoPrefit.residualWindowMaxPoints;
                options["residual"] = residualOptions;
            }
            const auto voltage = inputArray(characteristic.data->voltage, characteristic.data);
            const auto amps = inputArray(current, characteristic.data);
            const auto adapter = nb::module_::import_("jfm_prefit.cpp_adapter");
            const auto value = automatic
                ? adapter.attr("auto_prefit_characteristic_native")(voltage, amps, *characteristic.info.temperatureK, density ? "A/cm2" : "A", options)
                : adapter.attr("prefit_characteristic_native")(voltage, amps, *characteristic.info.temperatureK,
                    requested.modelId, requested.modelId.find("I_ph") != std::string::npos ? "light" : "dark", density ? "A/cm2" : "A", options);
            const auto result = value.attr("result");
            const auto selected = automatic ? nb::object(result.attr("selected")) : nb::object(result);
            if (selected.is_none()) return makePrefitError(nb::cast<std::string>(result.attr("selection_reason")));
            JFMPrefitBridgeResult output;
            output.state.modelId = nb::cast<std::string>(selected.attr("model_id"));
            output.state.autoModelSelection = automatic;
            // MC draws reuse this window and start by default: paired closure test mcfixed1 (2026-12-07) showed identical classes and coverage within noise, ~3x faster.
            output.state.recomputeForMonteCarlo = false;
            if (!automatic) {
                output.state.manualLowerVoltage = requested.manualLowerVoltage;
                output.state.manualUpperVoltage = requested.manualUpperVoltage;
            }
            output.state.warnings = nb::cast<std::vector<std::string>>(value.attr("warnings"));
            output.curve.voltage = outputArray(value.attr("sample").attr("voltage"));
            output.curve.current = outputArray(value.attr("prefit_current"));
            const auto window = automatic ? nb::object(selected.attr("fit_range"))
                : nb::object(selected.attr("fit_range").attr("fit_range"));
            const auto lo = nb::cast<std::size_t>(window.attr("lo"));
            const auto hi = nb::cast<std::size_t>(window.attr("hi"));
            if (lo >= hi || hi > output.curve.voltage.size() || output.curve.voltage.size() != output.curve.current.size())
                return makePrefitError("Python adapter returned an invalid prefit range/curve.");
            output.state.fitRange = {lo, hi, output.curve.voltage[lo], output.curve.voltage[hi-1], nb::cast<std::string>(window.attr("reason"))};
            for (auto [name, estimate] : nb::cast<nb::dict>(selected.attr("parameters"))) {
                JFMParameterEstimate p;
                p.value = nb::cast<double>(estimate.attr("value"));
                const auto stderrValue = estimate.attr("stderr");
                if (!stderrValue.is_none()) p.standardError = nb::cast<double>(stderrValue);
                p.source = nb::cast<std::string>(estimate.attr("source"));
                if (!automatic) p.warnings = nb::cast<std::vector<std::string>>(estimate.attr("warnings"));
                output.state.parameters[nb::cast<std::string>(name)] = std::move(p);
            }
            return output;
        }

#endif
	}

	JFMPythonPrefitBridge::JFMPythonPrefitBridge(Path pythonRoot)
		: m_PythonRoot(std::move(pythonRoot))
	{
	}

	Result<JFMPrefitBridgeResult> JFMPythonPrefitBridge::Run(const JFMCharacteristicRecord &characteristic) const
	{
#if DS_PYTHON_CAPI_AVAILABLE
		if (m_PythonRoot.Empty() || !FileSystem::Exists(m_PythonRoot.Native()))
			return makePrefitError("Python root was not found: " + m_PythonRoot.Utf8());
		if (!PythonInterpreter::IsRuntimeInitialized())
			return makePrefitError("Embedded Python runtime is not initialized.");
        PythonGilAcquireScope gil;
        if (!gil.IsActive())
			return makePrefitError("Python GIL is not held by the current prefit job.");
		try
		{
			return runWithPython(m_PythonRoot, characteristic);
		}
		catch (const nb::python_error &error)
		{
			return makePrefitError(error.what());
		}
		catch (const std::exception &error)
		{
			return makePrefitError(error.what());
		}
#else
		(void)characteristic;
		return makePrefitError("Embedded Python is unavailable in this build.");
#endif
	}

	Result<JFMPrefitBridgeResult> JFMPythonPrefitBridge::RunAuto(const JFMCharacteristicRecord &characteristic, const JFMAutoPrefitSettings &autoPrefit) const
	{
#if DS_PYTHON_CAPI_AVAILABLE
		if (m_PythonRoot.Empty() || !FileSystem::Exists(m_PythonRoot.Native()))
			return makePrefitError("Python root was not found: " + m_PythonRoot.Utf8());
		if (!PythonInterpreter::IsRuntimeInitialized())
			return makePrefitError("Embedded Python runtime is not initialized.");
        PythonGilAcquireScope gil;
        if (!gil.IsActive())
			return makePrefitError("Python GIL is not held by the current prefit job.");
		try
		{
			return runWithPython(m_PythonRoot, characteristic, true, autoPrefit);
		}
		catch (const nb::python_error &error)
		{
			return makePrefitError(error.what());
		}
		catch (const std::exception &error)
		{
			return makePrefitError(error.what());
		}
#else
		(void)characteristic;
		return makePrefitError("Embedded Python is unavailable in this build.");
#endif
	}
}
