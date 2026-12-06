from pathlib import Path
import numpy as np
from sst_plotlab import WorksheetSession, AnalysisRecipe, ScientificOperation, AnalysisMethod, RecomputeState
s = WorksheetSession()
a = s.sheets.new('Source')
x = a.add_column('X', [0., 1., 3., 6., 10.], role='X', units='s')
y = a.add_column('Y', [0., 1., 9., 36., 100.], units='V')
r = AnalysisRecipe()
r.worksheet_id, r.x_column_id, r.y_column_id = a.id, x.id, y.id
settings = r.settings
settings.operation = ScientificOperation.Derivative
r.settings = settings
out = s.derive(r)
assert s.recompute_info(out).state == RecomputeState.Clean
native = s._session
before = native.values(out)
np.testing.assert_allclose(before, [0, 2, 6, 12, 20], atol=1e-10)
y[:] = [0., 2., 18., 72., 200.]
assert s.recompute_info(out).stale
np.testing.assert_allclose(native.values(out), before)
depth = native.undo_depth
s.recalculate()
assert native.undo_depth == depth + 1 and not s.recompute_info(out).stale
np.testing.assert_allclose(native.values(out), [0, 4, 12, 24, 40], atol=1e-10)
native.undo()
assert s.recompute_info(out).stale
s.recalculate()
r = s.derived_recipe(out)
settings = r.settings
settings.method = AnalysisMethod.LocalPolynomial
settings.degree, settings.window_points = 2, 5
r.settings = settings
s.update_derived(out, r)
assert s.recompute_info(out).stale
s.recalculate()
runs = s.recompute_info(out).runs
y.name = 'Renamed'
y.comments = 'Owner comment'
assert s.recompute_info(out).runs == runs and not s.recompute_info(out).stale
np.testing.assert_allclose(before, [0, 2, 6, 12, 20], atol=1e-10)  # Immutable old result still owns its buffer.
sheet = s.project.by_id(native.info(out)['parent'])
tail = sheet.add_column('Tail', [0.] * 5)
tail.set_values('col("Renamed derivative")*2', mode='origin')
prior_tail = native.values(tail.id)
y[:] = [0., 3., 27., 108., 300.]
np.testing.assert_allclose(native.values(tail.id), prior_tail)
assert s.recompute_info(out).stale
s.recalculate()
np.testing.assert_allclose(native.values(tail.id), [0, 12, 36, 72, 120], atol=1e-8)
Path('derived-passed.txt').write_text('plderive1 typed headless passed', encoding='utf-8')
