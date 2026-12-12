"""plapi1: real document publication, objects, Undo/Redo and replay."""
from sst_plotlab import WorksheetSession
from sst_plotlab.worksheet import plot
from sst_plotlab import Graph, Layer, Curve, Axis, Legend, PlotLabError
from sst_plotlab.worksheet import namespace
from pathlib import Path
import os
import numpy as np

session = WorksheetSession()
project = session.project
iv = project.sheets.new("I-V")
x = iv.add_column("V", [1., 2., 3.], units="V", role="X")
y = iv.add_column("300 K", [2., 4., 6.], units="A", role="Y")
graph = plot(x, y)
layer_id = project._native.ids(5, graph.id)[0]
curve_id = project._native.ids(6, layer_id)[0]

def state():
    # File-format snapshot is only the test oracle at the Python binding edge.
    objects = session.command({"action": "snapshot"})["result"]["objects"]
    return [{k: v for k, v in o.items() if k != "revision"} for o in objects]

before = state()
depth = project._native.undo_depth
result = project.run(f"""
from sst_plotlab import WorksheetSession
s = WorksheetSession(active=True)
assert s.edit_plot({layer_id}, {{'action': 'axis', 'side': 'left', 'axis': {{'title': {{'text': 'Current density'}}}}}})['ok']
assert s.edit_plot({layer_id}, {{'action': 'style', 'series_ids': [{curve_id}], 'style': {{'color': [1., 0., 0., 1.]}}}})['ok']
""")
assert result.ok, result
after = state()
assert before != after, "plot_edit changes were lost on worker publication"
assert project._native.undo_depth == depth + 1
project.undo()
assert state() == before
project.redo()
assert state() == after
print("plapi1 raw publication regression passed", flush=True)

result = project.run(f"""
from sst_plotlab import WorksheetSession
s = WorksheetSession(active=True)
assert s.edit_plot({layer_id}, {{'action': 'axis', 'side': 'left', 'axis': {{'unit': 'mA'}}}})['ok']
s._session.undo()
""")
assert result.ok, result
assert state() == after, "native Undo bypassed script recording"
project.undo()
assert state() == after
project.redo()
assert state() == after

# The object contract must also be available to embedded scripts.
assert type(graph).__name__ == "Graph"
assert project.graphs[0].layers[0].curves["300 K"].id == curve_id
assert graph.layers[0].y.title == "Current density"
assert isinstance(graph, Graph) and isinstance(graph.layers[0], Layer)
assert isinstance(graph.layers[0].curves[0], Curve)
assert isinstance(graph.layers[0].x, Axis) and isinstance(graph.layers[0].legend, Legend)
assert namespace(project)["graphs"][0].id == graph.id

def edit_and_undo(source):
    before = state()
    depth = project._native.undo_depth
    result = project.run(source)
    assert result.ok, result
    after = state()
    assert before != after, source
    assert project._native.undo_depth == depth + 1, source
    project.undo()
    assert state() == before, source
    project.redo()
    assert state() == after, source

for source in (
    "graphs[0].layers[0].x.title = 'Voltage'",
    "graphs[0].layers[0].x.unit = 'mV'",
    "graphs[0].layers[0].x.scale = 'log10'",
    "graphs[0].layers[0].x.range = (1, 10)",
    "graphs[0].layers[0].x.ticks = (1, 2, 5, 10)",
    "graphs[0].layers[0].curves[0].color = '#d62728'",
    "graphs[0].layers[0].curves[0].line = 'dashed'",
    "graphs[0].layers[0].curves[0].symbol = 'square'",
    "graphs[0].layers[0].curves[0].connect = 'step_horizontal_center'",
    "graphs[0].layers[0].curves[0].visible = False",
    "graphs[0].layers[0].curves[0].name = 'Measured'",
    "graphs[0].layers[0].curves[0].kind = 'scatter'",
    "graphs[0].layers[0].legend.visible = False",
    "graphs[0].layers[0].legend.position = 'bottom_left'",
    "graphs[0].layers[0].legend.text = 'Data'",
    "graphs[0].layers[0].legend.reverse = True",
    "graphs[0].layers[0].legend.horizontal = True",
    "graphs[0].width_mm = 120; graphs[0].height_mm = 90",
    "graphs[0].layers.new('Overlay')",
    "graphs[0].layers.new('Top', axes='top_x')",
    "graphs[0].layers.new('Offset', axes='offset_left_y')",
    "graphs[0].layers[0].toggle_axis('top')",
):
    edit_and_undo(source)

layer = graph.layers[0]
curve = layer.curves[0]
assert layer.x.title == "Voltage" and layer.x.unit == "mV"
assert layer.x.scale == "log10" and layer.x.range == (1., 10.)
assert layer.x.ticks == (1., 2., 5., 10.)
assert curve.line == "dashed" and curve.kind == "scatter" and curve.connect == "step_horizontal_center"
assert layer.legend.reverse and layer.legend.horizontal
assert not curve.visible and curve.name == "Measured"
assert not layer.legend.visible and layer.legend.position == "bottom_left" and layer.legend.text == "Data"
curve.color = "red"
np.testing.assert_allclose(curve.color, [1, 0, 0, 1])
curve.color = (0., .5, 1., .25)
np.testing.assert_allclose(curve.color, [0., .5, 1., .25])
for bad in ("invalid-colour", (0, 256, 0, 1), (0, 0, float("nan"), 1)):
    before = state()
    try:
        curve.color = bad
    except PlotLabError as error:
        assert error.code
    else:
        raise AssertionError("Invalid colour accepted")
    assert state() == before

curve.visible = True
edit_and_undo("graphs[0].layers[1].curves.add(sheet['V'], sheet['300 K'], name='Model', kind='line')")
assert graph.layers[1].curves["Model"].kind == "line"
edit_and_undo("graphs[0].layers[1].curves['Model'].remove()")
edit_and_undo("graphs[0].layers[1].remove()")

# Duplicate names must fail, both for curves in one layer and for project graphs.
duplicate = layer.curves.add(x, y, name=curve.name)
try:
    layer.curves[curve.name]
except PlotLabError as error:
    assert "Ambiguous" in str(error) and error.code
else:
    raise AssertionError("Duplicate curve name selected the first match")
duplicate.remove()
another = plot(x, y)
another.name = graph.name
try:
    project.graphs[graph.name]
except PlotLabError as error:
    assert "Ambiguous" in str(error)
else:
    raise AssertionError("Duplicate graph name selected the first match")
another.remove()

other_project = WorksheetSession().project
foreign_sheet = other_project.sheets.new("Foreign")
foreign_x = foreign_sheet.add_column("X", [1, 2, 3])
try:
    layer.curves.add(foreign_x, y)
except PlotLabError as error:
    assert error.code == "plot.object.project"
else:
    raise AssertionError("Cross-project curve accepted")

# Completion uses types for plot() without running user code.
assert any(c['insert'] == 'layers' for c in session.complete("g = plot(sheet['V'], sheet['300 K'])\ng."))
assert any(c['insert'] == 'title' for c in session.complete("g = plot(sheet['V'], sheet['300 K'])\ng.layers[0].y."))
assert any(c['insert'] == 'color' for c in session.complete("graphs[0].layers[0].curves[0]."))

# Five executable examples from pyapi1; tags/per= remains the later job.
examples = project.sheets.new("Examples")
examples.add_column("V", [-2., -1., 0., 1., 2.], units="V", role="X")
examples.add_column("I", [-4., -2., 0., 2., 4.], units="A", role="Y")
example_scripts = [
    "iv = sheets['Examples']; iv['J'] = iv['I'] / 0.105; iv['J'].units = 'A/cm²'",
    "iv = sheets['Examples']; iv['I'].mask[iv['V'] < -1] = True; iv['J'].set_values('I / 0.105')",
    "iv = sheets['Examples']; g = plot(iv['V'], iv['J']); g.name = 'Example'; g.layers[0].y.title = 'Current density'; g.layers[0].curves[0].name = '300 K'",
    "g = graphs['Example']; g.layers[0].curves['300 K'].color = '#d62728'; g.layers[0].legend.visible = True",
    "iv = sheets['Examples']; fit = iv.analysis.fit('linear', x=iv['V'], y=iv['J']); assert not project._native.analysis_wait(fit.id, False)['result'].items[0]['arrays_included']; fit.accept()",
]
for script in example_scripts:
    result = project.run(script)
    assert result.ok, result
np.testing.assert_allclose(examples["J"], np.asarray(examples["I"]) / .105)
assert examples["J"].units == "A/cm²"

# NumPy and a user model publish through ordinary editable columns.
def model(x):
    return 3 * x + 1
examples["Model"] = model(np.asarray(examples["V"]))
model_curve = project.graphs["Example"].layers[0].curves.add(examples["V"], examples["Model"], name="Own model")
assert isinstance(model_curve, Curve)
examples["Model"][0] = 42
assert examples["Model"][0] == 42

destination = Path(os.environ["PLOTINT1_RUN"]) / "object-export.svg"
destination.unlink(missing_ok=True)
graph.export(destination)
assert "<svg" in destination.read_text(encoding="utf-8")
original = destination.read_bytes()
try:
    graph.export(destination)
except PlotLabError as error:
    assert error.code == "plot.export.exists"
else:
    raise AssertionError("Existing export overwritten implicitly")
assert destination.read_bytes() == original
graph.export(destination, overwrite=True, as_shown=False, width_mm=100, height_mm=75,
             dpi=150, quality=80, pixels=True, transparent=True, background="white")
assert "<svg" in destination.read_text(encoding="utf-8")
assert not list(destination.parent.glob(destination.name + ".batch-writing"))
print("plapi1 object API passed", flush=True)
