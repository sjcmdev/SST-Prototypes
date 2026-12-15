"""Linked column sets through the embedded native document; run with --worksheet-script."""
import numpy as np
from sst_plotlab import WorksheetSession

s = WorksheetSession()
p = s.project
sheet = p.sheets.new("Linked")
a = sheet.add_column("A", [3., 1., 2.], units="", role="Y")
b = sheet.add_column("B", [30., 10., 20.], units="", role="Y")
c = sheet.add_column("C", [5., 6., 7.], units="", role="Y")
assert len(sheet.link_sets) == 0

ls = sheet.link_sets.create("Measurement", [a, b])
assert len(sheet.link_sets) == 1 and ls.name == "Measurement"
assert [col.name for col in ls.columns] == ["A", "B"]
assert sheet.link_sets[ls.id].id == ls.id

ls.sort(a)
np.testing.assert_equal(np.asarray(a), [1, 2, 3])
np.testing.assert_equal(np.asarray(b), [10, 20, 30])
np.testing.assert_equal(np.asarray(c), [5, 6, 7])

p.undo()
np.testing.assert_equal(np.asarray(a), [3, 1, 2])
np.testing.assert_equal(np.asarray(b), [30, 10, 20])
p.redo()
np.testing.assert_equal(np.asarray(b), [10, 20, 30])

ls.unlink([b])
assert [col.name for col in ls.columns] == ["A"]
ls.delete()
assert len(sheet.link_sets) == 0

try:
    sheet.sort_together([a, c])
    raise AssertionError("sort_together must need confirm_break_rows")
except Exception as error:
    assert "confirm_break_rows" in str(error), error
print("link sets headless passed", flush=True)
