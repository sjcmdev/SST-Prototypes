# Owner notes — laptop test 2026-11-30

Laptop: Windows 11, 14" screen. Build: MSVC, Release x64.
Test sets as git worktrees under `test-sets/{A,B,C}`.

Build environment note (not an app remark): the laptop has Visual Studio 18
Community only. Its newest v143 toolset is 14.39, which fails to compile
`Prototypes/ScapsLab/src/Panel.cpp:1584` with C3495 (`constexpr bool sheet`
inside a generic lambda, used in `if constexpr` in a nested lambda — no capture
is required by the standard). The ScapsLab-line build (set A) was produced with
`-p:PlatformToolset=v145` (MSVC 14.51), which compiles it without a single
error. Sets B and C build on the default v143/14.39. No source was changed.

## Set B — PlotLab (branch `plotbase`)

### 1. No application-level toolbar
- App: PlotLab
- What: there is no icon toolbar at application level — no buttons for new
  plot, new workbook and so on. Icons only appear once some window is already
  open.
- Expected: a toolbar on the application frame itself, with the common actions
  (plot, workbook, import) reachable before any document window exists.
- Screenshot: —

### 2. `Set Values` — Python column formula breaks and has no syntax colouring
- App: PlotLab
- What: entering `np.arange(0,6.28,0.01)` as a column formula produces
  `PythonError: Expected 30 results, got shape (628,) at row 1`
  (`Prototypes/PlotLab/python/sst_plotlab/runtime.py`, line 228, in `formula`).
  The formula box also renders the code as plain text — no syntax highlighting.
- Expected: an array-valued formula should either extend the column to the
  produced length or report the mismatch as a clear, actionable message with an
  offer to resize, not as a raw traceback. The formula editor should colour
  Python syntax.
- Screenshot: `02-set-values-python.png`

### 3. No fill handle on the cell selection
- App: PlotLab
- What: a selected cell has no Excel-style fill handle in its corner, so a
  column cannot be filled downwards with a given step by dragging.
- Expected: a drag handle on the selection corner that fills the following rows
  with the step implied by the selected cells.
- Screenshot: `03-fill-handle.png`

### 4. No drag and drop of a column onto a plot
- App: PlotLab
- What: a workbook column does not appear to be draggable onto an existing
  plot.
- Expected: dragging a column onto a plot adds it as a series; the drop target
  should be visible while dragging.
- Screenshot: —

### 5. Crash, with nothing left behind to diagnose it
- App: PlotLab
- What: the application died during the session. After the restart no crash
  dump and no previous-session log survived: `%LOCALAPPDATA%\SemiconductorStudio\PlotLab\diagnostics\application.log`
  holds only the current run, and there is no entry under `%LOCALAPPDATA%\CrashDumps`.
  The exact step that triggered it was not captured.
- Expected: a crash should leave a dump and keep the previous session's log, so
  the cause can be found afterwards.
- Screenshot: —

### 6. Editing a cell needs a double click
- App: PlotLab
- What: clicking a workbook cell only selects it; typing starts after a second
  click.
- Expected: typing right after a single click replaces the cell contents, the
  way a spreadsheet behaves.
- Screenshot: —

### 7. Per-cell formulas are not kept
- App: PlotLab
- What: a formula is not stored per individual cell, so when something changes
  the formulas have to be typed again.
- Expected: every cell keeps its own formula and re-evaluates it when its
  inputs change. This is the behaviour missing in Origin and the reason for
  re-typing there.
- Screenshot: —

### 8. No ready-made examples to start from
- App: PlotLab
- What: the application ships nothing that opens straight into usable content.
  `Prototypes/PlotLab/examples/` has `demo.csv`, `p6a-worksheet.plotlab` and
  `p6b-formulas.plotlab`, but they are not copied next to the executable and
  are not offered anywhere in the UI.
- Expected: a handful of examples reachable from the application itself (a
  start screen or File ▸ Examples), opening into a workbook with data, a plot
  and a formula already in place.
- Screenshot: —

### 9. No multi-column selection with actions applied per column
- App: PlotLab
- What: columns cannot be multi-selected with Shift/Ctrl and then acted on
  through the right-click menu.
- Expected: Shift/Ctrl selects several columns, and a right-click action is
  then carried out on each selected column separately — unlike Origin, where
  every column has to be clicked and set up one at a time.
- Screenshot: —

## Environment notes (laptop, not app remarks)

- Sets B and C share the per-application config directory
  `%LOCALAPPDATA%\SemiconductorStudio\<App>`, so the two JFM builds from the
  different branches reuse one layout, keymap and workspace store. Worth
  keeping in mind when a workspace behaves oddly after switching sets.
- PlotLab does not copy `examples/` next to the executable; ScapsLab does.

### 10. `Origin col(A)` formula does not evaluate and reports nothing
- App: PlotLab
- What: in Set Values with Language `Origin col(A)`, the column formula
  `sin(col(A))` on `Sheet1 / B` leaves `Result: Dirty (previous values
  retained)`. The column is not filled, no error and no message explains why;
  the status line just reads `Ready`. The hint under the dialog mentions only
  `col(stable_id)`, `mean/sum/min/max` and scalar assignments, so `sin` may
  simply be outside the supported set — but then it should say so.
- Expected: either the formula evaluates, or the dialog names the unsupported
  function and points at the position in the expression. `Dirty` on its own is
  not a diagnosis.
- Screenshot: `10-origin-formula-dirty.png`

### 11. No keyboard shortcut to accept the dialog
- App: PlotLab
- What: Set Values is accepted only by clicking OK.
- Expected: Ctrl+Enter accepts the dialog (same as OK), in this dialog and in
  the other ones with a multi-line editor where plain Enter inserts a newline.
- Screenshot: —

### 12. Legend properties are not a legend editor
- App: PlotLab
- What: the Legend properties panel offers Show legend, Position, Columns,
  Font size, Frame and move-entry-up/down. That is a settings page, not the
  legend editor Origin has.
- Expected: an editor working on the legend itself — per-entry text (editable,
  not just the series name), per-entry symbol and its formatting, entries that
  can be hidden or added by hand, and formatting of the legend box.
- Screenshot: `12-legend-properties.png`

### 13. Scientific analysis: unreadable layout and far too few operations
- App: PlotLab
- What: two problems in one dialog.
  - Layout: the parameter table is cut off (`Fix...`, `Sha...`, `Upper` are
    truncated, Upper runs past the edge), the left column ends after `Show
    residuals` and leaves most of the panel empty, while the preview plots are
    squeezed into small boxes at the top right. On a 14" screen the dialog
    needs the whole screen to show a two-parameter linear fit.
  - Operations: `Operation` offers far too little. Missing at least sin/cos
    fits, FFT, a polynomial of arbitrary degree, and a Taylor expansion.
- Expected: a layout where the parameter table gets the width it needs and the
  previews grow into the free space; and a function set that covers the common
  scientific operations, with the degree or order given as a parameter rather
  than as separate entries.
- Screenshot: `13-scientific-analysis.png`

### 14. Plot toolbar looks unfinished
- App: PlotLab
- What: the plot toolbar is a row of plain text buttons — Rescale, Layer
  Contents..., Plot Details (F2), Axes, Legend, Templates / batch, Layers /
  inset, Series / errors, Font, Export... — with no icons and no grouping.
- Expected: icons with tooltips, related actions grouped and separated, the
  rarely used ones folded into an overflow menu.
- Screenshot: `14-plot-toolbar.png`

### 15. Only some windows can be dragged outside the application frame
- App: PlotLab
- What: some windows can be pulled out of the main window, others refuse and
  snap back. The rule is not obvious from the UI.
- Expected: either every document and tool window can be floated outside the
  frame, or the ones that cannot say so (no drag target, a cursor that shows
  the drop is refused).
- Screenshot: —

### 16. No fit range
- App: PlotLab
- What: the fit always runs over the whole dataset. The dialog has `Limit X
  from` / `Limit X to` checkboxes, but they do not give a usable range.
- Expected: a range given by typing the bounds and by dragging them on the
  plot, with the excluded points visibly outside the fit.
- Screenshot: see `13-scientific-analysis.png`

### 17. No settings for what is drawn after the fit
- App: PlotLab
- What: there is no control over how the fit result lands on the plot — curve
  style and colour, how far it is extrapolated beyond the data, confidence or
  prediction band, where the parameter box sits.
- Expected: a section of the dialog covering the drawing of the result, with
  settings that stay with the plot.
- Screenshot: —

### 18. Unclear what happens to the numeric results
- App: PlotLab
- What: it is not said where the fitted values, residuals and parameters go —
  new worksheet columns, a report sheet, or nowhere.
- Expected: the dialog states the destination and lets it be chosen: fitted
  curve and residuals as columns, parameters with their errors in a report
  that updates on recalculation.
- Screenshot: —

### 19. No way to run several fits on different data
- App: PlotLab
- What: one fit at a time on one Y column. `Global datasets...` and `Batch...`
  are in the dialog but do not deliver this, and nothing explains what they do.
- Expected: several fits over several datasets in one pass, each with its own
  parameters, and results collected in one comparable table.
- Screenshot: see `13-scientific-analysis.png`

### 20. Plot features that do nothing or report an unsupported renderer
- App: PlotLab
- What: some actions in the plot have no effect, and some end with a message
  that the rendering engine does not support them.
- Expected: a feature that cannot be rendered should not be offered; if it is
  offered, it works.
- Screenshot: —
- TODO: list which actions, and the exact wording of the message.
