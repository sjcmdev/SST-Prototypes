from __future__ import annotations

import math
from dataclasses import replace

from .adaptive_range import optimize_range_for_model
from .blocks import estimate_photocurrent
from .model_registry import BLOCK_REGISTRY, MODEL_REGISTRY, ModelSpec
from .model_selection import (
    choose_better_candidate,
    fallback_next_model,
    select_child_model,
    should_promote_to_child,
)
from .photo_detection import detect_photo_branch
from .range_detection import detect_fit_range
from .refinement import refine_parameters
from .types import (
    AutoPrefitOptions,
    AutoPrefitResult,
    ParameterEstimate,
    PrefitContext,
    PrefitOptions,
    PrefitResult,
    RangeWindow,
    Sample,
)


class PrefitError(RuntimeError):
    pass


# Same alpha domain as the scaled refinement and the fitter bounds.
_ALPHA_DOMAIN = (0.1, 10.0)


def _seed_from_parent(context: PrefitContext, sample: Sample, spec: ModelSpec, options: PrefitOptions) -> None:
    """Seed a nonlinear-shunt model from its parent (Rs+Rsh) prefit, as the automatic path does.

    The coarse quarter segmentation assumes the middle half of the range is exponential. At low temperature with a
    strong shunt the diode shows only in the top few points, so the semilog/series blocks see shunt current and fall
    back to values decades off; an unbounded refinement from there can end in an alpha >> 10 power law that mimics
    the diode exponential (HZB T191/T217 closure cases, 2026-12-05).
    """
    parent = run_prefit(sample, spec.parent, options)
    for name in ("I0", "A", "Rs", "Rsh"):
        context.estimates[name] = parent.parameters[name]
    context.estimates["alpha"] = ParameterEstimate(spec.defaults["alpha"], None, "default")
    context.estimates["Rsh2"] = ParameterEstimate(parent.parameters["Rsh"].value, None, "parent_prefit_seed")


def run_auto_prefit(
    sample: Sample, options: AutoPrefitOptions | None = None
) -> AutoPrefitResult:
    """Automatic branch/model/range selection (docs/model-detection.md §11).

    Every candidate fit in the search is a fast, pure-Python prefit + scipy
    refinement (see adaptive_range.fit_and_diagnose) -- the C++ Simplex/GPU
    fit engine is never invoked here. Callers run that once, afterwards, on
    the returned `selected.model_id` + `selected.fit_range`.
    """
    options = options or AutoPrefitOptions()

    photo = detect_photo_branch(sample, options.photo_detection)
    if options.photo_branch_mode == "force_dark":
        branch = "dark"
    elif options.photo_branch_mode == "force_light":
        branch = "light"
    else:
        branch = "light" if photo.is_light else "dark"

    branch_sample = replace(sample, characteristic_type=branch)
    eligible_range = detect_fit_range(branch_sample, options.range_options).fit_range
    if branch == "light" and options.range_options.manual_lower_voltage is None:
        eligible_range = RangeWindow(0, sample.voltage.size, "automatic")
    current_model: str | None = "SD-0-I_ph" if branch == "light" else "SD-0"
    initial_parameters: dict[str, float] = {}
    if branch == "light":
        initial_parameters["I_ph"] = photo.initial_i_ph

    tested: list = []
    best = None

    while current_model is not None:
        candidate, structural_problem = optimize_range_for_model(
            branch_sample, current_model, initial_parameters, options
        )
        usable = candidate.is_valid and (best is None or should_promote_to_child(best, candidate, options.selection))
        if MODEL_REGISTRY[current_model].is_nonlinear_shunt and not usable:
            # A flat shunt can trap the unscaled search. Retry with physical
            # bounds and Jacobian scaling before rejecting the extended model.
            alternative, alternative_problem = optimize_range_for_model(
                branch_sample, current_model, initial_parameters, options, scaled=True
            )
            if alternative.is_valid and (best is None or should_promote_to_child(best, alternative, options.selection)):
                candidate, structural_problem = alternative, alternative_problem
        tested.append(candidate)
        if candidate.is_valid and (best is None or should_promote_to_child(best, candidate, options.selection)):
            best = choose_better_candidate(best, candidate, options.adaptive_range)

        next_model = select_child_model(current_model, structural_problem)
        # A valid narrow patch must still compete with a wider child fit.
        if next_model is None and (not candidate.is_valid
                or candidate.fit_range.lo > eligible_range.lo
                or candidate.fit_range.hi < eligible_range.hi):
            next_model = fallback_next_model(current_model)
        if next_model is None:
            break

        child_parameters = {
            name: estimate.value for name, estimate in candidate.parameters.items()
        }
        if branch == "light":
            child_parameters.setdefault("I_ph", photo.initial_i_ph)
        # Continue through an invalid intermediate model: a nonlinear shunt can
        # fit a wider range even when the linear shunt cannot. Fit each model once.
        initial_parameters = child_parameters
        current_model = next_model

    if best is not None:
        reason = (
            f"Selected {branch} branch (confidence={photo.confidence}); "
            f"model {best.model_id} covers {best.point_count} points "
            f"({best.coverage_fraction:.0%}), reduced chi2={best.reduced_chi2:.4g}."
        )
    else:
        reason = (
            f"Selected {branch} branch (confidence={photo.confidence}); "
            "no candidate model/range met the validity criteria."
        )

    return AutoPrefitResult(
        branch=branch,
        photo_detection=photo,
        selected=best,
        tested_candidates=tuple(tested),
        selection_reason=reason,
    )


def run_prefit(
    sample: Sample, model_id: str, options: PrefitOptions | None = None
) -> PrefitResult:
    try:
        spec = MODEL_REGISTRY[model_id]
    except KeyError as error:
        raise PrefitError(
            f"unknown model_id={model_id!r}; available={sorted(MODEL_REGISTRY)}"
        ) from error

    options = options or PrefitOptions()
    working_sample = sample
    photocurrent: ParameterEstimate | None = None
    if "I_ph" in spec.parameter_names:
        photocurrent = estimate_photocurrent(sample)
        working_sample = replace(sample, current=sample.current + photocurrent.value)

    fit_range = detect_fit_range(working_sample, options.range_options)
    context = PrefitContext(working_sample, fit_range.segmentation, options)
    for _ in range(max(1, options.refinement_passes)):
        for block_name in spec.blocks:
            BLOCK_REGISTRY[block_name](context)
    if photocurrent is not None:
        context.estimates["I_ph"] = photocurrent
    for name, value in spec.defaults.items():
        context.estimates.setdefault(name, ParameterEstimate(value, None, "default"))

    missing = [name for name in spec.parameter_names if name not in context.estimates]
    if missing:
        raise PrefitError(f"model {model_id!r} did not estimate {missing}")
    lo, hi = fit_range.fit_range.lo, fit_range.fit_range.hi
    first_warning = len(context.warnings)
    refine_parameters(context, sample, spec, lo, hi)
    if spec.is_nonlinear_shunt and (
            "semilog_fit_failed" in context.warnings
            or "nonlinear_refinement_failed" in context.warnings[first_warning:]
            or not _ALPHA_DOMAIN[0] <= context.estimates["alpha"].value <= _ALPHA_DOMAIN[1]):
        # Suspect seeds or result: also refine from the parent prefit and keep the lower cost.
        first = (dict(context.estimates), context.diagnostics.pop("nonlinear_refinement_cost", math.inf), len(context.warnings))
        _seed_from_parent(context, sample, spec, options)
        refine_parameters(context, sample, spec, lo, hi)
        if context.diagnostics.get("nonlinear_refinement_cost", math.inf) >= first[1]:
            context.estimates.clear()
            context.estimates.update(first[0])
            if math.isfinite(first[1]):
                context.diagnostics["nonlinear_refinement_cost"] = first[1]
            del context.warnings[first[2]:]
        else:  # the first attempt's failure no longer describes the result
            del context.warnings[first_warning:first[2]]
    warnings = tuple(dict.fromkeys((*fit_range.warnings, *context.warnings)))
    return PrefitResult(
        model_id,
        {name: context.estimates[name] for name in spec.parameter_names},
        fit_range,
        warnings,
        dict(context.diagnostics),
    )
