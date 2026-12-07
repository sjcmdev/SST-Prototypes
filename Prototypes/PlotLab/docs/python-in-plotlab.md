# Python in PlotLab

Run these examples in the in-app Python editor. `project`, `sheets`, `graphs`,
`sheet`, `np` and `plot` are available in `namespace()`. Each script publishes
through Core commands/jobs as one Undo step; a failed script publishes no edits.
Headless scripts use `project = WorksheetSession().project` from `sst_plotlab`
and `plot` from `sst_plotlab.worksheet`.

Create the example data once:

```python
iv = sheets.new("I-V")
iv.add_column("V", [-2., -1., 0., 1., 2.], units="V", role="X")
iv.add_column("I", [-4., -2., 0., 2., 4.], units="A", role="Y")
```

1. Calculate an editable column with NumPy:

```python
iv = sheets["I-V"]
iv["J"] = iv["I"] / 0.105
iv["J"].units = "A/cm²"
```

2. Mask samples and attach a live formula:

```python
iv = sheets["I-V"]
iv["I"].mask[iv["V"] < -1] = True
iv["J"].set_values("I / 0.105")
```

3. Make an editable graph:

```python
iv = sheets["I-V"]
g = plot(iv["V"], iv["J"])
g.name = "Example"
g.layers[0].y.title = "Current density"
g.layers[0].curves[0].name = "300 K"
```

4. Change its appearance without writing matplotlib:

```python
g = graphs["Example"]
g.layers[0].curves["300 K"].color = "#d62728"
g.layers[0].legend.visible = True
```

5. Fit with the application's analysis operation and accept editable results:

```python
iv = sheets["I-V"]
fit = iv.analysis.fit("linear", x=iv["V"], y=iv["J"])
fit.accept()
```

6. Tag-based selection and `project.plot(per=...)` belong to a later release.
For this release, add results from your own model and export explicitly:

```python
iv = sheets["I-V"]
iv["Model"] = 3 * np.asarray(iv["V"]) + 1
g = graphs["Example"]
g.layers[0].curves.add(iv["V"], iv["Model"], name="Own model", kind="line")
g.export("example.pdf")
```

Graph collections accept zero-based indices or names. Duplicate names raise
`PlotLabError` with `.code`, never choose the first match. IDs remain available
as `.id`. Curves belong to layers; remove with `curve.remove()` or
`del layer.curves["Own model"]`; add a right-Y layer with `g.layers.new("Overlay")`
and remove it with `g.layers[1].remove()`.

Axis properties: `title`, `unit`, `scale` (e.g. `linear`, `log10`), `range`
(`(minimum, maximum)` or `None` for automatic), `ticks` (positions or `None`).
Curve properties: `color` (name, hex, or RGBA floats in [0,1]), `line`
(`solid`, `dashed`, `dotted`, `dash_dot`), `symbol` (e.g. `none`, `circle`,
`square`), `visible`, `name`, `kind` (e.g. `line`, `scatter`, `line_symbol`).
Legend properties: `visible`, `position` (e.g. `top_right`, `bottom_left`), `text`.
Advanced GUI settings remain available through `layer.edit(action=..., ...)`.

`g.export(path)` shares the Export window's options: As shown is the default;
custom dimensions require `as_shown=False, width_mm=100, height_mm=75`.
Also available: `format`, `dpi`, `quality`, `pixels`, `transparent`, `background`.
Existing files require `overwrite=True`. Exported files are not reverted by Undo.
History as Python emits graph objects and replayable `Layer.edit` calls for
advanced settings. Stubs and editor completion describe Graph/Layer/Curve/Axis/Legend.

The initial parity catalogue is `src/PlotPythonHistory.hpp`: every document
`PlotEditKind` needs a Python mapping and a state/Undo/Redo replay test.
UI-only exceptions are active-layer selection, transaction Cancel, application
axis/details defaults and Save Color List. Window focus, hover and dialog opening
are UI actions. Worksheet/import/analysis/templates/batch/project/folder parity
remains open; this gate does not claim complete application parity.
