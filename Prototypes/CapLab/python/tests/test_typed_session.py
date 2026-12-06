"""The headless live session uses Core commands and immutable NumPy ownership."""
import gc
import json
from pathlib import Path
import numpy as np
import pytest
import sst_caplab as native
from caplab import execute

FIXTURE = Path(__file__).resolve().parents[2] / 'tests/fixtures/plmrg1-synthetic.caplab.json'


def session_fixture():
    return native.Session.from_dict(json.loads(FIXTURE.read_text(encoding='utf-8')))


def test_live_execute_does_not_use_project_text_and_keeps_undo(monkeypatch):
    session = session_fixture()
    before = session.to_dict()
    sample = before['samples'][0]['id']
    def forbidden(*args, **kwargs):
        raise AssertionError('live operation crossed a text adapter')
    monkeypatch.setattr(json, 'dumps', forbidden)
    monkeypatch.setattr(json, 'loads', forbidden)
    monkeypatch.setattr(native, 'execute', forbidden)
    result = execute(session, dict(operation='tree', edit=dict(action='rename_sample', sample_id=sample, name='typed')))
    assert isinstance(result, native.CommandResult) and result.ok
    assert 'project' not in result.details and 'workspace' not in result.details
    assert session.to_dict()['samples'][0]['name'] == 'typed'
    assert session.undo()
    assert session.to_dict() == before
    assert session.redo()
    assert session.to_dict()['samples'][0]['name'] == 'typed'
    assert execute(session, dict(operation='select', selection=dict(kind='sample', id=sample))).ok


def test_column_and_measurement_arrays_outlive_session_and_edits():
    session = session_fixture()
    project = session.to_dict()
    measurement_id = project['sweeps'][0]['id']
    measurement = session.measurement(measurement_id)
    assert isinstance(measurement, native.Measurement)
    values = measurement.columns[0]
    row_ids = measurement.row_ids
    assert isinstance(values, np.ndarray) and values.dtype == np.float64
    assert row_ids.dtype == np.uint64 and not values.flags.writeable and not row_ids.flags.writeable
    assert measurement.units == ['Hz', 'F', 'Ohm']
    expected = values.copy()
    column = session.column(project['sweeps'][0]['frequency'])
    assert np.shares_memory(column, values)
    with pytest.raises(ValueError):
        values[0] = 123
    assert session.execute(dict(operation='new')).ok
    del session, measurement
    gc.collect()
    np.testing.assert_array_equal(values, expected)
    np.testing.assert_array_equal(column, expected)
    assert len(row_ids) == len(values)


def test_typed_cv_parity_units_errors_and_covariance_lifetime():
    x = np.linspace(-.4, .4, 1024)
    y = 2.5 - 3*x
    fit = native.cv_fit(x, y)
    assert isinstance(fit, native.CvFit)
    legacy = json.loads(native.cv_linear_fit(x.tolist(), y.tolist()))
    assert fit.as_dict() == legacy
    assert fit.slope_unit == 'm^4/(F^2 V)' and fit.x_unit == 'V' and fit.y_unit == 'm^4/F^2'
    covariance = fit.covariance
    assert not covariance.flags.writeable
    del fit
    gc.collect()
    np.testing.assert_array_equal(covariance, legacy['covariance'])
    for bad_x, bad_y in [(np.ones(3), np.ones(3)), (x, y[:-1]), (np.array([0., np.nan]), np.ones(2))]:
        with pytest.raises(ValueError):
            native.cv_fit(bad_x, bad_y)
    with pytest.raises(RuntimeError):
        native.cv_linear_fit([1., 1.], [1., 1.])


@pytest.mark.parametrize('compat', [False, True])
def test_typed_arrhenius_parity_and_units(compat):
    t = np.linspace(180., 330., 30)
    rates = 8e7 * (1 if compat else t*t) * np.exp(-.32/(8.617333262145e-5*t))
    fit = native.fit_arrhenius(t, rates, compat)
    legacy = json.loads(native.arrhenius_fit(t.tolist(), rates.tolist(), compat))
    assert isinstance(fit, native.ArrheniusFit)
    assert fit.E_a_eV == legacy['E_a_eV'] and fit.prefactor == legacy['prefactor']
    assert fit.prefactor_unit == ('Hz' if compat else 's^-1 K^-2')
    np.testing.assert_array_equal(fit.inverse_temperature_K, legacy['inverse_temperature_K'])
    np.testing.assert_array_equal(fit.log_rate, legacy['log_rate'])
    assert not fit.inverse_temperature_K.flags.writeable
    values = fit.log_rate
    del fit
    gc.collect()
    np.testing.assert_array_equal(values, legacy['log_rate'])
    with pytest.raises(RuntimeError):
        native.arrhenius_fit([300., 300.], [1., 2.], compat)


def test_typed_errors_and_failed_operation_leave_live_project():
    session = session_fixture()
    before = session.to_dict()
    result = session.execute(dict(operation='tree', edit=dict(action='rename_sample', sample_id=999999, name='missing')))
    assert not result.ok and isinstance(result.error, native.OperationError) and result.error.code
    assert session.to_dict() == before
    assert session.execute(dict(operation='workspace')).ok


def test_analysis_jobs_receive_arrays_and_return_typed_results(monkeypatch):
    import caplab.analysis as analysis
    session = session_fixture()
    measurement_id = session.to_dict()['sweeps'][0]['id']
    original = analysis.analyze_data
    calls = []
    def checked(m, *args, **kwargs):
        assert all(isinstance(c, np.ndarray) and not c.flags.writeable for c in m['columns'])
        assert isinstance(m['row_ids'], np.ndarray) and not m['row_ids'].flags.writeable
        calls.append(m['id'])
        return original(m, *args, **kwargs)
    def forbidden(*args, **kwargs):
        raise AssertionError('analysis used JSON text')
    monkeypatch.setattr(analysis, 'analyze_data', checked)
    monkeypatch.setattr(json, 'dumps', forbidden)
    monkeypatch.setattr(json, 'loads', forbidden)
    for _ in range(2):
        result = session.execute(dict(operation='analyze', settings=dict(type='AS', measurement_id=measurement_id)))
        assert result.ok, result.error.message if result.error else ''
    assert calls == [measurement_id, measurement_id]
    result = session.analysis(session.analysis_ids[-1])
    assert isinstance(result, native.AnalysisResult) and result.type == 'AS' and result.status == 'valid'
    frequency = result.values['frequency_Hz']
    assert isinstance(frequency, np.ndarray) and not frequency.flags.writeable
    inputs = result.inputs[0].columns[0]
    del session, result
    gc.collect()
    assert np.all(np.isfinite(frequency)) and np.all(np.isfinite(inputs))


def test_live_preview_draft_is_rejected_after_edit():
    session = session_fixture()
    project = session.to_dict()
    measurement = project['sweeps'][0]['id']
    result = session.execute(dict(operation='analyze', settings=dict(type='AS', measurement_id=measurement, preview=True)))
    assert result.ok and result.details['has_analysis_draft']
    assert not session.to_dict()['analyses']
    assert session.execute(dict(operation='tree', edit=dict(action='rename_sample', sample_id=project['samples'][0]['id'], name='edited'))).ok
    result = session.execute(dict(operation='accept_preview'))
    assert not result.ok
    assert not session.to_dict()['analyses']


def test_native_preview_reimport_and_accept_preserve_array_owners(tmp_path):
    path = tmp_path / 'typed_300K.dat'
    path.write_text('100 3e-9 1e6\n1000 2e-9 1e6\n10000 1e-9 1e6', encoding='utf-8')
    session = native.Session()
    options = dict(profile='lab_as_cp_rp', temperature_K=300, area_m2=1e-6)
    preview = session.execute(dict(operation='preview', path=str(path), options=options, validate=True))
    assert preview.ok
    source = session.sources[0]
    assert isinstance(source, native.ImportSource) and source.error is None
    imported = source.preview.samples[0].measurements[0] if source.preview.bundle else source.preview.measurement
    assert len(imported.columns) == 3
    assert all(isinstance(c, np.ndarray) and not c.flags.writeable for c in imported.columns)
    assert session.execute(dict(operation='import', path=str(path), options=options)).ok
    project = session.to_dict()
    mid = (project['sweeps'] or project['measurements'])[0]['id']
    old_values = session.measurement(mid).columns[1]
    path.write_text('100 4e-9 1e6\n1000 2e-9 1e6\n10000 1e-9 1e6', encoding='utf-8')
    result = session.execute(dict(operation='reimport', measurement_id=mid))
    assert result.ok and result.details['has_source_draft']
    diff = session.source_diff
    assert isinstance(diff, native.SourceDiff) and diff.measurement_id == mid
    assert diff.changes.changed_cells > 0 and diff.units == ['Hz', 'F', 'Ohm']
    assert session.execute(dict(operation='accept_source')).ok
    assert session.measurement(mid).columns[1][0] == 4e-9
    assert old_values[0] == 3e-9
    assert session.undo() and session.measurement(mid).columns[1][0] == 3e-9


def test_wrong_thread_request_does_not_cancel_the_live_job(monkeypatch):
    from concurrent.futures import ThreadPoolExecutor
    from threading import Event
    import caplab.analysis as analysis
    session = session_fixture()
    mid = session.to_dict()['sweeps'][0]['id']
    started, release = Event(), Event()
    original = analysis.analyze_data
    def held(*args, **kwargs):
        started.set()
        assert release.wait(5)
        return original(*args, **kwargs)
    def wrong_thread():
        assert started.wait(5)
        try:
            result = session.execute(dict(operation='workspace'))
            assert not result.ok and result.error.code == 'invalid_request'
            assert 'Core main thread' in result.error.message
        finally:
            release.set()
    monkeypatch.setattr(analysis, 'analyze_data', held)
    with ThreadPoolExecutor(max_workers=1) as pool:
        check = pool.submit(wrong_thread)
        result = session.execute(dict(operation='analyze', settings=dict(type='AS', measurement_id=mid)))
        check.result(timeout=5)
    assert result.ok


def test_analysis_buffers_share_native_owner_and_outlive_session():
    session = session_fixture()
    sample = session.to_dict()['samples'][0]['id']
    result = session.execute(dict(operation='edit_circuit', edit=dict(
        action='create', sample_id=sample, name='native', topology='R0-C0')))
    assert result.ok, result.details
    circuit = session.to_dict()['circuits'][-1]['id']
    result = session.execute(dict(operation='simulate', settings=dict(
        circuit_id=circuit, temperature_K=300., bias_V=0., frequency_Hz=[1., 10., 100.])))
    assert result.ok, result.details
    aid = session.analysis_ids[-1]
    analysis = session.analysis(aid)
    values = analysis.values['model_ReZ_Ohm']
    expected = analysis.as_dict()['model_ReZ_Ohm']
    assert isinstance(values, np.ndarray) and values.dtype == np.float64
    assert not values.flags.writeable
    assert np.shares_memory(values, session.analysis(aid).values['model_ReZ_Ohm'])
    assert session.undo() and aid not in session.analysis_ids
    assert session.redo() and aid in session.analysis_ids
    np.testing.assert_array_equal(values, session.analysis(aid).values['model_ReZ_Ohm'])
    assert session.execute(dict(operation='new')).ok
    del analysis, session
    gc.collect()
    np.testing.assert_array_equal(values, expected)


def test_legacy_null_smoothing_and_constant_source_survive_native_analysis():
    session = session_fixture()
    mid = session.to_dict()['sweeps'][0]['id']
    result = session.execute(dict(operation='analyze', settings=dict(
        type='AS', measurement_id=mid, smoothing=None,
        constants=dict(source='legacy calibration'))))
    assert result.ok, result.details
    saved = session.to_dict()
    settings = saved['analyses'][-1]['settings']
    assert settings['smoothing'] is None
    assert settings['constants']['source'] == 'legacy calibration'
    assert session.analysis(session.analysis_ids[-1]).values['settings']['constants']['source'] == 'legacy calibration'
    assert native.Session.from_dict(saved).to_dict() == saved
