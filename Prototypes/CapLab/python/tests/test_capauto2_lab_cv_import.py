"""capauto2 step 1: lab C-V program .dat import (area/T/f/eps_r/name from the header, instrument x/N kept as comparison series)."""
from pathlib import Path
import numpy as np
import pytest
import sst_caplab
from caplab import project_from_preview
from caplab.analysis import analyze
from caplab.importers import import_preview, parse_measurement

FIX = Path(__file__).resolve().parents[2] / 'tests/fixtures/lab_cv'
FILES = sorted(FIX.glob('cv_100E+3Hz_295K_7_Cell_*.dat'))
Q, EPS0 = 1.602176634e-19, 8.8541878128e-12


def emit(*parts):
    """print plus an append to %TEMP%/capauto2_owner_numbers.txt (embedded pytest hides stdout of passing tests)."""
    import tempfile
    line = ' '.join(str(x) for x in parts)
    print(line)
    with open(Path(tempfile.gettempdir()) / 'capauto2_owner_numbers.txt', 'a', encoding='utf-8') as f:
        f.write(line + '\n')


def text(path):
    return path.read_text(encoding='utf-8')


def test_three_owner_files_present():
    assert len(FILES) == 3


@pytest.mark.parametrize('path', FILES, ids=lambda p: p.stem)
def test_import_header_and_columns(path):
    preview = import_preview(text(path), str(path), options=dict(profile='auto'))
    sample = preview['samples'][0]
    m = sample['measurements'][0]
    assert m['profile'] == 'lab_cv_dat' and m['kind'] == 'CVSweep' and m['variant'] == 'V_C'
    assert sample['name'] == path.stem.split('_7_')[1] and sample['area_m2'] == pytest.approx(47.5e-6)
    assert m['temperature_K'] == pytest.approx(295.12) and m['frequency_Hz'] == pytest.approx(1e5)
    assert m['eps_r'] == 10 and m['wait_ms'] == 0 and m['metadata_conflicts'] == []
    assert m['names'] == ['V', 'C', 'x_instrument', 'N_instrument']
    assert m['units'] == ['V', 'F', 'm', 'm^-3'] and len(m['columns'][0]) == 57
    raw = np.loadtxt(path, skiprows=3)
    np.testing.assert_allclose(m['columns'][0], raw[:, 0])
    np.testing.assert_allclose(m['columns'][1], raw[:, 1], rtol=1e-15)
    assert [q['reason'] for q in m['quality']] == (['nonpositive_C'] if path.stem.endswith('Cell_3') else [])
    np.testing.assert_allclose(m['columns'][2], raw[:, 3] * 1e-6, rtol=1e-15)  # um -> m
    np.testing.assert_allclose(m['columns'][3], raw[:, 4] * 1e6, rtol=1e-15)   # cm^-3 -> m^-3
    np.testing.assert_array_equal(m['source_columns'][3], raw[:, 4])
    project = project_from_preview(preview)
    assert project['measurements'][0]['metadata']['kind'] == 'CVSweep'


def test_explicit_profile_and_refusals():
    t = text(FILES[0])
    assert parse_measurement(t, 'x.dat', 'lab_cv_dat')['area_m2'] == pytest.approx(47.5e-6)
    assert not sst_caplab.looks_like_lab_cv_dat('f\tC\tRp\n1\t2\t3\n')
    with pytest.raises(ValueError, match='Needs input'):
        parse_measurement(t.replace('Area\t47.500E+0\tmm^2', 'Area\t47.500E+0\tfurlong'), 'x.dat', 'lab_cv_dat')
    with pytest.raises(ValueError, match='Needs input'):
        parse_measurement(t.replace('rEspilon\t10.000E+0', 'rEspilon\t0'), 'x.dat', 'lab_cv_dat')


@pytest.mark.parametrize('path', FILES, ids=lambda p: p.stem)
def test_capacitance_n_vs_instrument_profile(path):
    """CapLab linear A^2/C^2 fit over U in [-1, 0] V against the instrument N(x) in the same window."""
    m = parse_measurement(text(path), str(path), 'lab_cv_dat')
    n = len(m['columns'][0])  # full file, including Cell_3's C <= 0 row: the analysis excludes it itself (nonpositive_C)
    data = dict(m, columns=m['columns'], row_ids=list(range(1, n + 1)))
    o = dict(type='CV', material='project', range_V=[-1., 0.], xd_source='CV', as_bias_V=0.,
             project_material=dict(eps_r=m['eps_r'], source='lab file rEspilon', reference_band='compat', N_ref_m3=1e24))
    r = analyze(data, o)
    v, c, x, ni = (np.asarray(col) for col in m['columns'])
    window = (v >= -1) & (v <= 0)
    instrument = float(np.median(ni[window]))
    # instrument depth x = eps*A/C agrees with the depletion width from C to better than 1e-4
    good = c > 0
    w = m['eps_r'] * EPS0 * m['area_m2'] / c
    np.testing.assert_allclose(w[good], x[good], rtol=1e-4)
    ratio = r['N_m3'] / instrument
    emit(path.stem, 'N_CapLab=%.3e cm^-3' % (r['N_m3'] * 1e-6), 'N_instrument(median)=%.3e cm^-3' % (instrument * 1e-6), 'ratio=%.3f' % ratio)
    assert 0.6 < ratio < 1.5


@pytest.mark.parametrize('path', FILES, ids=lambda p: p.stem)
def test_auto_cv_range_on_owner_files(path):
    """Ranking 1 on the real lab files: the proposal is either refused with reasons or admissible, with errors and spread shown."""
    import sst_caplab as native
    preview = import_preview(text(path), str(path), options=dict(profile='auto'))
    project = project_from_preview(preview)
    session = native.Session.from_dict(project)
    settings = native.CVSettings()
    settings.measurement_id = project['measurements'][0]['id']
    settings.material = 'ProPho-compat'  # eps_r = 10 = the file's rEspilon
    settings.xd_source = 'manual'
    settings.xd_manual_m = 1e-6
    settings.xd_description = 'owner-file smoke; x_d not used by the range proposal'
    settings.range_V = [-2., .8]
    settings.cv_range = native.CVRangeSettings()
    proposal = session.suggest_cv_range(settings)
    emit(path.stem, 'status', proposal.status, 'windows', proposal.scanned_windows, 'reasons', list(proposal.reasons)[:3])
    for c in proposal.candidates:
        emit(path.stem, 'range', list(c.settings.range_V), 'N=%.3e m^-3' % c.N_m3, 'SE', c.N_standard_error_m3, 'Vint', c.V_int_V, 'SE', c.V_int_standard_error_V, 'extrapolation', c.extrapolation_V)
        assert c.quality.admissible and -2. <= c.settings.range_V[0] < c.settings.range_V[1] <= .8
        assert c.N_standard_error_m3 is not None and c.N_standard_error_m3 > 0
    if proposal.status == native.CVProposalStatus.Ready:
        assert proposal.N_spread_relative >= 0
        emit(path.stem, 'selection spread: N %.3g %%, Vint %.3g V' % (100 * proposal.N_spread_relative, proposal.V_int_spread_V))
    else:
        assert not proposal.candidates and proposal.reasons
