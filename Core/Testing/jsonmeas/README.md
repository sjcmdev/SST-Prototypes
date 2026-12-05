# In-process text baseline (opt-in)

No product changes. The normal premake workspace does not define
`SST_JSONMEAS_BENCH`; the benchmark files are empty translation units there.
The opt-in workspace adds disabled GTests that execute the Python files beside
each module's tests. Shared GraphSnapshot/HDF5/DLTS cases live in
`SST-Libraries/tests/bench_json_boundary.py` and run in the PlotLab host.

From SST-Prototypes, using its existing `.venv` (MSVC 14.44 / Release):

```powershell
.venv/Scripts/python.exe -B Core/Testing/jsonmeas/run.py --out D:/SJCM/01_SemiconductorStudio/tools/agents/runs/jsonmeas1 build
.venv/Scripts/python.exe -B Core/Testing/jsonmeas/run.py --out D:/SJCM/01_SemiconductorStudio/tools/agents/runs/jsonmeas1 bench
```

Every generation, build and test acquires the common build-lock separately.
MSBuild uses `-nr:false -m:3 -p:CL_MPCount=6`. All artifacts use one directory,
`SST-Prototypes/build`, including SST-Libraries. Select one module/case using
`--module JFM --case 1024`; `--tag confirm` keeps confirmation samples separate.
Existing logs get a numbered suffix. Numeric measurements go to
`measurements.jsonl`; XML, source science checks and binary hashes go to `--out`.

The jsonmeas1 checkout has a pre-existing CapLab/Engine API mismatch
(`Worksheet.importMetadata`). `--module CapLab --cap-leaf` builds/runs only CV,
extracting the unchanged `cv_linear_fit` binding from the production source at
generation time. It does **not** make project `execute` measurable. Keep that
limitation in reports. After the API mismatch is fixed, use the regular target
and run `small`, `typical` and `large` cases.

For this incompatible checkout, append `--cap-leaf` to both commands above.
That builds/runs CV and all other modules, leaving only CapLab project cases
unmeasured. Use a new `--tag` to distinguish a corrected measurement protocol
from earlier smoke trials; do not combine the two populations.

Each case starts a fresh process. Warm up every variant once, then alternate
forward/reverse ordering for 9 conversion trials or 5 whole-operation trials.
CV microbenchmarks batch 100 calls per trial. GC and scientific equality checks
run outside the clock; required success/error-envelope checks remain inside
whole operations. Full raw trials, median, IQR, min/max, bytes and Windows process peak
working set/commit are recorded. Peak memory includes fixtures and correctness
copies; it is a case-level harness peak, not an allocation profile of one API.

The MC whole operation explicitly performs a base fit, then passes its fitted
parameters to MC. `sst_jfm.fit(samples=M)` alone does not do that base fit.
JFM codec microbenchmarks capture the actual strings crossing the existing
binding; HDF5 decode uses the actual final `poll` response. SVG verification
also reads the embedded graph metadata and compares every series value.
`SST_DIAGNOSTICS_ROOT` routes native diagnostics into the case's run directory.

Fixed data: CV 1024 points; JFM SD-0, 256 points, seed 42, six compute workers,
M=0/128/1024/4096; PlotLab one float64 column with 1e6/1e7 rows; shared graph
one sine series with 1e5/1e6 XY points; HDF5 1e6 float64 values, compression 0;
DLTS rate_window with 5000 points; ScapsLab default device, 31 points per layer,
three dark bias points. NumPy/BLAS threads are fixed to one. The OS cache stays
warm; affinity and power plan are not changed. Other jobs can use build-lock
slots, so inspect the per-case process inventory and spread before interpreting
small differences. The named CapLab project sizes are synthetic assumptions,
not an observed distribution of user projects.

Scientific checks consume every numeric array. CV checks coefficients and
covariance; JFM checks sample parameters/iterations/convergence and every noisy
value; PlotLab checks array equality and stable serialized bytes; graph render
checks full geometry; HDF5 checks every value; DLTS checks calibration, signal,
amplitude and all weights; ScapsLab checks identical converged sweep results,
excluding the provenance clock. JSON/YAML in these files deliberately reproduce
the measured legacy paths or write diagnostic evidence. They are not new
production data transports.

Delete only this job's generated build caches after saving binary identities
and evidence. Do not copy timing numbers into regression gates automatically.
