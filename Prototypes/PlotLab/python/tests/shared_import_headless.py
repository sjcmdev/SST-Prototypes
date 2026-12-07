"""IMP-01..06: native Core workflow through the public Python edge."""
import copy
import json
import os
from pathlib import Path
import tempfile
import time

import numpy as np
from sst_plotlab import WorksheetSession

root = Path(tempfile.mkdtemp(prefix='plimp1-'))
session = WorksheetSession()
profile = session.execute({'op': 'import.profiles'})['profiles']['HZB IV(T)']
fixture = Path(os.environ.get('SST_JFM_GUI_HZB', 'D:/SJCM/01_SemiconductorStudio/tools/ui-test/testdata/jfm/HZB'))
collected = session.execute({'op': 'import.collect', 'paths': [str(fixture)], 'recursive': False})
assert len(collected['sources']) == 16, collected
paths = [s['path'] for s in collected['sources']]
invalid = copy.deepcopy(profile)
invalid['variables'][0]['unit_typo'] = 'K'
assert not session.import_preview(paths, invalid)['ok']
invalid = copy.deepcopy(profile)
invalid['resolutions'] = [dict(path=paths[0], field='temperature', reason='review', manual=True)]
assert not session.import_preview(paths, invalid)['ok']
assert len({s['source_id'] for s in collected['sources']}) == 16
before = session._session.undo_depth
preview = session.execute({'op': 'import.preview', 'paths': paths, 'profile': profile})
assert all(i['ready'] for i in preview['items']), preview
assert len(session.books) == 0 and session._session.undo_depth == before
prepared = session.execute({'op': 'import.validate', 'paths': paths, 'profile': profile})
assert prepared['validated'], prepared
result = session.execute({'op': 'import.commit'})
assert len({i['workbook_id'] for i in result['items']}) == 1
assert len(session.books) == 1 and len(session.sheets) == 16
assert session._session.undo_depth == before + 1
manifest = json.loads(Path(os.environ.get("SST_HZB_MANIFEST", "D:/SJCM/01_SemiconductorStudio/tools/agents/runs/orgui1/import-manifest.json")).read_text())
manifest = {Path(m["file"]).name: m for m in manifest}
temperatures = []
for path, item in zip(paths, result['items']):
    sheet = session.project.by_id(item['worksheet_id'])
    expected = np.loadtxt(path)
    m = manifest[Path(path).name]
    assert expected.shape == (m["rows"], m["columns"]) == (301, 3)
    np.testing.assert_allclose(expected[0], m["first_row"], rtol=2e-15, atol=0)
    np.testing.assert_allclose(expected[-1], m["last_row"], rtol=2e-15, atol=0)
    for column in range(3):
        np.testing.assert_allclose(sheet.columns[column], expected[:, column], rtol=2e-15, atol=0)
        assert sheet.columns[column].units == ''
    metadata = {f['field']: f for f in item['metadata']}
    assert metadata['sample_id']['value'] == 'HZB25'
    assert metadata['light_token']['value'] == 'L0'
    assert metadata['temperature']['units'] is None
    temperatures.append(metadata['temperature']['value'])
assert temperatures == [181, 191, 201, 209, 217, 227, 237, 247, 257, 267, 277, 286, 296, 306, 321, 330]
session._session.undo()
assert len(session.books) == 0
session._session.redo()
assert len(session.sheets) == 16
json.dumps(result, allow_nan=False)

user = copy.deepcopy(profile)
user['name'] = 'User HZB'
user['version'] = '2'
file = root / 'hzb.plotimport.json'
session.execute({'op': 'import.profile.save', 'path': str(file), 'profiles': {user['name']: user}})
loaded = session.execute({'op': 'import.profile.load', 'path': str(file)})['profiles'][user['name']]
assert loaded == user
assert session.execute({'op': 'import.profiles'})['profiles'][user['name']] == user
project = root / 'hzb.plotlab'
session._session.save(str(project))
other = WorksheetSession()
other._session.open(str(project))
assert len(other.sheets) == 16 and len(other.import_recipes) == 1

large = root / 'ivd_HZB25_T181_L0.dat'
large.write_text('1\t2\t3\n' * 2000 + '1\tbad\t3\n')
bad = WorksheetSession()
sample = bad.execute({'op': 'import.preview', 'paths': [str(large)], 'profile': profile})
assert sample['items'][0]['ready'] and not sample['validated']
assert sample['items'][0]['row_count'] <= 512
full = bad.execute({'op': 'import.validate', 'paths': [paths[0], str(large)], 'profile': profile})
assert not full['items'][1]['ready']
assert not any(i['worksheet_id'] for i in bad.execute({'op': 'import.commit'})['items'])
assert len(bad.books) == 0
header_profile = copy.deepcopy(profile)
header_profile['preamble_lines'] = 1
header_rule = dict(header_profile['variables'][1], id='header.T', source=2, key='T', prefix='', token=0)
header_profile['variables'].append(header_rule)
bom = root / 'bom' / 'ivd_HZB25_T181_L0.dat'
bom.parent.mkdir()
bom.write_text('\ufeffT=190\n1\t2\t3\n', encoding='utf-8')
conflict = bad.execute({'op': 'import.preview', 'paths': [str(bom)], 'profile': header_profile})
assert not conflict['items'][0]['ready']
temperature = next(f for f in conflict['items'][0]['metadata'] if f['field'] == 'temperature')
assert [c['value'] for c in temperature['candidates']] == [181, 190]
bad.execute({'op': 'import.preview', 'paths': [paths[0]], 'profile': profile})
bad.execute({'op': 'import.commit', 'wait': False})
bad.execute({'op': 'import.cancel'})
while bad.import_status().get('running'):
    time.sleep(.001)
assert len(bad.books) == 0
print('plimp1 shared import parity passed', flush=True)
