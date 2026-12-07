"""Run with JsonBoundaryBench.DISABLED_CapLab, never the normal gate."""
import json
import os
import sys
import hashlib
from pathlib import Path
import numpy as np
import sst_caplab as api
import jsonmeas_native as native
from bench import measure

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'python'))
sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'Core/ScientificRuntime/Python'))
if not getattr(api,'benchmark_leaf',False):
    from caplab.analysis import analyze
    from caplab import execute

case = os.environ.get('JSONMEAS_CASE', 'fit')
if case == 'fit':
    n = 1024
    x = np.linspace(-.4, .4, n)
    eps = 10*8.8541878188e-12
    c = np.sqrt(1.602176634e-19*eps*1e21*1e-12/(2*(.8-x)))
    y = (1e-6/c)**2
    xl, yl = x.tolist(), y.tolist()
    raw = api.cv_linear_fit(xl, yl)
    expected = json.loads(raw)
    (Path(os.environ['JSONMEAS_OUT'])/'cap-cv.science.json').write_text(json.dumps(dict(
        points=n,input_sha256=hashlib.sha256(x.tobytes()+y.tobytes()).hexdigest(),result=expected,
        exact_binding_extracted=getattr(api,'benchmark_leaf',False))),encoding='utf-8')
    def check(name, value):
        if name.endswith('tolist'):
            assert value == (xl, yl)
        elif name.endswith('decode') or name.endswith('full_fit'):
            assert value == expected
        elif name.endswith('binding'):
            assert json.loads(value) == expected
        else:
            assert value == (expected['slope'], expected['intercept'],tuple(expected['covariance']),expected['dof'], expected['sum_squared_residuals'])
    measure({'cap.cv.tolist': lambda: (x.tolist(), y.tolist()),
             'cap.cv.kernel_array': lambda: native.cv_array(x, y),
             'cap.cv.kernel_array_aa': lambda: native.cv_array(x, y),
             'cap.cv.vector_kernel': lambda: native.cv_vector(xl, yl),
             'cap.cv.binding': lambda: api.cv_linear_fit(xl, yl),
             'cap.cv.decode': lambda: json.loads(raw),
             'cap.cv.full_fit': lambda: json.loads(api.cv_linear_fit(x.tolist(), y.tolist()))},
            inner=100, check=check, points=n, numeric_bytes=16*n, output_bytes=len(raw.encode()))
    if hasattr(api, 'cv_fit'):
        def typed_check(name, result):
            assert result.as_dict() == expected
        measure({'cap.cv.typed_fit': lambda: api.cv_fit(x, y),
                 'cap.cv.typed_fit_aa': lambda: api.cv_fit(x, y)}, inner=100,
                check=typed_check, points=n, numeric_bytes=16*n)
    m = dict(id=1, sample_id=2, area_m2=1e-6, kind='CVSweep', temperature_K=300,
             frequency_Hz=1000, names=['V', 'C'], units=['V', 'F'],
             source_rows=list(range(1,n+1)), row_ids=list(range(1,n+1)), columns=[xl,c.tolist()])
    options = dict(type='CV', material='ProPho-compat', range_V=[-.4,.4],
                   xd_source='manual', xd_manual_m=1e-6, xd_description='fixed benchmark')
    def science(name, result):
        assert abs(result['V_b_V']-.8) < 1e-6
        assert abs(result['N_m3']/1e21-1) < 1e-6
    if not getattr(api,'benchmark_leaf',False):
        measure({'cap.cv.analysis': lambda: analyze(m, options)}, repeats=5, check=science, points=n)
else:
    n = {'small':128, 'typical':10000, 'large':100000}[case]
    text = native.project_fixture(n)
    project = json.loads(text)
    request = dict(operation='select', selection=dict(kind='sample', id=project['samples'][0]['id']))
    rtext = json.dumps(request, allow_nan=False)
    result = execute(project, request)
    assert result['ok'], result
    reference = result['project']
    def check(name, value):
        if name.endswith('full'):
            assert value['ok'] and value['project'] == reference
        elif name.endswith('native'):
            assert json.loads(value) == project
        elif name.endswith('encode'):
            assert json.loads(value) == project
        else:
            assert value == result
    raw = api.execute(text, rtext)
    prefix = f'cap.execute.{case}'
    measure({prefix+'.encode': lambda: json.dumps(project, allow_nan=False),
             prefix+'.roundtrip_native': lambda: native.project_roundtrip(text),
             prefix+'.decode': lambda: json.loads(raw),
             prefix+'.full': lambda: execute(project, request)}, check=check,
            points=n, numeric_bytes=24*n, input_bytes=len(text.encode()), output_bytes=len(raw.encode()))
    if hasattr(api, 'Session'):
        session = api.Session.from_dict(project)
        assert session.execute(request).ok
        def live_check(name, result):
            assert result.ok and 'project' not in result.details and 'workspace' not in result.details
            assert session.to_dict() == reference
        measure({prefix+'.live': lambda: session.execute(request),
                 prefix+'.live_aa': lambda: session.execute(request)}, check=live_check,
                points=n, numeric_bytes=24*n, project_snapshot_requested=False)
