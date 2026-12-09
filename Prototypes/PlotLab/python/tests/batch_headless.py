"""Batch Processing through the native command/job/publication path (plbatch1), no Python fitter."""
import os
from pathlib import Path
import sst_plotlab
from sst_plotlab.worksheet import PlotLabError

run = Path(os.environ['PLBATCH_RUN'])
files = []
for i, slope in enumerate((1.5, 2.5, 3.5)):
    path = run / f'iv_{i}.csv'
    path.write_text('V,I\n[V],[A]\n' + ''.join(f'{k},{slope * k}\n' for k in range(11)), encoding='utf8')
    files.append(path)
recipe = dict(name='IV', mapping=[dict(source='V', name='V', role=1, units='V'), dict(source='I', name='I', role=2, units='A')])
first = sst_plotlab.batch(files, 'V', 'I', name='Slopes', import_recipe=recipe, analysis=dict(operation='linear'))
assert first['stage'] == 'published', first
assert (first['analysed'], first['reused'], first['failed']) == (3, 0, 0), first
for row, slope in zip(first['rows'], (1.5, 2.5, 3.5)):
    assert row['status'] == 'done', row
    assert abs(row['parameters']['slope'] - slope) < 1e-12, row
second = sst_plotlab.batch(files, 'V', 'I', name='Slopes', import_recipe=recipe, analysis=dict(operation='linear'))
assert (second['analysed'], second['reused']) == (0, 3), second
assert second['workbook_id'] == first['workbook_id']  # refreshed in place
try:
    sst_plotlab.batch([], 'V', 'I', name='Slopes', import_recipe=recipe)
    raise AssertionError('empty file list must be rejected')
except PlotLabError:
    pass
(run / 'batch-passed.txt').write_text('passed', encoding='utf8')
