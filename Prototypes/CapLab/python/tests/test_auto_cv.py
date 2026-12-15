"""Auto is an experimental proposal, using the same native CV implementation as manual analysis."""
import gc
import json
import numpy as np
import pytest
import sst_caplab as native
from caplab import project_from_preview
from caplab.analysis import analyze_data
from caplab.importers import import_preview


def session_fixture():
    voltage = np.linspace(-.6, .6, 41)
    capacitance = 1e-6 / np.sqrt(1.4098433876020193e8 * (.8-voltage))
    text = 'Voltage (V)\tCapacitance (F)\n' + '\n'.join(f'{v:.17g}\t{c:.17g}' for v, c in zip(voltage, capacitance))
    preview = import_preview(text, 'synthetic.cv', options=dict(profile='lab_cv', temperature_K=300, area_m2=1e-6))
    project = project_from_preview(preview)
    session = native.Session.from_dict(project)
    settings = native.CVSettings()
    settings.measurement_id = project['measurements'][0]['id']
    settings.material = 'ProPho-compat'
    settings.xd_source = 'manual'
    settings.xd_manual_m = 1e-6
    settings.xd_description = 'Independent reference'
    settings.range_V = [-.6, .6]
    settings.cv_range = native.CVRangeSettings()
    return session, settings


def test_typed_suggestions_preview_accept_undo_and_buffers(monkeypatch):
    session, settings = session_fixture()
    revision = session.revision
    measurement = session.measurement(settings.measurement_id)
    before = measurement.columns[1].copy()
    settings.excluded_row_ids = measurement.row_ids[:1].copy()
    assert isinstance(settings.excluded_row_ids, np.ndarray) and not settings.excluded_row_ids.flags.writeable
    def forbidden(*args, **kwargs):
        raise AssertionError('Auto CV used a text / legacy execution adapter')
    monkeypatch.setattr(json, 'dumps', forbidden)
    monkeypatch.setattr(json, 'loads', forbidden)
    monkeypatch.setattr(native, 'execute', forbidden)
    proposal = session.suggest_cv_range(settings)
    assert isinstance(proposal, native.CVRangeProposal)
    assert proposal.status == native.CVProposalStatus.Ready and proposal.experimental
    assert len(proposal.candidates) > 1 and proposal.scanned_windows <= settings.cv_range.max_windows
    assert session.revision == revision and not session.has_analysis_draft and not session.analysis_ids
    np.testing.assert_array_equal(session.measurement(settings.measurement_id).columns[1], before)
    candidate = proposal.candidates[0]
    assert candidate.N_m3 == pytest.approx(1e21, rel=1e-6)
    assert candidate.V_int_V == pytest.approx(.8) and candidate.extrapolation_V > 0 and proposal.conditional
    session.preview_cv_candidate(0)
    assert session.has_analysis_draft and session.revision == revision
    analysis = session.analysis(session.analysis_ids[-1])
    assert isinstance(analysis.cv_settings, native.CVSettings)
    assert analysis.N_m3 == candidate.N_m3 and analysis.V_int_V == candidate.V_int_V
    assert analysis.V_b_V is None and analysis.vbi_model == ''  # accepting a range never confirms a physical Vbi
    assert analysis.cv_quality.admissible
    residuals = analysis.values['residuals']
    assert isinstance(residuals, np.ndarray) and not residuals.flags.writeable
    assert session.accept_preview().ok
    assert session.undo() and not session.analysis_ids
    assert session.redo() and len(session.analysis_ids) == 1
    del session, analysis
    gc.collect()
    assert np.all(np.isfinite(residuals))


def test_refuse_explicit_manual_override_and_saved_provenance(tmp_path):
    session, settings = session_fixture()
    limits = settings.cv_range
    limits.min_span_V = 2
    settings.cv_range = limits
    proposal = session.suggest_cv_range(settings)
    assert proposal.status == native.CVProposalStatus.NeedsInput
    assert proposal.reasons and not proposal.candidates and not session.analysis_ids
    with pytest.raises(RuntimeError, match='Needs input'):
        session.preview_cv(settings)
    limits.manual_override = True
    limits.reason = 'Owner manual range after review'
    settings.cv_range = limits
    session.preview_cv(settings)
    assert session.accept_preview().ok
    path = tmp_path / 'auto-cv.caplab.json'
    assert session.execute(dict(operation='save_as', path=str(path))).ok
    reopened = native.Session()
    assert reopened.execute(dict(operation='open', path=str(path))).ok
    result = reopened.analysis(reopened.analysis_ids[-1])
    assert result.cv_settings.cv_range.manual_override
    assert result.cv_settings.cv_range.reason == limits.reason
    assert not result.cv_quality.admissible


def test_native_manual_and_legacy_adapter_share_physics():
    session, settings = session_fixture()
    session.preview_cv(settings)
    result = session.analysis(session.analysis_ids[-1])
    measurement = session.measurement(settings.measurement_id)
    data = dict(measurement.metadata, columns=measurement.columns, row_ids=measurement.row_ids)
    options = dict(type='CV', range_V=[-.6, .6], material='ProPho-compat', xd_source='manual', xd_manual_m=1e-6, xd_description='Independent reference')
    legacy = analyze_data(data, options)
    assert result.N_m3 == legacy['N_m3'] and result.V_int_V == legacy['V_int_V']
    np.testing.assert_array_equal(result.values['residuals'], legacy['residuals'])
    session.discard_preview()
    assert not session.has_analysis_draft and not session.analysis_ids


def test_stale_suggestion_and_preview_are_refused():
    session, settings = session_fixture()
    session.suggest_cv_range(settings)
    sample = session.measurement(settings.measurement_id).sample_id
    assert session.execute(dict(operation='area', sample_id=sample, area_m2=2e-6)).ok
    with pytest.raises(ValueError):
        session.preview_cv_candidate(0)
    session.preview_cv(settings)
    assert session.execute(dict(operation='area', sample_id=sample, area_m2=3e-6)).ok
    assert not session.accept_preview().ok
