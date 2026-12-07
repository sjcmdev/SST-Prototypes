"""AS / Arrhenius scripting edge over the typed C++ analysis (see analysis.py)."""
from .analysis import analyze_data, legacy_values

_PREPROCESS_KEYS = ('frequency_Hz', 'capacitance_F', 'processed_capacitance_F', 'D_F', 'raw_D_F', 'row_ids',
                    'smoothing', 'G_over_omega_F', 'diagnostics', 'candidates')


def preprocess_data(m, smoothing=None):
    options = dict(type='AS')
    if smoothing:
        options['smoothing'] = smoothing
    result = analyze_data(m, options)
    return {key: result[key] for key in _PREPROCESS_KEYS}


def analyze_as_data(m, options, cancelled=lambda: False, progress=lambda v: None):
    return analyze_data(m, options, None, cancelled, progress)


def preprocess(m, smoothing=None):
    return legacy_values(preprocess_data(m, smoothing))


def analyze_as(m, options, cancelled=lambda: False, progress=lambda v: None):
    return legacy_values(analyze_as_data(m, options, cancelled, progress))
