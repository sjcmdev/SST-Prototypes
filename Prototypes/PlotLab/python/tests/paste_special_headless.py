import numpy as np
from pathlib import Path
from sst_plotlab import WorksheetSession, ColumnClipboard
from sst_plotlab.worksheet import PlotLabError
s = WorksheetSession()
p = s.project
a, b = s.sheets.new('Source'), s.sheets.new('Target')
x = a.add_column('X', [1., 2., 3.], role='X')
y = a.add_column('Y', [2., 4., 6.])
tx = b.add_column('LocalX', [10., 20., 30.], role='X')
ty = b.add_column('LocalY', [5., 5., 5.])
tz = b.add_column('Other', [7., 7., 7.])
y.comments, y.units, y.long_name = 'Measured at 300 K', 'A', 'Signal'
assert y.set_values('col(A)*2', mode='origin').ok
clipboard = p.copy_columns([y])
assert isinstance(clipboard, ColumnClipboard) and clipboard.size == 1
depth = s._session.undo_depth
p.paste_special(clipboard, [tz, ty])
assert s._session.undo_depth == depth + 1
assert np.array_equal(np.asarray(ty), [20., 40., 60.]) and ty.comments == y.comments
assert np.array_equal(np.asarray(tz), [20., 40., 60.])
p.undo()
assert np.array_equal(np.asarray(ty), [5., 5., 5.]) and ty.comments == ''
p.redo()
assert np.array_equal(np.asarray(tz), [20., 40., 60.])
p.undo()
# Independent field mask does not replace arrays.
previous = np.asarray(ty)
p.paste_special(clipboard, [ty], formula=False, units=False, long_name=False, set_as=False, display_format=False)
assert np.shares_memory(previous, np.asarray(ty)) and ty.comments == y.comments and ty.units == ''
p.undo()
try:
    p.paste_special(clipboard, [tx, ty])
    raise AssertionError('cycle accepted')
except PlotLabError as error:
    assert 'cycle' in str(error)
assert np.array_equal(np.asarray(ty), [5., 5., 5.])
p.paste_special(clipboard, [ty], keep_source_links=True)
assert np.array_equal(np.asarray(ty), [2., 4., 6.])
p.undo()
# Python formulas retain binding tokens while the IDs rebind.
assert y.set_values('sheet.X * 3').ok
p.paste_special(p.copy_columns([y]), [ty])
assert np.array_equal(np.asarray(ty), [30., 60., 90.])
p.undo()
assert y.set_values(f'project.by_id({x.id}) * 4').ok
p.paste_special(p.copy_columns([y]), [ty])
assert np.array_equal(np.asarray(ty), [40., 80., 120.])
p.undo()
# 1->N raw values keep the clipboard snapshot when the source changes.
raw = p.copy_columns([x])
x[0] = 100.
p.paste_special(raw, [ty], formula=False, comments=False, units=False, long_name=False, set_as=False, display_format=False, values=True)
assert np.array_equal(np.asarray(ty), [1., 2., 3.])
p.undo()
assert np.array_equal(np.asarray(ty), [5., 5., 5.])
foreign = WorksheetSession()
try:
    foreign.project.paste_special(clipboard, [])
    raise AssertionError('foreign clipboard accepted')
except PlotLabError:
    pass
print('plpaste1 typed headless parity passed')
Path('paste-special-passed.txt').write_text('plpaste1 typed headless parity passed', encoding='utf-8')
