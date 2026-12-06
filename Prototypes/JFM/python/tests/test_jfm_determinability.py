"""Typed command/job fit diagnostic; no serialized C++/Python handoff."""
import numpy as np
import pytest


def test_typed_parameter_classification_and_legacy_refit_reason():
    native = pytest.importorskip("sst_jfm")
    voltage = np.linspace(.1, .6, 51)
    parameters = dict(I0=1e-10, A=1.5)
    current = parameters["I0"] * np.exp(voltage / (parameters["A"] * 8.617333262145e-5 * 300))
    current *= 1 + .002 * np.sin(np.arange(voltage.size) * 1.7)
    settings = native.FitSettings()
    settings.prefer_gpu = False
    settings.objective = "signed_sigma"
    settings.samples = 0
    settings.save_samples = False
    fit = native.fit_native(voltage, current, 300., "SD-0", parameters, settings).fit
    assert fit.accepted
    assert fit.minimum_status == native.MinimumStatus.passed, (fit.stop_reason, fit.chi_squared)
    assert fit.determinability.parameter_names == ["I0", "A"]
    assert len(fit.determinability.singular_values) == 2
    for diagnostic in fit.determinability.parameters.values():
        assert isinstance(diagnostic, native.ParameterDeterminability)
        assert diagnostic.classification == native.ParameterClass.determined
        assert diagnostic.relative_crb > 0
    settings.objective = "log_legacy"
    legacy = native.fit_native(voltage, current, 300., "SD-0", parameters, settings).fit
    for diagnostic in legacy.determinability.parameters.values():
        assert diagnostic.classification == native.ParameterClass.fit_unreliable
        assert "signed_sigma" in diagnostic.reason
