import json
import math
import shutil
from pathlib import Path

import pytest
import sunsvoclab as sv

EXAMPLES = Path(__file__).resolve().parents[2] / 'example-data/R072'
INPUTS = dict(thickness_cm=2e-4, generation_cm3_s=1e21, jsc_A_cm2=.035)


def synthetic():
    suns = [10**(-3+4*i/119) for i in range(120)]
    return dict(suns=suns, voltage_V=[sv.recombination_voltage(s, 1e7, 1e10, INPUTS) for s in suns])


def test_model_fit_and_strict_json():
    r = sv.analyze(synthetic(), INPUTS)
    assert r['ok'], r
    assert r['recombination']['ri0_plus_rb0_cm2_s'] == pytest.approx(1e7, rel=1e-7)
    assert r['recombination']['rd0_cm2_s'] == pytest.approx(1e10, rel=1e-7)
    assert r['recombination']['covariance_available']
    json.dumps(r, allow_nan=False)


def test_both_bisections_and_threshold():
    d = synthetic()
    for i in range(20): d['voltage_V'][i] += .1
    for i in range(98, 120): d['voltage_V'][i] += .15 * (1 if i % 2 else -1)
    r = sv.analyze(d, INPUTS | dict(chi2_max_V2=1e-9))
    assert r['ok'], r
    assert (r['range']['begin'], r['range']['end_exclusive']) == (20, 98)
    assert 0 < r['range']['upper_steps'] <= 8
    assert 0 < r['range']['lower_steps'] <= 8


def test_manual_range():
    d = synthetic()
    r = sv.analyze(d, INPUTS | dict(automatic=False, lower_suns=d['suns'][30], upper_suns=d['suns'][90]))
    assert r['ok'], r
    assert (r['range']['begin'], r['range']['end_exclusive']) == (30, 91)


@pytest.mark.parametrize('inputs', [dict(temperature_K=0), dict(thickness_cm=-1), dict(chi2_max_V2=0)])
def test_typed_errors(inputs):
    r = sv.analyze(synthetic(), INPUTS | inputs)
    assert not r['ok']
    assert isinstance(r['error']['code'], int)
    json.dumps(r, allow_nan=False)


def test_all_twelve_and_real_jeq():
    paths = sorted(EXAMPLES.rglob('*-SunsVoc'))
    assert len(paths) == 12
    rows = sv.batch(paths)
    for row in rows:
        r = row['result']
        assert r['ok'], row
        assert r['diode']['converged']
        assert r['jeq_rms_A_cm2'] < 1e-6
        assert r['recombination']['ri0_plus_rb0_cm2_s'] is None
        json.dumps(row, allow_nan=False)
    r = rows[0]['result']
    assert r['file_jsc_A_cm2'] == pytest.approx(.035, abs=1e-6)
    assert r['pff'] == pytest.approx(.728720895, abs=1e-7)
    assert r['efficiency'] == pytest.approx(.116039948, abs=1e-7)


def test_ideality_of_known_diode():
    d = synthetic()
    d['voltage_V'] = [sv.diode_voltage(s, 1.45, 2e-10, INPUTS) for s in d['suns']]
    r = sv.analyze(d, INPUTS)
    assert r['ok'], r
    assert r['diode']['n'] == pytest.approx(1.45, abs=1e-6)
    assert all(abs(m-1.45) < .001 for m in r['ideality'])


def test_bad_import_and_no_data():
    assert not sv.import_file('does-not-exist')['ok']
    assert not sv.analyze(dict(suns=[], voltage_V=[]), INPUTS)['ok']
    with pytest.raises(sv.AnalysisError):
        sv.recombination_voltage(-1, 1e7, 1e10, INPUTS)


def test_project_session_uses_command_jobs_and_roundtrips(tmp_path):
    session = sv.Session()
    assert session.execute(dict(operation='preview', paths=[str(EXAMPLES)]))['ok']
    assert len(session.preview()) == 12
    assert session.state()['measurements'] == []
    state = session.accept_preview([True]*12)
    assert len(state['samples']) == 4
    assert len(state['measurements']) == 12
    assert session.execute(dict(operation='undo'))['measurements'] == []
    assert len(session.execute(dict(operation='redo'))['measurements']) == 12
    assert session.set_inputs('m1', INPUTS)['ok']
    assert session.set_inputs('m1', dict(temperature_K=300.0))['ok']
    assert session.state()['measurements'][0]['inputs']['thickness_cm'] == INPUTS['thickness_cm']
    assert session.execute(dict(operation='analyze'))['ok']
    result = session.result('m1')
    assert result['ok'] and not result['stale']
    assert result['recombination']['ri0_plus_rb0_cm2_s'] is not None
    project = str(tmp_path / 'measurement.svoc')
    assert session.execute(dict(operation='save', path=project))['ok']
    assert session.execute(dict(operation='export', path=str(tmp_path/'summary.csv'), csv=True))['ok']
    assert session.execute(dict(operation='export_curve', path=str(tmp_path/'curves.tsv'), measurement='m1'))['ok']
    restored = sv.Session()
    assert restored.execute(dict(operation='open', path=project))['ok']
    assert len(restored.state()['measurements']) == 12
    assert restored.result('m1')['range'] == result['range']
    json.dumps(restored.state(), allow_nan=False)
    assert not restored.execute(dict(operation='unknown'))['ok']


def test_unicode_file_folder_project_and_nul_guard(tmp_path):
    folder = tmp_path / 'żółć-太阳'
    folder.mkdir()
    measurement = folder / 'pomiar-太阳-SunsVoc'
    shutil.copyfile(next(EXAMPLES.rglob('*-SunsVoc')), measurement)
    imported = sv.import_file(str(measurement))
    assert imported['ok'], imported
    session = sv.Session()
    assert session.execute(dict(operation='preview', paths=[str(folder)]))['ok']
    session.accept_preview([True])
    state = session.state()
    assert state['samples'][0]['name'] == folder.name
    assert state['measurements'][0]['name'] == measurement.name
    project = tmp_path/'projekt-太阳.svoc'
    assert session.execute(dict(operation='save', path=str(project)))['ok']
    restored = sv.Session()
    assert restored.execute(dict(operation='open', path=str(project)))['ok']
    assert restored.state()['samples'][0]['name'] == folder.name
    assert not sv.import_file('bad\0-SunsVoc')['ok']
    assert not session.execute(dict(operation='save', path=str(project)+'\0suffix'))['ok']
