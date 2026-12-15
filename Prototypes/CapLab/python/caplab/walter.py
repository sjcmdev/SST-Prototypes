"""Walter scripting edge over the typed C++ analysis (see analysis.py)."""
from .analysis import analyze_data, legacy_values


def analyze_walter_data(m, options, xd_measurement, cancelled, progress):
    return analyze_data(m, options, xd_measurement, cancelled, progress)


def analyze_walter(m, options, xd_measurement, cancelled, progress):
    return legacy_values(analyze_walter_data(m, options, xd_measurement, cancelled, progress))
