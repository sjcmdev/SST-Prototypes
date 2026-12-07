from pathlib import Path
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import numpy as np
import pytest
from jfm_prefit.current_models import _current_jacobian, evaluate_current
from jfm_prefit.model_registry import MODEL_REGISTRY


@pytest.mark.parametrize("model", MODEL_REGISTRY)
def test_analytic_jacobian_matches_central_difference(model):
    names = MODEL_REGISTRY[model].parameter_names
    parameters = {name: {"I0": 2.e-10, "A": 1.6, "Rs": 12., "Rsh": 2.e5,
                        "alpha": 2.3, "Rsh2": 3.e5, "I_ph": 1.e-5}[name] for name in names}
    voltage = np.linspace(.08, .55, 33)
    actual = _current_jacobian(voltage, 247., parameters, names)
    for index, name in enumerate(names):
        step = parameters[name] * 1.e-4
        low, high = dict(parameters), dict(parameters)
        low[name] -= step; high[name] += step
        expected = (evaluate_current(voltage, 247., model, high) - evaluate_current(voltage, 247., model, low)) / (2*step)
        np.testing.assert_allclose(actual[:, index], expected, rtol=2.e-5, atol=max(np.max(np.abs(expected))*1.e-7, 1.e-20))
