"""Analysis scripting edge. The numerics (CV, DLCP, AS, Arrhenius, Walter) run in typed C++
(sst_caplab.analyze_data); this module only adapts dictionaries and the legacy list/None shape."""
import json
import math
import numpy as np
import sst_caplab as kernel


def choose_width(v, w, target, policy):
    return tuple(kernel.choose_width(np.asarray(v, dtype=float).tolist(), np.asarray(w, dtype=float).tolist(), float(target), policy))


def legacy_values(value):
    """Explicit compatibility adapter; native analysis keeps NumPy buffers."""
    if isinstance(value, np.ndarray):
        return legacy_values(value.tolist())
    if isinstance(value, dict):
        return {key: legacy_values(v) for key, v in value.items()}
    if isinstance(value, (list, tuple)):
        return [legacy_values(v) for v in value]
    if isinstance(value, np.integer):
        return int(value)
    if isinstance(value, (float, np.floating)):
        return float(value) if math.isfinite(value) else None
    return value


def analyze_data(m, options, xd_measurement=None, cancelled=lambda: False, progress=lambda v: None):
    if cancelled():
        raise RuntimeError('Analysis cancelled')
    result = kernel.analyze_data(m, options, xd_measurement, cancelled, progress)
    if options['type'] != 'CV':
        result['settings'] = options
        for key in ('source_analyses', 'historical'):
            if key in result:
                result[key] = options.get(key, [])
    return result


def analyze(m, options, xd_measurement=None, cancelled=lambda: False, progress=lambda v: None):
    return legacy_values(analyze_data(m, options, xd_measurement, cancelled, progress))


def analyze_json(measurement_json, options_json, xd_json, cancelled, progress):
    return json.dumps(analyze(json.loads(measurement_json), json.loads(options_json),
        json.loads(xd_json) if xd_json else None, cancelled, progress), allow_nan=False)
