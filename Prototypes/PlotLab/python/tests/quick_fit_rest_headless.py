"""Known answers through Quick Fit's native command/job path, no Python fitter."""
import json
import os
from pathlib import Path
import numpy as np
from sst_plotlab import WorksheetSession
from sst_plotlab.analysis import NamedModel
from sst_plotlab.worksheet import plot, PlotLabError

run = Path(os.environ['PLGAD3_RUN'])
s = WorksheetSession()
p = s.project

def data(name, values, domain=None):
    domain = np.linspace(-2, 2, 41) if domain is None else np.asarray(domain)
    sheet = p.sheets.new(name)
    x = sheet.add_column('X', domain, units='s', role='X')
    y = sheet.add_column('Y', values, units='V', role='Y')
    layer = plot(x, y).layers[0]
    r = layer.set_range(x_range_x_units=(float(domain.min()), float(domain.max())),
                        curve_ids=[layer.curves[0].id], quick_fit=True)
    return sheet, x, y, layer, r

for degree in range(2, 6):
    t = np.linspace(-2, 2, 41)
    values = sum((j+1)*t**j for j in range(degree+1))
    sheet, x, y, layer, r = data(f'Polynomial {degree}', values, t)
    r.update(operation='polynomial', degree=degree, find_y_at_x_x_units=0.)
    result = r.fit()['items'][0]
    np.testing.assert_allclose(result['parameter_values_parameter_units'], np.arange(1, degree+2), atol=1e-10)
    assert abs(result['find_y_y_units']-1) < 1e-10
    params = [dict(name=f'a{j}', units=result['parameters'][j]['units'], start_parameter_units=j+1, fixed=(j==0)) for j in range(degree+1)]
    params[1]['start_parameter_units'] = 1.
    r.update(parameters=params)
    fixed = r.fit(save=True)['items'][0]
    assert fixed['parameter_values_parameter_units'][0] == 1
    np.testing.assert_allclose(fixed['parameter_values_parameter_units'], np.arange(1, degree+2), atol=2e-5)

for operation, domain, values, expected, target in (
        ('exponential', np.linspace(0, 8, 81), .4+3*np.exp(-np.linspace(0, 8, 81)/1.7), [.4,3,1.7], .4+3*np.exp(-2/1.7)),
        ('boltzmann', np.linspace(-4, 4, 81), 2+5/(1+np.exp((np.linspace(-4,4,81)-.3)/.6)), [7,2,.3,.6], 4.5)):
    sheet, x, y, layer, r = data(operation, values, domain)
    r.update(operation=operation, find_x_at_y_y_units=float(target), find_y_at_x_x_units=2. if operation=='exponential' else .3)
    result = r.fit(save=True)['items'][0]
    np.testing.assert_allclose(result['parameter_values_parameter_units'], expected, atol=3e-5)
    assert abs(result['find_x_x_units']-(2. if operation=='exponential' else .3)) < 3e-5
    assert abs(result['find_y_y_units']-target) < 3e-5
    saved = r.fit(save=True)
    assert len(saved['worksheet_ids']) == 1
    report = p.by_id(saved['worksheet_ids'][0])
    assert len(report.rows)==1 and any(c.name=='Find X (first crossing)' for c in report.columns)
    json.dumps(saved, allow_nan=False)

sheet, x, y, layer, r = data('Combined', [2,5,8,11], [0,1,2,3])
y2 = sheet.add_column('Second', [4,6,8,10], units='A', role='Y')
layer.curves.add(x, y2, name='Second curve')
r.update(curve_ids=[c.id for c in layer.curves], find_x_at_y_y_units=8., find_y_at_x_x_units=1.)
books_before=len(p.books)
saved=r.fit(save=True)
assert len(p.books)==books_before+1 and len(saved['worksheet_ids'])==1
report=p.by_id(saved['worksheet_ids'][0])
assert len(report.rows)==2
assert sum(c.name=='slope' for c in report.columns)==2
assert {c.units for c in report.columns if c.name=='slope'}=={'(V)/(s)', '(A)/(s)'}
assert sum(c.name=='slope standard error' for c in report.columns)==2
assert np.asarray(report.columns['Curve ID']).tolist()==[str(c.id) for c in layer.curves]
report_values={c.id:np.asarray(c).copy() for c in report.columns}
r.update(x_range_x_units=(0.,2.))
r.fit()
for key,value in report_values.items():np.testing.assert_equal(np.asarray(p.by_id(key)), value)
p.undo()
p.redo()

# Explicit parameter units are a trust boundary, never relabelled to fit another curve.
r.update(curve_ids=[layer.curves[0].id],parameters=[
    dict(name='intercept',units='kg',start_parameter_units=1.),
    dict(name='slope',units='(V)/(s)',start_parameter_units=1.)])
try:
    r.fit()
except PlotLabError as error:
    assert error.code=='units', error
else:
    raise AssertionError('Explicit parameter units were silently replaced')
r.update(parameters=[])

# Captured log scales retain physical Find inputs and outputs, independent of graph display.
sheet,x,y,layer,r=data('Apparent', [100,1000,10000,100000], [1,2,3,4])
layer.y.scale='log10'
r.update(axis_scale=True, find_x_at_y_y_units=1000., find_y_at_x_x_units=2.5)
item=r.fit()['items'][0]
assert abs(item['find_x_x_units']-2)<1e-12
assert abs(item['find_y_y_units']-10**3.5)<1e-8
assert item['parameters'][1]['units']=='(decades(V))/(s)'
layer.y.scale='linear'
np.testing.assert_allclose(r.fit()['items'][0]['parameter_values_parameter_units'], [1,1], atol=1e-12)
r.update(find_x_at_y_y_units=0., find_y_at_x_x_units=20.)
item=r.fit()['items'][0]
assert item['find_x_x_units'] is None and 'positive' in item['find_x_status']
assert item['find_y_y_units'] is None and 'outside' in item['find_y_status']
json.dumps(r.fit(), allow_nan=False)

# Flat fit never produces a huge inverse result.
sheet,x,y,layer,r=data('Flat', [2,2,2,2], [0,1,2,3])
r.update(find_x_at_y_y_units=2.)
item=r.fit()['items'][0]
assert item['find_x_x_units'] is None and 'flat' in item['find_x_status']

sheet,x,y,layer,r=data('User', [2,5,8,11], [0,1,2,3])
model=NamedModel('gad3.user',1,'s','V',('offset','gain'),lambda x,offset,gain:offset+gain*x)
r.update(operation='user', user_model_id=model.id, parameters=[
    dict(name='offset',units='V',start_parameter_units=2.,fixed=True),
    dict(name='gain',units='V/s',start_parameter_units=1.)],
    find_x_at_y_y_units=11., find_y_at_x_x_units=2.)
item=r.fit(model=model)['items'][0]
assert item['parameter_values_parameter_units'][0]==2.
np.testing.assert_allclose(item['parameter_values_parameter_units'], [2,3],atol=1e-5)
assert abs(item['find_x_x_units']-3)<1e-5 and abs(item['find_y_y_units']-8)<1e-5
r.fit(save=True,model=model)
path=run/'quick-fit-rest.plotlab'
s._session.save_script('Saved Python boundary', 'print("Explicit execution only")')
s._session.save(str(path))
reopened=WorksheetSession();reopened._session.open(str(path))
reloaded=reopened.project.by_id(layer.id).ranges[0]
assert reloaded.settings==r.settings
assert reopened.analysis_recipes==s.analysis_recipes
# Saving a trusted document remembers that exact path. A new copy remains untrusted.
assert reopened._session.trusted
np.testing.assert_allclose(reloaded.fit(model=model)['items'][0]['parameter_values_parameter_units'], [2,3],atol=1e-5)
unknown=run/'untrusted-copy.plotlab'
unknown.write_bytes(path.read_bytes())
untrusted=WorksheetSession();untrusted._session.open(str(unknown))
other=untrusted.project.by_id(layer.id).ranges[0]
assert not untrusted._session.trusted
try:
    other.fit(model=model)
except PlotLabError as error:
    assert error.code=='trust', error
else:
    raise AssertionError('Copied user model executed without trust')
untrusted._session.trust()
np.testing.assert_allclose(other.fit(model=model)['items'][0]['parameter_values_parameter_units'], [2,3],atol=1e-5)

# Legacy output policy can still be reproduced explicitly.
r.update(operation='linear',parameters=[],combined_report=False,find_x_at_y_y_units=None,find_y_at_x_x_units=None)
assert len(r.fit(save=True)['worksheet_ids'])==3
(run/'quick-fit-rest-passed.txt').write_text('passed',encoding='utf8')
