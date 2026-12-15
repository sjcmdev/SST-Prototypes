from pathlib import Path
from sst_plotlab import WorksheetSession
s = WorksheetSession()
a = s.sheets.new('First')
a.add_column('X', [1., 2., 3.], role='X')
y = a.add_column('Y', [2., 4., 6.])
y.long_name = 'Photocurrent density measured at the reference junction'
depth = s._session.undo_depth
a.fit_column_width([y])
assert s._session.undo_depth == depth + 1
s.project.undo()
assert s._session.undo_depth == depth
a.fit_column_width()
assert s._session.undo_depth == depth + 1
s.project.undo()
Path('fit-column-width-passed.txt').write_text('plcoldrag1 headless fit column width passed', encoding='utf-8')
