"""Column and persistence opt-in measurements using the production Session/Project."""
import json
import os
import hashlib
from pathlib import Path
import numpy as np
import _sst_plotlab as api
import jsonmeas_native as native
from bench import measure

case=os.environ.get('JSONMEAS_CASE','column')
n=10000000 if case=='project10m' else 1000000
session=api.WorksheetSession()
column=native.fill(session,n)
expected=np.sin(np.arange(n)*.001)+np.arange(n)*1e-6
view=session.values(column)
np.testing.assert_allclose(view,expected,rtol=2e-15,atol=2e-15)
assert not view.flags.writeable
(Path(os.environ['JSONMEAS_OUT'])/f'plot-{case}.science.json').write_text(json.dumps(dict(
    points=n,input_sha256=hashlib.sha256(memoryview(view)).hexdigest(),dtype=str(view.dtype),units='V')),encoding='utf-8')

if case=='column':
    def legacy():
        result=json.loads(session.command_json('{"action":"snapshot"}'))
        assert result['ok'],result
        return np.asarray(next(o['values'] for o in result['result']['objects'] if o['id']==column))
    def check(name,result):
        np.testing.assert_array_equal(result,view)
    measure({'plot.column.view':lambda:session.values(column),
             'plot.column.copy':lambda:np.array(session.values(column),copy=True),
             'plot.column.legacy_snapshot':legacy},check=check,points=n,numeric_bytes=8*n)
    measure({'plot.column.view_consume':lambda:float(session.values(column).sum()),
             'plot.column.copy_consume':lambda:float(np.array(session.values(column),copy=True).sum())},
            check=lambda name,result:np.testing.assert_equal(result,float(view.sum())),points=n,numeric_bytes=8*n)
else:
    prefix=f'plot.project.{n}'
    text=native.project_json(session)
    path=str(Path(os.environ['JSONMEAS_OUT'])/f'project-{n}.plotlab')
    def converted(name,result):
        if name.endswith('parse'):
            assert result == 4
        else:
            assert result==text
    measure({prefix+'.toJson':lambda:native.project_json(session),
             prefix+'.parse':lambda:native.project_parse(text),
             prefix+'.parse_dump':lambda:native.json_redump(text)},check=converted,
            points=n,numeric_bytes=8*n,serialized_bytes=len(text.encode()))
    native.save(session,path)
    def check(name,result):
        if name.endswith('load'):
            np.testing.assert_array_equal(result,view)
    measure({prefix+'.save':lambda:native.save(session,path),
             prefix+'.load':lambda:native.load(path)},repeats=5,check=check,
            points=n,numeric_bytes=8*n,serialized_bytes=len(text.encode()),file_bytes=Path(path).stat().st_size)
