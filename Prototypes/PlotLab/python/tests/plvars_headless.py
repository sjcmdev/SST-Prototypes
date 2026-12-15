"""Sheet variables and indexof through the same native functions the GUI and formulas use."""
import numpy as np
from sst_plotlab import WorksheetSession

s = WorksheetSession()
p = s.project
sheet = p.sheets.new('Vars')
a = sheet.add_column('A', [300, 600, 2], units='K', role='X')
sheet.vars["T"] = 300
assert sheet.vars["T"] == 300.0
assert "T" in sheet.vars and len(sheet.vars) == 1
sheet.vars.set("Label", "sample 1", unit="", comment="test")
assert sheet.vars["Label"] == "sample 1"

c = sheet.add_column('C', [0, 0, 0])
c.set_values('col(A)/var("T")', mode='origin')
assert np.allclose(np.asarray(c)[:2], [1, 2]), np.asarray(c)
sheet.vars["T"] = 600
assert np.allclose(np.asarray(c)[:2], [0.5, 1]), np.asarray(c)

try:
    del sheet.vars["T"]
    raise AssertionError("delete of a used variable must be refused")
except (ValueError, RuntimeError) as error:
    assert "used by" in str(error), str(error)
assert "T" in sheet.vars

hit = a.indexof(600, 0.5)
assert hit == (1, 600.0, 0.0), hit
assert a.indexof(12345, 1) is None
records = a.indexof(600, 1000, 0, 0)
assert records['row'].tolist() == [1, 0, 2], records
assert records['distance'].tolist() == [0.0, 300.0, 598.0], records
assert a.count_matches(600, 1000) == 3
try:
    a.indexof(600, 1, 0, -1)
    raise AssertionError("negative n must be refused")
except ValueError:
    pass
assert a.nearest(590) == (1, 600.0, 10.0), a.nearest(590)
assert a.value(2) == 2.0 and a.value(9) is None
print("pyvars1 sheet variables and indexof passed", flush=True)
