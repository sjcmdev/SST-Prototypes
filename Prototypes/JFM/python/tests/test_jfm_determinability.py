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


def test_boundary_nuisance_lr_and_generation_recipe_match_native_adapter():
    native = pytest.importorskip("sst_jfm")
    from jfm_prefit.current_models import evaluate_current
    model = "SD-RsRsh-alpha-Rsh2"
    parameters = dict(I0=1e-10, A=1.5, Rs=10., Rsh=1e15, alpha=2., Rsh2=1e5)
    voltage = np.linspace(.11, .8, 70)
    current = np.ascontiguousarray(evaluate_current(voltage, 300., model, parameters))
    current *= 1 + .001 * np.sin(np.arange(voltage.size) * 1.7)
    settings = native.FitSettings()
    settings.prefer_gpu = False
    settings.objective = "signed_sigma"
    settings.recovery = "hybrid_v1"
    settings.samples = 3
    settings.save_samples = False
    result = native.fit_native(voltage, current, 300., model, parameters, settings)
    diagnostic = result.fit.determinability.parameters["alpha"]
    assert diagnostic.classification == native.ParameterClass.determined, (diagnostic.reason, result.fit.stop_reason)
    assert diagnostic.profiled and diagnostic.nuisance_boundary
    assert diagnostic.confidence == 61 / 64
    assert diagnostic.delta_chi_squared == 6.6348966010212145
    assert diagnostic.profile_interval68 and diagnostic.profile_interval95
    mc = result.monte_carlo
    assert mc.sample_count == 3
    np.testing.assert_array_equal(mc.current_sigma, np.abs(mc.ideal_current) * .01)
    alpha = mc.uncertainty[mc.parameter_names.index("alpha")]
    assert alpha.profile_likelihood and alpha.draws == 3
    if alpha.interval68 is not None:
        assert alpha.interval68 == diagnostic.profile_interval68
        assert alpha.interval95 == diagnostic.profile_interval95
    legacy = native.fit(dict(voltage_V=voltage, current_A=current, temperature_K=300.,
                             model_id=model, parameters=dict(I0_A=1e-10, ideality_factor=1.5, Rs_ohm=10.,
                                                            Rsh_ohm=1e15, alpha=2., Rsh2_V_pow_alpha_per_A=1e5), objective_mode="signed_sigma",
                             recovery_strategy="hybrid_v1", samples=3, save_samples=False))
    assert legacy["ok"], legacy
    old_alpha = legacy["uncertainty"][mc.parameter_names.index("alpha")]
    assert old_alpha["profile_likelihood"] == alpha.profile_likelihood
    assert old_alpha["interval68"] == alpha.interval68
    assert old_alpha["interval95"] == alpha.interval95
