"""Known answers through the native command/job path and plapi1 worksheet objects."""
import json
import os
from pathlib import Path
import numpy as np
from sst_plotlab import WorksheetSession
from sst_plotlab.worksheet import PlotLabError
from sst_plotlab.analysis import save_recipe, load_recipe

run = Path(os.environ['PLGAD1_RUN'])
s = WorksheetSession()
p = s.project
sheet = p.sheets.new('Gap')
x = sheet.add_column('X', [0,1,2], units='s', role='X')
y = sheet.add_column('Y', [0,999,100], units='V', role='Y')
y.mask[1] = True
rows = [r.id for r in sheet.rows]
books = len(p.books)
result = sheet.analysis.smooth(x=x,y=y,method='moving_mean',window_points=3,difference=True)
item = result.result['items'][0]
assert item['method_id']=='moving_mean' and item['method_version']==2, item
assert item['fitted_y_units']==[0,999,100] and item['row_ids']==rows
assert item['used_points']==2 and item['excluded_points']==1
assert item['settings']['window_points']==3 and item['settings']['difference']
assert result.accept()[0].id==sheet.id
assert len(p.books)==books and len(sheet.columns)==4
assert [c.id for c in sheet.columns][:2]==[x.id,y.id]
np.testing.assert_equal(np.asarray(sheet.columns[2]),[0,999,100])
assert sheet.columns[2].mask[1] and [r.id for r in sheet.rows]==rows
p.undo();assert len(sheet.columns)==2
p.redo();assert len(sheet.columns)==4
assert s.analysis_recipes[0]['column_id']==sheet.columns[2].id
project=run/'analysis-methods.plotlab'
s._session.save(str(project))
reopened=WorksheetSession();reopened._session.open(str(project))
assert reopened.analysis_recipes==s.analysis_recipes
np.testing.assert_equal(np.asarray(reopened.sheets[0].columns[2]),[0,999,100])

sheet=p.sheets.new('Polynomial')
a=np.array([7,4.2,3,1.8,1,.3,0])
x=sheet.add_column('X',a,units='s',role='X')
y=sheet.add_column('Y',1+2*a+3*a*a+2*a*a*a,units='V',role='Y')
for order in (1,2):
    fit=sheet.analysis.differentiate(x=x,y=y,method='local_polynomial',degree=3,order=order)
    expected=2+6*a+6*a*a if order==1 else 6+12*a
    np.testing.assert_allclose(fit.result['items'][0]['fitted_y_units'],expected,atol=1e-10)
fit=sheet.analysis.smooth(x=x,y=y,degree=3)
np.testing.assert_allclose(fit.result['items'][0]['fitted_y_units'],np.asarray(y),atol=1e-10)

sheet=p.sheets.new('Integral')
x=sheet.add_column('X',[0,1,3],units='s',role='X')
y=sheet.add_column('Y',[1,4,2],units='V',role='Y')
sigma=sheet.add_column('sigma',[1,1,1],units='V',role='yErr')
fit=sheet.analysis.integrate(x=x,y=y,baseline='endpoints')
item=fit.result['items'][0]
assert item['sigma_column_id']==sigma.id
assert abs(item['fitted_y_units'][-1]-4)<1e-12
assert abs(item['uncertainty_output_units'][-1]-np.sqrt(3.5))<1e-12
# Inserting a smoothed column preserves inferred error ownership.
sheet.analysis.smooth(x=x,y=y,degree=1,window_points=3).accept()
fit=sheet.analysis.integrate(x=x,y=y,baseline='endpoints')
assert abs(fit.result['items'][0]['uncertainty_output_units'][-1]-np.sqrt(3.5))<1e-12

sheet=p.sheets.new('Interpolation')
x=sheet.add_column('X',[5,3,1,0],units='s',role='X')
y=sheet.add_column('Y',[11,7,3,1],units='V',role='Y')
fit=sheet.analysis.interpolate(x=x,y=y,target_x_units=[0,.5,1,2,3,4,5],method='pchip')
np.testing.assert_allclose(fit.result['items'][0]['fitted_y_units'],[1,2,3,5,7,9,11],atol=1e-12)
try:sheet.analysis.interpolate(x=x,y=y,target_x_units=[6],method='pchip')
except PlotLabError as e:assert e.code=='invalid_input',e
else:raise AssertionError('Silent extrapolation')

# Legacy recipes without a method version load as v1; current saves record v2.
x[:]=[0,1,3,5];y[:]=[1,3,7,11]
recipe=dict(id='legacy',version=1,worksheet_id=sheet.id,x_column_id=x.id,y_column_id=y.id,settings=dict(operation='interpolate',target_x_units=[6]))
legacy=run/'legacy-recipe.json';legacy.write_text(json.dumps(recipe),encoding='utf-8')
loaded=load_recipe(legacy);assert loaded['settings']['method_version']==1
old=s.analysis.run(loaded);assert old['stage']=='preview_ready' and old['items'][0]['fitted_y_units']==[None]
current=run/'current-recipe.json';save_recipe(current,recipe);assert load_recipe(current)['settings']['method_version']==2
# Removing new fields from a project sidecar emulates an old project and preserves v1.
statefile=Path(str(project)+'.analysis.json');state=json.loads(statefile.read_text(encoding='utf-8'))
for value in [state['recipe'],*[item['recipe'] for item in state['accepted_recipes']]]:
    for key in ('method','method_version','window_points','derivative_order','log_x','log_y','difference','absolute_area','integral_baseline'):
        value['settings'].pop(key,None)
for value in state['accepted_recipes']:
    value['workbook_id']=value.pop('output_id')
statefile.write_text(json.dumps(state),encoding='utf-8')
legacy_project=WorksheetSession();legacy_project._session.open(str(project))
assert legacy_project.analysis_recipes[0]['recipe']['settings']['method_version']==1
gap=p.sheets[0]
old_recipe=dict(id='old-mean',version=1,worksheet_id=gap.id,x_column_id=gap.columns[0].id,y_column_id=gap.columns[1].id,settings=dict(operation='mean3',method_version=1))
old=s.analysis.run(old_recipe);assert old['items'][0]['fitted_y_units']==[50,50]
books=len(p.books);accepted=s.analysis.accept(old['job_id']);assert len(p.books)==books+1
output=p.by_id(accepted['worksheet_ids'][0]);np.testing.assert_equal(np.asarray(output.columns[1]),[50,50])
legacy_file=run/'legacy-separate.plotlab';s._session.save(str(legacy_file))
restored=WorksheetSession();restored._session.open(str(legacy_file))
np.testing.assert_equal(np.asarray(restored.project.by_id(output.id).columns[1]),[50,50])
again=restored.analysis.run(old_recipe);assert again['items'][0]['fitted_y_units']==[50,50]
(run/'analysis-methods-passed.txt').write_text('passed',encoding='utf-8')
print('plgad1 native analysis methods passed',flush=True)

