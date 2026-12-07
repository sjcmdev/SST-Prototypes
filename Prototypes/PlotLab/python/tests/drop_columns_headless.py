from pathlib import Path
from sst_plotlab import WorksheetSession, ColumnDrop, ColumnDropTarget
from sst_plotlab.worksheet import PlotLabError
s = WorksheetSession()
p = s.project
a, b = s.sheets.new('First'), s.books.new('Other').sheets.new('Second')
x = a.add_column('X', [1., 2., 3.], role='X')
y = a.add_column('Y', [2., 4., 6.])
z = b.add_column('Row Y', [3., 5., 7.])
p.select_columns([z, y])
depth = s._session.undo_depth
graph = p.drop_columns()
assert s._session.undo_depth == depth + 1 and len(graph.layers[0].curves) == 2
p.undo()
assert graph.id not in [g.id for g in s.graphs]
p.redo()
assert graph.id in [g.id for g in s.graphs] and len(graph.layers[0].curves) == 2
layer = graph.layers[0]
depth = s._session.undo_depth
p.drop_columns([y], layer=layer)
assert s._session.undo_depth == depth + 1 and len(layer.curves) == 3
p.undo()
assert len(layer.curves) == 2
p.drop_columns([z], graph=graph)
assert len(graph.layers) == 2
p.undo()
assert len(graph.layers) == 1
foreign = WorksheetSession()
request = ColumnDrop()
request.project_id = foreign._session.project_id
request.column_ids = [y.id]
request.target = ColumnDropTarget.ExistingLayer
request.layer_id = layer.id
depth = s._session.undo_depth
try:
    s.drop_columns(request)
    raise AssertionError('foreign project accepted')
except (ValueError, PlotLabError) as error:
    assert 'another project' in str(error)
assert s._session.undo_depth == depth
z.units = 'A'
depth = s._session.undo_depth
try:
    p.drop_columns([z], layer=layer)
    raise AssertionError('incompatible units accepted')
except (ValueError, PlotLabError) as error:
    assert 'Y units' in str(error)
assert s._session.undo_depth == depth and len(layer.curves) == 2
Path('drop-columns-passed.txt').write_text('pldrag2 headless drop passed', encoding='utf-8')
