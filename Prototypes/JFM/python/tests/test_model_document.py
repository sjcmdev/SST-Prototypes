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


def test_node_edit_uses_shared_ir_gestures_and_layout_without_revision():
    e = editor()
    initial = e.wait()
    edit = native.RuntimeNodeEdit()
    edit.unit = e.draft.parameters[1].signature.unit
    edit.op = native.RuntimeOp.subtract
    e.edit_node(edit)
    incomplete = e.wait()
    assert incomplete.diagnostic.pin == 0
    assert incomplete.preview.revision == initial.preview.revision
    target = e.draft.authored_ir.nodes[-1].id
    divide = next(n.id for n in e.draft.ir.nodes if n.op == native.RuntimeOp.divide)
    old_output = next(n for n in e.draft.ir.nodes if n.id == e.draft.ir.output)
    edit.action, edit.node = native.RuntimeNodeAction.connect, target
    edit.source = divide
    gesture = e.next_gesture()
    e.edit_node(edit, gesture)
    edit.pin, edit.source = 1, old_output.operands[1]
    e.edit_node(edit, gesture)
    assert e.wait().diagnostic is None
    edit.action = native.RuntimeNodeAction.output
    e.edit_node(edit)
    compiled = e.wait()
    assert compiled.semantic_hash == initial.semantic_hash
    revision = e.draft.revision
    e.move_node(target, 45., 80., True)
    assert e.wait().semantic_hash == compiled.semantic_hash
    assert e.draft.revision == revision
    assert e.draft.layout[-1].collapsed
    e.undo()
    assert not e.draft.layout
    edit.action, edit.pin, edit.source = native.RuntimeNodeAction.connect, 0, target
    with pytest.raises(native.RuntimeModelError):
        e.edit_node(edit)
    assert e.draft.revision == revision
    result = e.submit(False).wait()
    assert result.fit.revision == revision
    np.testing.assert_allclose(result.fit.parameters, [500., .001], rtol=1e-7)


def test_node_layout_rejects_nonfinite_positions():
    e = editor()
    e.wait()
    with pytest.raises(native.RuntimeModelError):
        e.move_node(e.draft.ir.output, float('nan'), 0.)
