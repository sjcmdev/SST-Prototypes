"""capauto1 phase A: typed C++ analysis vs the frozen pre-port Python implementation (tests/oracle).
Every ported function must agree to 1e-12 relative (scale-aware: residual-like arrays are measured against
the largest magnitude of the same array). The observed maxima are written to build/capauto1-parity.json."""
import json
import math
import sys
from pathlib import Path
import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parent / 'oracle'))
import analysis_oracle as old
import caplab.analysis as new
from caplab.importers import unwrap

FIX = Path(__file__).resolve().parents[2] / 'tests/fixtures/m2'
SAVED = unwrap(json.loads((FIX / 'samples_Cd_diffusion.json').read_text()))
REPORT = {}
TOLERANCE = 1e-12


def walk(a, b, path, worst):
    if isinstance(a, dict):
        assert isinstance(b, dict) and set(a) == set(b), f'{path}: keys {sorted(set(a) ^ set(b))}'
        for key in a:
            if key in ('inputs', 'settings', 'source_analyses', 'historical', 'plots'):
                continue
            walk(a[key], b[key], f'{path}/{key}', worst)
    elif isinstance(a, list):
        assert isinstance(b, list) and len(a) == len(b), f'{path}: length {len(a)} vs {len(b)}'
        numeric = [v for v in a if isinstance(v, float)]
        scale = max((abs(v) for v in numeric), default=0.)
        for i, (x, y) in enumerate(zip(a, b)):
            if isinstance(x, float) and isinstance(y, float):
                diff = abs(x - y) / max(abs(x), abs(y), scale, 1e-300)
                worst[0] = max(worst[0], diff)
                assert diff <= TOLERANCE, f'{path}[{i}]: {x!r} vs {y!r} (rel {diff:.3g})'
            else:
                walk(x, y, f'{path}[{i}]', worst)
    elif isinstance(a, float) and isinstance(b, float):
        diff = abs(a - b) / max(abs(a), abs(b), 1e-300)
        worst[0] = max(worst[0], diff)
        assert diff <= TOLERANCE, f'{path}: {a!r} vs {b!r} (rel {diff:.3g})'
    else:
        assert a == b, f'{path}: {a!r} vs {b!r}'


def compare(name, m, options, xd=None, tol=1e-12):
    # tol 1e-7 only where a QR polyfit / SG convolution replaces numpy lstsq: floating-point summation order, not a formula difference
    global TOLERANCE
    TOLERANCE = tol
    expected = old.legacy_values(old.analyze_data(m, options, xd))
    actual = new.legacy_values(new.analyze_data(m, options, xd))
    worst = [0.]
    walk(expected, actual, name, worst)
    for p_old, p_new in zip(expected_plots(old, m, options, xd), expected_plots(new, m, options, xd)):
        worst[0] = max(worst[0], plot_diff(p_old, p_new))
    REPORT[name] = worst[0]


def expected_plots(module, m, options, xd):
    return module.analyze_data(m, options, xd)['plots']


def plot_diff(a, b):
    assert (a['name'], a['x_label'], a['y_label'], a.get('log_x', False)) == (b['name'], b['x_label'], b['y_label'], b.get('log_x', False))
    assert len(a['curves']) == len(b['curves'])
    worst = 0.
    for ca, cb in zip(a['curves'], b['curves']):
        assert ca['name'] == cb['name'] and ca.get('fit', False) == cb.get('fit', False) and ca.get('candidates', False) == cb.get('candidates', False)
        for key in ('x', 'y'):
            x, y = np.asarray(ca[key], dtype=float), np.asarray(cb[key], dtype=float)
            assert x.shape == y.shape
            if x.size:
                worst = max(worst, float(np.max(np.abs(x - y) / np.maximum(np.max(np.abs(x)), 1e-300))))
    assert worst <= TOLERANCE, f"plot {a['name']}: {worst}"
    return worst


def sweep(f, c, rp=None, temperature=100, bias=0, mid=1):
    n = len(f)
    return dict(id=mid, sample_id=2, area_m2=1e-6, kind='FrequencySweep', variant='Cp_Rp', temperature_K=temperature, bias_V=bias,
                names=['f', 'C', 'Rp'], units=['Hz', 'F', 'Ohm'], source_rows=list(range(1, n + 1)), row_ids=list(range(11, 11 + n)),
                columns=[list(f), list(c), list(rp) if rp is not None else [1e6] * n])


def synthetic_sweep(n=48, shuffle=False, **kw):
    f = np.logspace(1, 6, n)
    i = np.arange(n)
    c = 2e-9 + 3e-9 / (1 + (f / 3e3) ** 2) + 4e-10 / (1 + (f / 8e4) ** 1.5) + 2e-12 * np.sin(1.7 * i)
    rp = 1e5 * (1 + .1 * np.cos(i))
    if shuffle:
        order = np.random.default_rng(3).permutation(n)
        f, c, rp = f[order], c[order], rp[order]
    return sweep(f.tolist(), c.tolist(), rp.tolist(), **kw)


@pytest.mark.parametrize('smoothing', [None, dict(method='Savitzky-Golay', window=7, degree=3), dict(method='Savitzky-Golay', window=11, degree=2),
                                       dict(method='Savitzky-Golay', window=47, degree=6)])
@pytest.mark.parametrize('shuffle', [False, True])
def test_as_synthetic(smoothing, shuffle):
    options = dict(type='AS')
    if smoothing:
        options['smoothing'] = smoothing
    compare(f'AS synthetic shuffle={shuffle} smoothing={smoothing and smoothing["window"]}', synthetic_sweep(shuffle=shuffle), options, tol=1e-6 if smoothing else 1e-12)


@pytest.mark.parametrize('index', range(len(SAVED['samples'])))
def test_as_saved_projects(index):
    sample = SAVED['samples'][index]
    a = sample['as_data'][0]
    m = sweep(a['freq'], a['Cp'], a['Rp'])
    compare(f'AS saved {sample["name"]}', m, dict(type='AS'))
    compare(f'AS saved SG {sample["name"]}', m, dict(type='AS', smoothing=dict(method='Savitzky-Golay', window=5, degree=2)))


def defect(points):
    return dict(id=42, sample_id=2, name='test defect', points=[dict(id=i + 100, measurement_id=None, row_id=None, temperature_K=t,
        frequency_Hz=f, provenance='fixture', enabled=True) for i, (t, f) in enumerate(points)])


def test_arrhenius_saved_defects_and_two_points():
    for sample in SAVED['samples']:
        for d in sample['defects']:
            if len(d['ft_points']) >= 2 and len({p[0] for p in d['ft_points']}) >= 2:
                compare(f'Arrhenius {sample["name"]}/{d["name"]}', None,
                        dict(type='Arrhenius', defect=defect(d['ft_points']), models=['omega-T2', 'ProPho-compat']))
    compare('Arrhenius two points', None, dict(type='Arrhenius', defect=defect([(100, 1e3), (150, 2e5)]), models=['omega-T2', 'ProPho-compat']))
    compare('Arrhenius gamma', None, dict(type='Arrhenius', defect=defect([(100, 1e3), (150, 2e5), (200, 3e6)]), gamma_cm_2_s_K_2=1.5e21, gamma_source='fixture'))


def raw(c1=-2e-10, c0=1e-9, groups=1, amplitude='peak'):
    x = np.array([0, .05, .1, .15, .2, .25])
    n = len(x)
    names, units = ['V_bias', 'deltaV', 'C'], ['V', 'V', 'F']
    deltav, cap, rows, gdef = [], [], [], []
    for g in range(groups):
        wiggle = 1e-13 * np.sin(5 * x + g)
        deltav += x.tolist()
        cap += (c0 * (1 + .1 * g) + c1 * x + 3e-11 * x * x + wiggle).tolist()
        ids = list(range(11 + g * n, 11 + (g + 1) * n))
        rows += ids
        gdef.append(dict(bias_V=-.2 * g, temperature_K=300, frequency_Hz=1000, row_ids=ids))
    return dict(id=1, sample_id=2, area_m2=1e-6, kind='DLCPRaw', temperature_K=300, frequency_Hz=1000, names=names, units=units,
                source_rows=list(range(1, len(rows) + 1)), row_ids=rows, columns=[[0.] * len(rows), deltav, cap],
                amplitude_definition=amplitude, constant_maximum_voltage=True, groups=gdef)


def dl_options(**kw):
    return {**dict(type='DLCPPolynomial', material='ProPho-compat', degree=2, xd_source='DLCP', xd_policy='nearest'), **kw}


@pytest.mark.parametrize('degree', [1, 2])
@pytest.mark.parametrize('amplitude', ['peak', 'RMS', 'peak-to-peak'])
@pytest.mark.parametrize('policy', ['block', 'nearest', 'linear'])
def test_dlcp(degree, amplitude, policy):
    groups = 3
    m = raw(groups=groups, amplitude=amplitude)
    o = dl_options(degree=degree, xd_policy=policy)
    if policy == 'block':
        o['xd_policy'] = 'block'
    if policy in ('linear', 'nearest'):
        m['groups'][0]['bias_V'] = .1  # target 0 lies between the -0.2 and 0.1 groups
    compare(f'DLCP degree={degree} {amplitude} {policy}', m, o, tol=1e-7)  # QR polyfit vs lstsq


def test_dlcp_manual_mask_and_range():
    m = raw(groups=2)
    o = dl_options(excluded_row_ids=[12, 17], range_amplitude_V=[0, .2])
    compare('DLCP mask+range', m, o, tol=1e-7)
    o = dict(type='DLCPPolynomial', material='ProPho-compat', degree=2, xd_source='manual', xd_manual_m=1e-6, xd_description='fixture')
    compare('DLCP manual xd', m, o, tol=1e-7)


def cv_measurement(mid=3):
    v = [-.4, -.2, 0, .2, .4]
    c = [7.688187052314086e-11, 8.42198694974315e-11, 9.416067662620894e-11, 1.0872738399443807e-10, 1.3316330592701198e-10]
    return dict(id=mid, sample_id=2, area_m2=1e-6, kind='CVSweep', temperature_K=300, frequency_Hz=1000, names=['V', 'C'], units=['V', 'F'],
                source_rows=[1, 2, 3, 4, 5], row_ids=[31, 32, 33, 34, 35], columns=[v, c])


def walter_options(**kw):
    return {**dict(type='Walter', V_b_V=1, E_F_eV=0, zeta_s_1_K_2=2 * math.pi * .01, B_s_1=2 * math.pi * 100, parameter_source='fixture',
                   emission_source='fixture', xd_source='manual', xd_manual_m=1e-6, xd_description='fixture'), **kw}


@pytest.mark.parametrize('compat', [False, True])
def test_walter_manual_and_cv_source(compat):
    m = synthetic_sweep(24, temperature=200, bias=0)
    model = 'ProPho-compat' if compat else 'Walter1996-linear-field'
    compare(f'Walter manual {model}', m, walter_options(model=model, frequency_range_Hz=[30, 5e5]))
    o = walter_options(model=model, material='ProPho-compat', xd_source='CV', as_bias_V=0, energy_range_eV=[-.5, .5], integration_range_eV=[-.2, .2])
    del o['xd_manual_m'], o['xd_description']
    compare(f'Walter CV source {model}', m, o, cv_measurement())
    two = [synthetic_sweep(24, temperature=150, bias=0, mid=1), synthetic_sweep(30, temperature=250, bias=0, mid=5)]
    o = walter_options(model=model, measurements=two, temperature_range_K=[100, 300], excluded_row_ids=[13])
    compare(f'Walter two temperatures {model}', two[0], o)


def test_walter_invalid_domain():
    o = walter_options(E_F_eV=2)
    compare('Walter invalid domain', synthetic_sweep(16, temperature=200), o)


def test_choose_width_matches():
    for policy, target in [('nearest', .05), ('linear', .05), ('block', 0.), ('nearest', 0.)]:
        v, w = [0., .1, .2, -.3], [1e-6, 2e-6, 3e-6, 4e-6]
        assert new.choose_width(v, w, target, policy) == old.choose_width(v, w, target, policy)
    for policy, target in [('linear', .5), ('block', .05), ('x', 0.)]:
        with pytest.raises(ValueError):
            old.choose_width([0., .1], [1e-6, 2e-6], target, policy)
        with pytest.raises(ValueError):
            new.choose_width([0., .1], [1e-6, 2e-6], target, policy)


def test_zz_write_report():
    out = Path(__file__).resolve().parents[4] / 'build' / 'capauto1-parity.json'
    out.parent.mkdir(exist_ok=True)
    out.write_text(json.dumps(dict(max_relative_difference=max(REPORT.values(), default=0.), tolerance=TOLERANCE, cases=REPORT), indent=2))
    print('capauto1 parity max relative difference', max(REPORT.values(), default=0.))
