"""capauto2 step 3: AS peak quality gate + multi-Gaussian fit through the native (typed) analysis, headless dict edge."""
import numpy as np
import pytest
from caplab.admittance import analyze_as


def debye_sweep(relaxations, noise_c, temperature=200.0, seed=5):
    # C(f) = C_inf + sum dC_k/(1+(f/f_k)^2); -dC/dln f is sech^2-shaped, symmetric in ln f about f_k.
    rng = np.random.default_rng(seed)
    f = 1e2 * (1e5 ** (np.arange(60) / 59))
    c = np.full_like(f, 1e-9)
    for fk, dc in relaxations:
        c += dc / (1 + (f / fk) ** 2)
    c += noise_c * rng.standard_normal(f.size)
    return dict(id=1, sample_id=2, kind='FrequencySweep', variant='C_G', temperature_K=temperature,
                names=['f', 'C', 'G'], units=['Hz', 'F', 'S'], source_rows=list(range(1, 61)),
                row_ids=list(range(11, 71)), columns=[f.tolist(), c.tolist(), [1e-6] * 60])


def run(m, **extra):
    return analyze_as(m, dict(type='AS', measurement_id=1, **extra))


def test_peak_filter_marks_rejected_and_keeps_legacy_candidates_without_it():
    m = debye_sweep([(2e3, 1e-9), (3e5, 8e-10)], 2e-12)
    legacy = run(m)
    assert 'gaussian_fit' not in legacy and all('accepted' not in c for c in legacy['candidates'])
    filtered = run(m, peak_detection=dict(min_snr=5, min_width_decades=0.2, min_persistence=1, max_peaks=8))
    accepted = [c for c in filtered['candidates'] if c['accepted']]
    assert len(accepted) == 2 and filtered['peak_noise_sigma_F'] > 0
    assert all(c['snr'] >= 5 and c['reason'] for c in filtered['candidates'])
    assert sorted(round(c['frequency_Hz'] / 100) * 100 for c in accepted)[0] == pytest.approx(2e3, rel=0.1)


def test_gaussian_fit_bic_manual_remove_and_sigma_to_arrhenius():
    m = debye_sweep([(2e3, 1e-9), (3e5, 8e-10)], 2e-12)
    auto = run(m, gaussian_fit=dict(spectrum='-dC/dlnf', max_components=4))
    fit = auto['gaussian_fit']
    assert fit['status'] == 'ok' and fit['components_selected'] == 2 and fit['selection'] == 'BIC'
    ft = [c['frequency_Hz'] for c in fit['components']]
    assert ft[0] == pytest.approx(2e3, rel=0.03) and ft[1] == pytest.approx(3e5, rel=0.03)
    assert all(c['ln_frequency_standard_error'] > 0 for c in fit['components'])
    manual = run(m, gaussian_fit=dict(spectrum='-dC/dlnf', component_frequencies_Hz=[ft[1]]))
    assert manual['gaussian_fit']['components_selected'] == 1 and manual['gaussian_fit']['selection'] == 'manual'
    # Gaussian components become candidates that carry sigma(ln f); the Arrhenius fit then weights by it.
    sigma = [c for c in auto['candidates'] if c['provenance'].startswith('Gaussian component')][0]['ln_frequency_standard_error']
    k_b = 8.617333262e-5
    points = [dict(id=100 + i, measurement_id=None, row_id=None, temperature_K=t, enabled=True, provenance='gaussian',
                   frequency_Hz=1e10 * t * t * np.exp(-0.30 / (k_b * t)) / (2 * np.pi), ln_frequency_standard_error=sigma)
              for i, t in enumerate([180, 195, 210, 225, 240])]
    arrhenius = analyze_as(None, dict(type='Arrhenius', models=['omega-T2'],
                                      defect=dict(id=42, sample_id=2, name='gaussian defect', points=points)))
    f = arrhenius['fits'][0]
    assert f['E_a_eV'] == pytest.approx(0.30, abs=1e-6) and 'absolute' in f['covariance_scaling']
    assert f['E_a_standard_error_eV'] > 0


def test_unknown_spectrum_is_refused():
    with pytest.raises(Exception, match='spectrum'):
        run(debye_sweep([(2e3, 1e-9)], 2e-12), gaussian_fit=dict(spectrum='nonsense'))
