# SunsVocLab

Sinton Suns-Voc import, recombination and standard diode fitting, pseudo J-V,
local ideality and batch comparison. Uses PrototypeTemplate's Core application,
command registry, jobs, undo and window workspace, and the shared UI-Library plot
editors, scientific controls and range tools. No Python numerical implementation
or extra dependency is required: Python and GUI call the same typed C++ analysis.

Build `SunsVocLab`, `SunsVocLabTests` and `SunsVocLabPython` with the repository's
Premake/MSVC workflow. Wrap generation, MSBuild and test commands separately with
`bash D:/SJCM/01_SemiconductorStudio/tools/agents/build-lock.sh`; use `/MP6`,
`-nr:false -m:1`. Outputs are in `build/bin/Debug-windows-x86_64/`.

Launch `SunsVocLab/SunsVocLab.exe [project.svoc]` or `--open project.svoc`.
File imports individual files or a folder. Review each proposed curve in Import
preview, select files, then **Add selected**. Subdirectories become samples.
Ctrl+O opens a project, Ctrl+S saves, Ctrl+Z / Ctrl+Y undo/redo, F5 analyzes.
View and Window expose the shared panels and layout controls.

Project files are atomic, self-contained JSON disk edges (`.svoc`, schema 1):
samples, measurement metadata, source columns, current inputs, results including
chosen range/chi2, stale status, selection, window layout, plot axes, legends,
styles and zoom. Source files are never modified. Undo history lasts for the session.

## Analysis conventions

- Header detection prefers Effective_Suns and Corrected_Voltage, falling back
  to Suns and Voltage/Voc. All source columns remain available in the project.
  Analysis sorts positive finite Suns ascending; duplicate Suns keep the first
  source row. Rejected/duplicate counts are retained.
- T defaults to 298.15 K. Enter absorber W (cm) and calibrated G at one sun
  (cm^-3 s^-1) for absolute recombination coefficients (cm^-2 s^-1).
  Missing W/G is explicitly unavailable; diode fitting and pseudo J-V can proceed.
- The recombination model solves
  `G*W*Suns = (Ri0+Rb0)*exp(V/Vt) + Rd0*exp(V/(2*Vt))`, `Vt=kB*T/q`.
  Its stable rationalized form puts the minus one **inside** the square-root
  parentheses, as in Li et al., equation (3), rather than the ambiguous Markdown
  transcription. The standard comparison uses `V=n*Vt*ln(1+Jsc*Suns/J0)`.
- Both use SST-Math's two-parameter LM with log parameters, positive physical
  values, residual variance and Jacobian covariance (one-sigma uncertainties).
  A singular covariance is unavailable, never replaced with zero uncertainty.
- Owner `chi2_min` means maximum acceptable residual `SSE/(N-2)` in V^2 here;
  no measurement sigma is supplied. Default is 1e-6 V^2. Two bisections first
  extend the middle anchor toward the upper endpoint after dropping the last
  two points, then move the lower endpoint left/right. This assumes contiguous
  noisy tails. An unacceptable middle anchor reports a reason and requires
  inspection/manual bounds. Orange markers switch to manual; Auto restores
  automatic selection. A drag is one Undo step.
- Jsc=0 uses median `Jeq/(1-Effective_Suns)`, excluding points within 0.05 sun
  of unity. A user Jsc overrides it; the file estimate and RMS comparison remain
  visible. `J=Jsc*(1-Suns)`, and `m=(1/Vt)*dV/dln(Suns)` uses three-point
  derivatives on the nonuniform log grid, including one-sided endpoints.
- Pseudo Pmax maximizes piecewise-linear J(V), including the physical `(0,Jsc)`
  anchor and log-Suns interpolation of Voc at one sun. PFF is a fraction;
  efficiency is Pmax / 0.1 W/cm^2. No extrapolation to one sun is performed.
- Eg and phi_b0 alone cannot split Ri0+Rb0. Supply independent Ea or Ri0;
  Sh additionally needs Nv, and tau_e needs Nc, Nv, Na and W. Zero means missing.
  Nonpositive/nonfinite derived quantities remain unavailable with a reason.

Results remain drawn while jobs run. Input edits invalidate results and cancel
an older analysis; stale completions do not replace current data. Batch retains
completed rows on cancellation. Cancellation is checked between measurements.
CSV/TSV summary and TSV curve exports include units and stable IDs.

## Python

Use this worktree's `.venv`. Add `Prototypes/SunsVocLab/python` and
`build/bin/Debug-windows-x86_64/SunsVocLabPython` to `PYTHONPATH`.

```python
import sunsvoclab

result = sunsvoclab.analyze_file("measurement-SunsVoc", {
    "temperature_K": 298.15, "thickness_cm": 2e-4,
    "generation_cm3_s": 1e21, "jsc_A_cm2": 0.035,
    "chi2_max_V2": 1e-6,
})
```

Also available: `import_file`, `analyze`, `batch`, `recombination_voltage`,
`diode_voltage`, and `Session`. Array input to `analyze` uses strictly increasing `suns`,
`voltage_V`, and optional `jeq_A_cm2`. Analysis/import responses contain `ok`;
failures contain `error.code` and `error.message`. Error codes are 0 invalid
input, 1 invalid format, 2 insufficient data, 3 no acceptable range, 4 failed fit.
Unavailable output numbers are `None`, compatible with strict JSON. Model
evaluators return a scalar and raise `AnalysisError` on invalid inputs.
Fit fields use explicit units: `recombination.ri0_plus_rb0_cm2_s`,
`recombination.rd0_cm2_s`, `diode.n`, and `diode.j0_A_cm2`, with corresponding
standard uncertainties. UTF-8 file/folder/project paths are supported.

`Session` exposes project operations through the same Core commands/jobs:

```python
session = sunsvoclab.Session()
session.execute({"operation": "preview", "paths": ["example-data/R072"]})
preview = session.preview()  # No project mutation yet.
session.accept_preview([True] * len(preview))
session.set_inputs("m1", {"thickness_cm": 2e-4, "generation_cm3_s": 1e21})
session.execute({"operation": "analyze"})
session.execute({"operation": "save", "path": "device.svoc"})
session.execute({"operation": "export", "path": "summary.tsv"})
result = session.result("m1")
```

Other operations are `open`, `undo`, `redo`, and `export_curve` (with
`measurement` and `path`). `analyze` can specify a sample ID; `export` accepts
`csv: True`. `state()` returns stable sample/measurement IDs, inputs and status
without copying curves. `set_inputs` patches the selected measurement's existing
inputs; `whole_sample=True` applies them to its sample. Session calls are serial.

## References

The owner's `Measurement/Suns-VOC/suns-voc-requirements.md` is authoritative.
Li et al., *Solar Energy Materials & Solar Cells* 124 (2014), 143–149,
DOI 10.1016/j.solmat.2014.01.047, equations (1)–(4), supplies the recombination
model. The supplied Glunz et al. rear-contact SunsVoc paper motivates rejecting
high-illumination reversal tails. Bowden, Yelundur and Rohatgi,
*Implied-Voc and Suns-Voc Measurements in Multicrystalline Solar Cells*,
equation (1), defines local ideality. The 12 R072 example files are byte-identical
copies of the owner's sources. `SunsVoc.opj` is noted as a reference and was not opened.
