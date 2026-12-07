"""Scientific analysis edge. The native backend owns Core commands/jobs and all numerics.

C registers analysis_submit(recipe, model_callable, preview), analysis_status(job_id),
analysis_wait(job_id), analysis_cancel(job_id), analysis_accept(job_id, folder_id).
Responses: {ok: bool, result: JSON-compatible value} or {ok: False, error: {type, message}}.
User callables are converted at the nanobind edge after the document's trust check.
"""
from __future__ import annotations

from dataclasses import dataclass
import json
import os
from pathlib import Path
import tempfile
from typing import TYPE_CHECKING
if TYPE_CHECKING:
    from .worksheet import Sheet, Column


class AnalysisError(RuntimeError):
    def __init__(self, code, message):
        super().__init__(message)
        self.code = code


def evaluate_model(callback, x, parameters):
    """Binding edge: the existing runtime budget also covers explicit user models."""
    from .runtime import Budget
    with Budget(5, lambda: False):
        return callback(x, parameters)


def _load_model_file(path):
    import runpy
    from .runtime import Budget
    with Budget(5, lambda: False):
        namespace = runpy.run_path(str(path))
        model = namespace["model"]
        return model.descriptor(), model.evaluate, namespace["parameters"]


def _result(response):
    if not response.get("ok", False):
        error = response.get("error", {})
        raise AnalysisError(error.get("type", "analysis"), error.get("message", "Analysis failed"))
    result = response["result"]
    if isinstance(result, dict):
        return result
    # Keep the JSON-compatible public edge over the typed native status.
    return {name: getattr(result, name) for name in (
        "job_id", "progress_fraction", "stage", "exact", "error", "message",
        "previous_preview", "items", "worksheet_ids")}


@dataclass(frozen=True)
class NamedModel:
    """Explicit metadata and named callable; never executes project source on load."""
    id: str
    version: int
    x_units: str
    y_units: str
    parameter_names: tuple[str, ...]
    function: object

    def descriptor(self):
        if not self.id or type(self.version) is not int or self.version != 1 or not callable(self.function):
            raise ValueError("Expected model ID, version 1 and an explicit callable")
        if not self.parameter_names or len(set(self.parameter_names)) != len(self.parameter_names):
            raise ValueError("User parameters must have unique names")
        if any(not name.isidentifier() for name in self.parameter_names):
            raise ValueError("User parameters must be named identifiers")
        return dict(id=self.id, version=self.version, x_units=self.x_units,
                    y_units=self.y_units, parameter_names=list(self.parameter_names))

    def evaluate(self, x, parameters):
        """Only the native binding invokes this, on its trusted runtime path."""
        import numpy as np
        if len(parameters) != len(self.parameter_names):
            raise ValueError("User parameter count does not match")
        values = np.asarray(self.function(np.asarray(x), **dict(zip(self.parameter_names, parameters))), dtype=float)
        if values.shape != (len(x),) or not np.isfinite(values).all():
            raise ValueError("User model must return one finite Y value per physical X")
        return values


class AnalysisSession:
    def __init__(self, backend):
        self._native = backend

    def load_model(self, path):
        """Explicit trusted file load; returns a JSON-compatible recipe with model settings."""
        return _result(self._native.analysis_load_model(str(path)))

    def run(self, recipe, *, model=None, wait=True, accept=False, preview=False):
        """Recipe uses stable *_id fields; ranges/anchors/parameters declare their units.

        Settings map directly to AnalysisSettings in C++; no Python fit fallback exists.
        Preview results cannot be accepted. One accept creates one undoable operation.
        """
        request = dict(recipe)
        callback = None
        if model is not None:
            request["user_model"] = model.descriptor()
            callback = model.evaluate
        job_id = _result(self._native.analysis_submit(request, callback, preview))["job_id"]
        if not wait:
            return {"job_id": job_id}
        result = _result(self._native.analysis_wait(job_id))
        if accept:
            self.accept(job_id)
        return result

    def batch(self, items, *, model=None, wait=True):
        """Items are {id, recipe}; mixed scientific failures stay per item."""
        request = {"items": list(items)}
        callback = None
        if model is not None:
            request["user_model"] = model.descriptor()
            callback = model.evaluate
        job_id = _result(self._native.analysis_submit(request, callback, False))["job_id"]
        return _result(self._native.analysis_wait(job_id)) if wait else {"job_id": job_id}

    def global_fit(self, recipe, datasets, *, model=None, wait=True, accept=False):
        """One simultaneous fit including the recipe's primary dataset.

        Additional datasets contain id, worksheet_id, x_column_id, y_column_id,
        optional sigma_column_id and parameters. Parameter shared=True means one
        common value; False means a local value per dataset. Local starts/bounds
        may differ; shared definitions must agree. All inputs use identical units.
        """
        return self.run(dict(recipe, global_inputs=list(datasets)), model=model,
                        wait=wait, accept=accept)

    def status(self, job_id, *, include_arrays=False):
        """Poll scalar status; request curve/covariance/peak arrays explicitly."""
        return _result(self._native.analysis_status(job_id, True) if include_arrays else self._native.analysis_status(job_id))

    def cancel(self, job_id):
        return _result(self._native.analysis_cancel(job_id))

    def accept(self, job_id, *, folder_id=0):
        return _result(self._native.analysis_accept(job_id, folder_id))


class Fit:
    """Native fit preview; accept publishes editable result columns and curves."""
    def __init__(self, sheet: Sheet, job_id: int):
        self._sheet, self.id = sheet, job_id

    @property
    def result(self):
        """JSON-compatible exact native result, including arrays and method provenance."""
        return _result(self._sheet._project._native.analysis_status(self.id, True))

    def accept(self) -> list[Sheet]:
        from .graphs import checked
        project = self._sheet._project
        result = checked(project._native.analysis_accept, self.id, 0)["result"]
        return [project.by_id(id) for id in result.worksheet_ids]


class SheetAnalysis:
    def __init__(self, sheet: Sheet):
        self._sheet = sheet

    def fit(self, model: str, *, x: Column, y: Column) -> Fit:
        return self._run(model, x=x, y=y)

    def smooth(self, *, x: Column, y: Column, method="local_polynomial", window_points=5,
               degree=2, log_x=False, log_y=False, difference=False) -> Fit:
        """Keep X, rows and masks; windows never cross gaps. Logs require positive values."""
        return self._run("mean3", x=x, y=y, method=method, window_points=window_points,
                         degree=degree, log_x=log_x, log_y=log_y, difference=difference)

    def differentiate(self, *, x: Column, y: Column, method="three_point", order=1,
                      window_points=5, degree=2) -> Fit:
        return self._run("differentiate", x=x, y=y, method=method, derivative_order=order,
                         window_points=window_points, degree=degree)

    def integrate(self, *, x: Column, y: Column, sigma: Column | None = None,
                  baseline="none", absolute_area=False) -> Fit:
        """Contiguous trapezoids; independent point errors, including endpoint baseline."""
        return self._run("integrate", x=x, y=y, sigma=sigma, method="trapezoid",
                         integral_baseline=baseline, absolute_area=absolute_area)

    def interpolate(self, *, x: Column, y: Column, target_x_units, method="linear") -> Fit:
        """Linear or Boost PCHIP; no extrapolation or interpolation across gaps."""
        return self._run("interpolate", x=x, y=y, method=method, target_x_units=list(target_x_units))

    def _run(self, operation, *, x, y, sigma=None, **settings) -> Fit:
        from .graphs import checked
        from .worksheet import PlotLabError
        sheet = self._sheet
        if any(c._project._native is not sheet._project._native or c._info["parent"] != sheet.id for c in ((x, y) if sigma is None else (x, y, sigma))):
            raise PlotLabError("Analysis columns must belong to this worksheet", "plot.object.project")
        native = sheet._project._native
        request = dict(id=f"fit-{sheet.id}-{x.id}-{y.id}", version=1, worksheet_id=sheet.id,
                       x_column_id=x.id, y_column_id=y.id, sigma_column_id=0 if sigma is None else sigma.id,
                       settings=dict(operation=operation, **settings))
        job = checked(native.analysis_submit, request)["result"]["job_id"]
        status = checked(native.analysis_wait, job, False)["result"]
        if status.stage != "preview_ready":
            raise PlotLabError(status.message, status.error)
        return Fit(sheet, job)


def _validate_recipe(value):
    if not isinstance(value, dict) or not isinstance(value.get("id"), str) or not value["id"] or type(value.get("version")) is not int or value["version"] != 1:
        raise ValueError("Expected a stable recipe ID and version 1")
    for key in ("worksheet_id", "x_column_id", "y_column_id"):
        if type(value.get(key)) is not int or value[key] <= 0:
            raise ValueError(f"Expected positive integer {key}")
    # This is the actual file edge. Reject accidental callable/nonfinite settings before replacing a file.
    json.dumps(value, allow_nan=False)
    return value


def save_recipe(path, recipe):
    """Atomic UTF-8 file edge, including model/version, settings, range and view state."""
    _validate_recipe(recipe)
    if recipe.get("settings", {}).get("operation") in {"mean3", "sg5", "differentiate", "integrate", "interpolate"}:
        recipe = dict(recipe, settings={"method_version": 2, **recipe["settings"]})
    path = Path(path)
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8", dir=path.parent, delete=False) as stream:
            temporary = Path(stream.name)
            json.dump(recipe, stream, ensure_ascii=False, allow_nan=False, indent=2)
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(temporary, path)
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


def load_recipe(path):
    with Path(path).open(encoding="utf-8") as stream:
        recipe = _validate_recipe(json.load(stream))
    if recipe.get("settings", {}).get("operation") in {"mean3", "sg5", "differentiate", "integrate", "interpolate"}:
        recipe["settings"].setdefault("method_version", 1)
    return recipe
