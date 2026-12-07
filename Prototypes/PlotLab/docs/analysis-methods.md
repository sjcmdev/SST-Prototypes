# Analysis methods

All worksheet operations use the native Engine command/job path:

```python
smoothed = sheet.analysis.smooth(x=sheet.X, y=sheet.Y,
    method="local_polynomial", window_points=5, degree=2, difference=True)
smoothed.accept()  # new columns beside Y; original X, row IDs and masks remain
first = sheet.analysis.differentiate(x=sheet.X, y=sheet.Y)
second = sheet.analysis.differentiate(x=sheet.X, y=sheet.Y,
    method="local_polynomial", order=2, degree=2, window_points=5)
area = sheet.analysis.integrate(x=sheet.X, y=sheet.Y,
    baseline="endpoints", absolute_area=False)
interpolated = sheet.analysis.interpolate(x=sheet.X, y=sheet.Y,
    target_x_units=[1, 2, 3], method="pchip")
print(area.result["items"][0])
```

Smoothing methods: `moving_mean`, `moving_median`, `local_polynomial`.
The window is an odd count of 3–10001 points. Local polynomial degree is 0–3,
smaller than the window and at least the derivative order. It uses centred,
scaled X and Householder QR. One-sided endpoint windows stay inside each run.
Short runs remain unchanged for smoothing and unavailable for derivatives;
the result records used/skipped counts. `log_x` and `log_y` apply to smoothing,
require positive included values, and return original X and physical Y units.
Mean/median windows truncate at endpoints. Historical fixed Mean3/SG5 are also
available in the panel and recipes (`operation="mean3"` / `"sg5"`, default method).

Derivative defaults to `three_point`; local polynomial supports orders 1 and 2.
Integral uses contiguous trapezoids, optionally subtracts the line joining the
selected range endpoints, and splits absolute-area intervals at zero crossings.
Y-error columns are detected from their worksheet role/association, or selected
explicitly with `sigma=`. `uncertainty_output_units` assumes independent point
errors and propagates the endpoint baseline; absolute-area uncertainty is a
first-order estimate and unavailable for a flat zero segment.

Linear and Boost PCHIP interpolation accept ascending or descending branches.
They do not sort hysteresis data, bridge masked/empty rows, or extrapolate.
PCHIP needs four contiguous samples for an interpolated target. A target outside
the measured domain gives `invalid_input`; a target inside a gap is unavailable.

Each result exposes `method_id`, `method_version`, complete `settings`, and
point counts. New calculations use method version 2. Old project sidecars and
recipe files without method fields load as version 1, preserving their original
numbers and separate-workbook publication. Selecting a method in the panel
explicitly opts into version 2; loading an old project does not recompute it.
