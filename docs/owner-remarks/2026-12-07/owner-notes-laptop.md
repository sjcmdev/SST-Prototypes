# Owner notes — laptop test 2026-12-02

Laptop: Windows 11, 14" screen. Build under test: **`plotbase` @ 993eea9**,
Release x64, built 2026-11-30 16:58 (`test-sets/B`). This is 17 commits behind
`plint1`/`orc1`/`plui2`/`plcr1`, so remarks below may already be fixed on those
branches — they are recorded as seen on `plotbase` and need a re-check on the
current PlotLab line.

Numbering continues the 2026-11-30 list (remarks 1–20).

### 21. Python column formula stays `Dirty` although the preview computes it
- App: PlotLab
- What: `Set Values` on `Sheet1 / C643`, Language `Python`, formula
  `np.cos(A)`. `Preview: first 20 rows` shows correct values
  (`1: 1  2: 0.99995  3: 0.9998 …`), but the header reads
  `Result: Dirty (previous values retained)`, the column stays empty, the
  status line says `Ready` and the graph shows
  `Stale results: waiting for recompute (see worksheet status)`.
  `Recalculate` is on `Auto`. So the engine can evaluate the expression for the
  preview, and still does not commit it to the column.
- Expected: Apply/OK fills the column and clears the stale state; if the commit
  is refused, the dialog says why.
- Note: `np.arange(0,6.28,0.01)` and `np.sin(A)` in the same worksheet did fill
  their columns, so this is not a blanket Python failure. Remark 2 of 11-30
  (`PythonError: Expected 30 results, got shape (628,)`) no longer reproduces.
- Screenshot: `21-python-formula-dirty.png`

### 22. Formula editor still has no syntax colouring
- App: PlotLab
- What: the `Column formula` box renders Python as plain text.
- Expected: Python syntax highlighting in the formula editor.
- Status: `plcr1` (`9f495c8`, "real syntax colouring") claims this — re-check
  there, this remark is from the `plotbase` build.
- Screenshot: `21-python-formula-dirty.png`

### 23. `Ctrl+D` / `Ctrl+Alt+D` do not behave as they should
- App: PlotLab
- What: `Ctrl+D` (bound to `add_columns`, "Add New Columns") and `Ctrl+Alt+D`
  (bound to `add_rows`, "Add New Rows" — `PlotLabWorkspace.cpp:90`) do not do
  what is expected from the worksheet.
- Expected: as in Origin — `Ctrl+D` opens an "Add New Columns" prompt for the
  number of columns and appends them to the active worksheet; `Ctrl+Alt+D` the
  same for rows. The shortcut must work with focus in the worksheet grid, not
  only through the column toolbar button.
- TODO (owner): note exactly what each one does today — nothing at all, wrong
  target window, or inserts without asking for a count.
- Screenshot: —

### 24. Graph page still wastes a lot of space
- App: PlotLab
- What: on the graph window the plot still leaves a lot of empty area; the
  layout has not become tighter.
- Expected: the plot area grows into the free space of the window; margins,
  toolbar strip and legend gutter sized so a 14" screen is not mostly padding.
- Status: `plui3` (`8fd1c3c`, "compact layout tokens") claims this area —
  re-check there.
- Screenshot: `23-graph-whitespace.png`

### 25. Series style popup is not what was agreed and not what Origin has
- App: PlotLab
- What: the per-series popup offers Colour, Line style, Line width, Marker,
  Marker size, Fill, Fill opacity, Legend name, Hide, Copy/Paste style, Bring
  to front, Send to back, Remove from plot, Set as default style, Plot
  Details. The colour swatch tooltip shows `#4278DBFF / R:66, G:120, B:219`.
  This does not match what was specified on the PC, nor Origin's plot-details
  style page.
- Expected: the agreed Origin-like style editor (see the PC-side
  specification), not this flat popup.
- Status: `plui3` ("Origin-like series colours and Build Colors") and `orc2b`
  ("PlotLab matches Origin on autoscale, labels, legend text, fit errors,
  Origin preset") both touch this — re-check on both before re-filing.
- TODO (owner): name the concrete differences against Origin, so the gap is
  testable.
- Screenshot: `24-series-style-popup.png`

### 26. Still no toolbar on the application frame
- App: PlotLab
- What: unchanged from remark 1 — icons appear only inside a Workbook or Graph
  window; the application frame itself has no toolbar.
- Expected: an application-level toolbar with the common actions (new plot, new
  workbook, import) reachable before any document window is open.
- Screenshot: `25-no-app-toolbar.png`

### 27. Drag and drop onto a plot still does not work
- App: PlotLab
- What: unchanged from remark 4 — a worksheet column cannot be dragged onto an
  existing plot.
- Expected: dragging a column onto a plot adds it as a series, with a visible
  drop target while dragging.
- Screenshot: —

---

# Owner notes — laptop test 2026-12-07

Build under test: **`plmrg1` @ ffc7a9bf**, Release x64, built on the laptop
2026-12-07 09:45 (`test-sets/D`). Note: the top commit `ffc7a9bf` carries no
`[gate-pass]` tag.

### 28. Tools toolbar is a window, it should be an overlay
- App: PlotLab
- What: the new Tools toolbar (arrow, zoom box, zoom out, pan, fit, text,
  line, arrow, rectangle) is a full dock window with title bar, minimise,
  maximise, pin and close buttons, and it takes a whole column of the layout.
  A second toolbar sits at the bottom the same way (`3D Graphs Toolbar`).
- Expected: a slim overlay strip on the graph (or a thin toolbar band), not a
  dockable window with window chrome. Origin's tool palette floats over the
  page and takes no layout column.
- Screenshot: `28-tools-toolbar-window.png`

### 29. In-place title editing looks unfinished
- App: PlotLab
- What: editing a title/annotation in place shows a small box with the typed
  character on a filled orange-brown background and a thin outline; it does not
  read as a text cursor on the graph.
- Expected: the text is edited where it sits, in its own font and size, with a
  normal caret and selection; the edit box should not recolour the background.
- Screenshot: `29-inplace-title-edit.png`

### 30. Graph padding is gigantic and the right panel eats the plot
- App: PlotLab
- What: the graph page has a very large padding around the plot area. Resizing
  the right-hand `Curves / Legend` panel takes the space **from the plot**, not
  from the padding — so the plot shrinks while the empty margin stays.
- Expected: padding is a small fixed margin; the plot area absorbs the space
  that panel resizing frees or takes. Shrinking the side panel must grow the
  plot, not the margin.
- Screenshot: `30-graph-padding.png`
- Note: this is remark 24 of 12-02 again, after `plui3` compact layout tokens
  and `jfmpx1c` page calibration. Still wrong.

### 31. Arrow (and similar graph objects) cannot be edited
- App: PlotLab
- What: an arrow drawn with the new Tools toolbar cannot be edited afterwards.
  The same is suspected for the other drawn objects (line, rectangle, text).
- Expected: as in Origin — select the object, drag its handles, and open its
  properties (colour, width, head style, position, layer anchoring).
- Screenshot: —

### 32. `Trust this folder` → `Embedded Python runtime is not available`
- App: PlotLab
- What: after clicking `Trust this folder` the app reports that embedded Python
  is not available.
- Cause (found on the laptop, **not** a `plmrg1` defect): the laptop build was
  made without a Python environment in the worktree, so
  `_SST_PYTHON_EMBED_AVAILABLE` was false at generate time and
  `premake5.lua:328` compiled PlotLab with `DS_PYTHON_CAPI_AVAILABLE=0`
  (`Core/ScientificRuntime/Python/PythonInterpreter.cpp:91`). Fix on the test
  machine: run `scripts\Windows\Setup.bat`, regenerate, rebuild.
- Expected (still worth a fix): the message should name the missing build-time
  flag and the setup step; the app knows the exact cause and prints a generic
  sentence.
- Screenshot: —
