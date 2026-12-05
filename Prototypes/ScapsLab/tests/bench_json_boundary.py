"""Per-edit validation and per-run temp YAML bridge, fixed scaps_core fixture."""
import json
import os
from pathlib import Path
from bench import measure,record
import jsonmeas_native as native

text=native.fixture()
document=json.loads(text)
# A small repeatable dark sweep; no physical model or solver tolerance is changed.
document['illumination']['enabled']=False
document['voltage'].update(start_V=0.,stop_V=.1,step_V=.05)
document['mesh']['points_per_layer']=31
text=json.dumps(document)
native.setup(text)
stages=[]
def bridge():
    result=native.bridge_stages();stages.append(result);return result
expected=native.model()
def check(name,result):
    assert result[:2]==expected
measure({'scaps.model':native.model,'scaps.bridge':bridge},check=check,input_bytes=len(text.encode()))
for index,label in enumerate(('yaml_encode','temp_write','yaml_read_parse')):
    record('scaps.'+label,[r[index+3] for r in stages[1:]],serialized_bytes=stages[-1][2])
references={}
def science(name,result):
    result=json.loads(result)
    assert result['ok'],result
    scientific=result['result'] if name.endswith('run') else result['document']
    if name.endswith('run'):
        assert scientific['valid'],scientific
        scientific.pop('compute_time_ms',None)
        scientific['provenance'].pop('time_unix_ms',None)
        assert len(scientific['points'])==3
        assert all(p['status']=='Converged' for p in scientific['points'])
    if name not in references:
        references[name]=scientific
        (Path(os.environ['JSONMEAS_OUT'])/(name+'.science.json')).write_text(json.dumps(scientific),encoding='utf-8')
    if scientific!=references[name]:
        (Path(os.environ['JSONMEAS_OUT'])/(name+'.actual.json')).write_text(json.dumps(scientific),encoding='utf-8')
    assert scientific==references[name],name
measure({'scaps.edit':lambda:native.operation('edit'),
         'scaps.run':lambda:native.operation('run')},repeats=5,check=science,input_bytes=len(text.encode()))
