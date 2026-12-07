from sst_plotlab import WorksheetSession
from sst_plotlab.worksheet import PlotLabError
from sst_plotlab import ColumnRole
s = WorksheetSession()
p = s.project
a = s.sheets.new('First')
b = s.sheets.new('Second')
book = s.books.new('Other book')
c = book.sheets.new('Third')
cols = [sheet.add_column('Signal', [1., 2., 3.]) for sheet in (a, b, c)]
p.select_columns([cols[2], cols[0], cols[2]])
p.select_columns([cols[1]], add=True)
assert [col.id for col in p.selected_columns] == [col.id for col in cols]
depth = s._session.undo_depth
p.set_as(ColumnRole.X)
assert s._session.undo_depth == depth + 1
assert [col.role for col in cols] == ['X'] * 3
p.undo()
assert [col.role for col in cols] == ['Y'] * 3
p.redo()
assert [col.role for col in cols] == ['X'] * 3
revision_depth = s._session.undo_depth
try:
    s._session.set_column_roles([cols[0].id, 0], ColumnRole.Z)
    raise AssertionError('invalid ID accepted')
except (ValueError, IndexError, RuntimeError):
    pass
assert s._session.undo_depth == revision_depth
text = c.add_column('Label', ['a', 'b', 'c'], role='Label')
try:
    p.set_as('Y', [cols[0], text])
    raise AssertionError('invalid numeric role accepted')
except PlotLabError:
    pass
assert cols[0].role == 'X'
p.set_as('Label')
import numpy as np
assert all(np.asarray(col).dtype.kind == 'f' for col in cols)
cols[0].name = 'Renamed'
assert p.selected_columns[0].id == cols[0].id
foreign = WorksheetSession().sheets.new('Foreign').add_column('Signal', [1., 2., 3.])
try:
    p.select_columns([cols[0], foreign])
    raise AssertionError('foreign project accepted')
except PlotLabError:
    pass
assert len(p.selected_columns) == 3
p.select_columns()
assert not p.selected_columns
print('plselect1 headless selection passed')

from pathlib import Path
Path('selection-passed.txt').write_text('plselect1 headless selection passed', encoding='utf-8')
