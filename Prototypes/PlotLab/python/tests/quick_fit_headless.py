import json
import os
from pathlib import Path
import numpy as np
from sst_plotlab import WorksheetSession, PlotLabError
from sst_plotlab.worksheet import plot

run = Path(os.environ['PLGAD2_RUN'])
s = WorksheetSession()
p = s.project
sheet = p.sheets.new('Descending')
x = sheet.add_column('V', [5,4,3,2,1,0], units='V', role='X')
y = sheet.add_column('I', [17,999,11,float('nan'),5,2], units='A', role='Y')
y.mask[1] = True
g = plot(x,y)
layer = g.layers[0]
r = layer.set_range(x_range_x_units=(0.,5.),curve_ids=[layer.curves[0].id],quick_fit=True)
result = r.fit()['items'][0]
np.testing.assert_allclose(result['parameter_values_parameter_units'], [2,3],atol=1e-12)
assert result['used_points']==4 and result['skipped_points']==2, result
assert abs(result['x_intercept_fit_x_units']+2/3)<1e-12
saved = r.fit(save=True)
assert saved['stage']=='accepted' and saved['exact']
reports = {key: tuple(np.asarray(p.by_id(key))) for sheet_id in saved['worksheet_ids']
           for key in p._native.ids(3,sheet_id)}
r.update(x_range_x_units=(0.,3.))
r.fit()
for key,values in reports.items():
    np.testing.assert_equal(np.asarray(p.by_id(key)),values)
saved2 = r.fit(save=True)
assert saved2['worksheet_ids']!=saved['worksheet_ids']
for key,values in reports.items():
    np.testing.assert_equal(np.asarray(p.by_id(key)),values)
assert len(layer.ranges)==1 and layer.ranges[0].settings==r.settings
path=run/'quick-fit.plotlab'
s._session.save(str(path))
t=WorksheetSession();t._session.open(str(path))
assert t.project.graphs[0].layers[0].ranges[0].settings==r.settings
# Inset duplication remaps range identity and selected curves, never aliases the source.
created=s._session.create_layer(g.id,dict(name='Range inset',copy_layer_id=layer.id))
assert created['ok'], created
copy=p.by_id(created['result']['layer_id'])
assert len(copy.ranges)==1 and copy.ranges[0].id!=r.id
assert copy.ranges[0].settings['curve_ids']==[copy.curves[0].id]
np.testing.assert_allclose(copy.ranges[0].fit()['items'][0]['parameter_values_parameter_units'],[2,3],atol=1e-12)
copy.remove()


sheet=p.sheets.new('Log')
x=sheet.add_column('V',[1,2,3,4],units='V',role='X')
y=sheet.add_column('I',[100,1000,10000,100000],units='A',role='Y')
layer=plot(x,y).layers[0]
layer.y.scale='log10'
r=layer.set_range(x_range_x_units=(1.,4.),curve_ids=[layer.curves[0].id],quick_fit=True)
raw=r.fit()['items'][0]
assert raw['parameter_values_parameter_units'][1]>10000
r.update(axis_scale=True,log_y=True)
apparent=r.fit()['items'][0]
np.testing.assert_allclose(apparent['parameter_values_parameter_units'],[1,1],atol=1e-12)
assert 'decades(A)' in apparent['parameters'][1]['units']
layer.y.scale='linear'
np.testing.assert_allclose(r.fit()['items'][0]['parameter_values_parameter_units'],[1,1],atol=1e-12)
assert r.settings['log_y']
json.dumps(r.fit(),allow_nan=False)
r.remove();assert layer.ranges==[]
p.undo();assert len(layer.ranges)==1

sheet=p.sheets.new('Branches')
x=sheet.add_column('X',[0,1,2,1,0],role='X')
y=sheet.add_column('Y',[1,3,5,13,11],role='Y')
layer=plot(x,y).layers[0]
r=layer.set_range(x_range_x_units=(0.,2.),curve_ids=[layer.curves[0].id],quick_fit=True)
try:
    r.fit()
    raise AssertionError('Hysteresis was silently sorted')
except PlotLabError as error:
    assert error.code=='invalid_input', error
r.update(row_to=2)
np.testing.assert_allclose(r.fit()['items'][0]['parameter_values_parameter_units'],[1,2],atol=1e-12)
r.update(row_from=3,row_to=0)
np.testing.assert_allclose(r.fit()['items'][0]['parameter_values_parameter_units'],[11,2],atol=1e-12)

# Worker publication must carry the range through the same typed operation recorder.
result=p.run(f"project.by_id({layer.id}).set_range(range_id={r.id}, x_range_x_units=(.1, 1.9))")
assert result.ok, result
assert r.settings['x_range_x_units']==(.1,1.9)
p.undo();assert r.settings['x_range_x_units']==(0.,2.)
(run/'quick-fit-passed.txt').write_text('passed')
