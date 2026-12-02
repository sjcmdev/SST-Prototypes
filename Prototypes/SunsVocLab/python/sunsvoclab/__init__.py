"""Suns-Voc analysis through the same typed Core command/job workflow as the GUI.

Units are encoded in field names. analyze/import_file return {ok, ...} or
{ok: False, error: {code, message}}. Recombination keys ri0_plus_rb0_cm2_s /
rd0_cm2_s and diode keys n / j0_A_cm2 carry explicit units. Missing numbers are None.
"""
from sst_sunsvoclab import analyze, import_file, recombination_voltage, diode_voltage, AnalysisError, Session


def analyze_file(path, inputs=None):
    data = import_file(str(path))
    return analyze(data, inputs or {}) if data['ok'] else data


def batch(paths, inputs=None):
    return [{"id": str(path), "result": analyze_file(path, inputs)} for path in paths]
