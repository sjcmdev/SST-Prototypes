"""Formula authoring uses the same Core command history and worker as the panel."""
import gc
import numpy as np
import pytest
import sst_jfm as native


def editor():
    e = native.RuntimeEditor()
    d = native.RuntimeDraft()
    d.text = 'V / R - Iph'
    d.parameters = [
        native.runtime_parameter(10, 'R', 'ohm', 450., 10., 10000., True),
        native.runtime_parameter(20, 'Iph', 'A', .0011, -1., 1., True),
    ]
    d.sigma_A, d.samples = 1e-5, 32
    voltage = np.linspace(-.2, .6, 41)
    e.set_curve(voltage, voltage / 500. - .001, 300.)
    e.edit(d)
    return e


def test_worker_preview_units_fit_mc_and_immutable_array_owner():
    e = editor()
    compilation = e.wait()
    assert compilation.diagnostic is None
    preview = compilation.preview
    np.testing.assert_allclose(preview.current, preview.voltage / 450. - .0011)
    assert not preview.current.flags.writeable
    result = e.submit(True).wait()
    np.testing.assert_allclose(result.fit.parameters, [500., .001], rtol=1e-7)
    assert result.monte_carlo.sample_count == 32
    current = preview.current
    del preview, compilation, e
    gc.collect()
    assert current.size == 41 and np.isfinite(current).all()


def test_invalid_text_keeps_last_valid_and_core_undo_redo():
    e = editor()
    valid = e.wait()
    d = e.draft
    d.text = 'V / )'
    e.edit(d)
    bad = e.wait()
    assert bad.diagnostic.begin == 4
    assert bad.preview.revision == valid.preview.revision
    with pytest.raises(native.RuntimeModelError):
        e.submit(False)
    e.undo()
    restored = e.wait()
    assert restored.diagnostic is None
    assert restored.semantic_hash == valid.semantic_hash
    e.redo()
    assert e.wait().diagnostic is not None


def test_coupled_block_formula_and_units_failure_are_typed():
    e = native.RuntimeEditor()
    d = e.draft
    definition = native.runtime_coupled_definition()
    d.parameters = definition.parameters
    d.text = native.runtime_print_formula(definition)
    e.edit(d)
    assert e.wait().diagnostic is None
    d.text = 'V + 1[A]'
    e.edit(d)
    assert e.wait().diagnostic is not None


def test_typed_ir_is_authoritative_without_reparsing_the_text_view():
    e = native.RuntimeEditor()
    d = e.draft
    definition = native.runtime_coupled_definition()
    d.parameters, d.authored_ir = definition.parameters, definition
    d.text = 'not a formula: the typed graph is authoritative'
    e.edit(d)
    result = e.wait()
    assert result.diagnostic is None
    assert 'coupled(' in e.draft.text
    d = e.draft
    d.authored_ir = None
    e.edit(d)
    assert e.wait().semantic_hash == result.semantic_hash
