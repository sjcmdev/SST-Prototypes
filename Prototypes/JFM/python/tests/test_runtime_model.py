"""Typed runtime operations run through the product Core command/job adapter."""
import gc
import numpy as np
import pytest
import sst_jfm as native

def request(samples=0):
    definition = native.runtime_jfm_definition(4)  # Drobiazg SD0Iph, unchanged.
    parameters = definition.parameters
    for p in parameters:
        p.free = p.name == 'Iph'
    definition.parameters = parameters
    model = native.runtime_compile('signed-light', 9, definition)
    voltage = np.linspace(-.2, .7, 31)
    current = parameters[0].value*np.exp(voltage/(parameters[1].value*8.617333262145179e-5*300))-.027
    data = native.RuntimeData.from_arrays(
        np.column_stack((voltage, np.full(voltage.size, 300.))).ravel(),
        current, np.full(voltage.size, .0001))
    r = native.RuntimeFitRequest()
    r.model, r.data, r.run_id = model, data, 'python-run'
    r.starts = np.array([p.value for p in parameters])
    r.samples = samples
    return r


def test_typed_runtime_fit_mc_and_array_lifetime():
    job = native.runtime_submit_native(request(96))
    result = job.wait()
    assert job.job_id > 0
    assert result.fit.revision == 9
    assert result.fit.acceptance.quality == native.RuntimeQuality.accepted
    assert result.fit.acceptance.solver_status == native.RuntimeSolverStatus.stationary
    assert result.fit.parameters[-1] == pytest.approx(.027, abs=1e-10)
    assert result.monte_carlo.sample_count == 96
    assert len(result.monte_carlo.uncertainty) == 3
    assert result.monte_carlo.noisy_current(0).shape == (31,)
    values = result.fit.parameters
    assert isinstance(values, np.ndarray)
    assert not values.flags.writeable
    del result, job
    gc.collect()
    assert values[-1] == pytest.approx(.027, abs=1e-10)


def test_runtime_typed_failure_and_no_silent_sigma_floor():
    r = request()
    r.data = native.RuntimeData.from_arrays(np.zeros(62), np.zeros(31), np.zeros(31))
    with pytest.raises(native.RuntimeModelError) as error:
        native.runtime_submit_native(r).wait()
    assert isinstance(error.value.code, int)


def test_runtime_compile_invalid_bounds():
    d = native.runtime_coupled_definition()
    parameters = d.parameters
    parameters[0].lower = 1.
    parameters[0].upper = -1.
    d.parameters = parameters
    with pytest.raises(native.RuntimeModelError):
        native.runtime_compile('invalid', 1, d)


def test_starts_array_survives_request_mutation():
    r = request()
    starts = r.starts
    original = starts.copy()
    r.starts = np.zeros_like(starts)
    np.testing.assert_array_equal(starts, original)


def test_gpu_typed_job_parity_provenance_and_fallback():
    r = request(96)
    cpu = native.runtime_submit_native(r).wait()
    r.prefer_gpu = True
    r.force_gpu = True
    gpu = native.runtime_submit_native(r).wait()
    assert gpu.fit.backend == 'nvrtc-fp64-v1', gpu.fit.fallback_reason
    np.testing.assert_allclose(gpu.fit.parameters, cpu.fit.parameters, rtol=1e-10, atol=1e-12)
    np.testing.assert_allclose(gpu.monte_carlo.parameters, cpu.monte_carlo.parameters, rtol=1e-9, atol=1e-12)
    assert gpu.fit.revision == cpu.fit.revision == 9
    assert gpu.monte_carlo.sample(0).used_gpu
    assert gpu.fit.gpu_compile_ms >= 0 and gpu.fit.gpu_run_ms > 0
    r.iterations, r.samples = 1001, 0
    fallback = native.runtime_submit_native(r).wait()
    assert fallback.fit.backend == 'cpu-vm'
    assert 'watchdog budget' in fallback.fit.fallback_reason
