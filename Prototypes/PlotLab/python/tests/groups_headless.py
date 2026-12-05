"""PL-20/33/40/42/44 group subcase; explicit synthetic temperatures, no import guesses."""
from pathlib import Path
import json
import os
import tempfile
from sst_plotlab import WorksheetSession

root=Path(tempfile.mkdtemp(prefix='groups-',dir=os.environ['PLOTINT1_RUN']))
s=WorksheetSession();sheet=s.sheets.new('IV(T)')
x=sheet.add_column('Voltage',[-.5,0,.5],units='V',role='X')
ys=[sheet.add_column(f'I{i}',[i,i+1,i+2],units='A',role='Y') for i in range(16)]
created=s.plot_columns(sheet.id,[y.id for y in ys],kind=2,x_column_id=x.id)
assert created['ok'],created
graph=created['graph_id']
objects=s.command(dict(action='snapshot'))['result']['objects']
layer=next(o['id'] for o in objects if o['parent']==graph)
plots=sorted((o for o in objects if o['parent']==layer),key=lambda o:o['order'])
ids=[o['id'] for o in plots]
assert s.edit_plot(layer,dict(action='group',series_ids=ids,text='IV'))['ok']
for i,id in enumerate(ids):
    response=s.group_command(layer,dict(action='metadata',series_id=id,metadata={'T_K':{'value':181+149*i/15,'unit':'K'}}))
    assert response['ok'],response
rules=dict(index='identity',increment='nested',symbols=['circle','square'],lines=['solid','dotted'],subgroup_size=2,subgroups=['between','within','all'],metadata=dict(key='T_K',unit='K',palette='Viridis',colorbar=True))
assert s.group_command(layer,dict(action='rules',group='IV',rules=rules))['ok']
state=s.group_command(layer,dict(action='state'))['result']
assert state['colorbars'][0]['unit']=='K'
assert state['colorbars'][0]['minimum_metadata_units']==181
assert state['colorbars'][0]['maximum_metadata_units']==330
before={row['series_id']:row['color'] for row in state['series']}
assert s.edit_plot(layer,dict(action='move',series_ids=[ids[5]],offset=-1000000))['ok']
assert s.edit_plot(layer,dict(action='visibility',series_ids=[ids[-1]],visible=False))['ok']
assert {row['series_id']:row['color'] for row in s.group_command(layer,dict(action='state'))['result']['series']}==before
assert s.group_command(layer,dict(action='overrides',series_id=ids[1],overrides=dict(color=[0,1,0,1],symbol='diamond')))['ok']
bad=s.group_command(layer,dict(action='metadata',series_id=ids[1],metadata={'T_K':{'value':220,'unit':'C'}}))
assert bad['ok']  # unknown units remain stored; only their numeric mapping is unavailable
json.dumps(s.group_command(layer,dict(action='state')),allow_nan=False)
path=root/'groups.plotlab';s._session.save(str(path));restored=WorksheetSession();restored._session.open(str(path))
assert restored.group_command(layer,dict(action='state'))==s.group_command(layer,dict(action='state'))
template=root/'groups.plottemplate';assert s.save_graph_template(graph,template)['ok']
target=s.sheets.new('Remapped IV(T)')
target.add_column('Voltage',[-.5,0,.5],units='V',role='X')
for i in reversed(range(16)):
    target.add_column(f'I{i}',[i+10,i+11,i+12],units='A',role='Y').set_tag('T_K',700+10*i,unit='K')
batch=s.template_batch(template,[dict(worksheet_id=target.id,destination=str(root/'remapped.svg'))],format='svg')
assert batch['ok'] and batch['result']['valid'] and not batch['result']['status']['errors'],batch
remapped=batch['result']['status']['graph_ids'][0]
objects=s.command(dict(action='snapshot'))['result']['objects']
remapped_layer=next(o['id'] for o in objects if o['parent']==remapped)
remapped_state=s.group_command(remapped_layer,dict(action='state'))['result']
assert remapped_state['rules']==state['rules']
assert remapped_state['colorbars'][0]['minimum_metadata_units']==700
assert remapped_state['colorbars'][0]['maximum_metadata_units']==850
assert len(remapped_state['series'])==16
for fmt in ('png','svg','pdf'):
    response=s.export_figure(graph,root/f'groups.{fmt}',fmt)
    assert response['ok'],response
    assert (root/f'groups.{fmt}').stat().st_size>100
print('plgroups2 headless groups passed',flush=True)
