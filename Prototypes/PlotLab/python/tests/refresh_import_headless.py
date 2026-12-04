"""Stages 4/5 through real Document operations, including script recording/rollback."""
import copy
import json
import os
from pathlib import Path
import tempfile

import numpy as np
from sst_plotlab import WorksheetSession

root = Path(tempfile.mkdtemp(prefix="plimp2-", dir=os.environ.get("PLIMP2_ARTIFACTS")))
session = WorksheetSession()
project = session.project
profile = dict(name="IV", version="1", delimiter=",", decimal=".", header=1, units_row=1,
               mapping=[dict(source="X", name="X", units="V", role=1),
                        dict(source="Y", name="Y", units="A", role=2)],
               variables=[dict(id="arbitrary-rule", field="any_user_key", source=0,
                               delimiter="", numeric=False, required=True, units="custom")])


def write(name, data="1,2\n3,4\n"):
    path = root / name
    path.write_text("X,Y\n[V],[A]\n" + data, encoding="utf-8")
    return path


def ready(response):
    assert response["ok"] and response["validated"], response
    assert all(not item["diagnostics"] for item in response["items"]), response
    json.dumps(response, allow_nan=False)
    return response


a, b = write("a.csv"), write("b.csv", "100,5\n200,6\n300,7\n")
preview = ready(project.prepare_import([a, b], profile=profile, destination="append_columns"))
assert len(project.books) == 0
assert preview["items"][0]["diff"]["column_count"] == 4
ready(project.apply_import())
sheet = project.sheet
assert len(sheet.columns) == 4 and len(sheet.import_sources) == 2
assert np.isnan(np.asarray(sheet.columns[0])[-1])
np.testing.assert_array_equal(sheet.columns[2], [100, 200, 300])
assert sheet.import_sources[0].info["metadata"][0]["field"] == "any_user_key"
ids = [column.id for column in sheet.columns]
source = sheet.import_sources[0]
depth = session._session.undo_depth
assert ready(source.refresh())["items"][0]["diff"]["unchanged"]
ready(project.apply_import())
assert session._session.undo_depth == depth

write("a.csv", "1,20\n3,40\n")
diff = ready(source.refresh())["items"][0]["diff"]
assert diff["changed_cells"] == 2 and not diff["grid_changed"] and not diff["local_edits"]
assert diff["changed_columns"] == 1
ready(project.apply_import())
assert [column.id for column in sheet.columns] == ids
np.testing.assert_array_equal(sheet.columns[1], [20, 40, np.nan])
np.testing.assert_array_equal(sheet.columns[3], [5, 6, 7])
project.undo()
np.testing.assert_array_equal(sheet.columns[1], [2, 4, np.nan])
project.redo()

sheet.columns[1][0] = 9
assert ready(source.refresh())["items"][0]["diff"]["local_edits"]
blocked = project.apply_import()
assert blocked["items"][0]["diagnostics"]
ready(source.refresh())
ready(project.apply_import(replace_local=True))
np.testing.assert_array_equal(sheet.columns[3], [5, 6, 7])

# Script calls must reach Document::Execute and be replayed as one Core Undo.
write("a.csv", "1,200\n3,400\n")
code = """
from sst_plotlab.worksheet import current_project
p = current_project.get()
s = p.sheet
assert s.import_sources[0].refresh()['validated']
assert p.apply_import()['items'][0]['diagnostics'] == []
"""
before = session._session.undo_depth
result = project.run(code)
assert result["ok"], result
np.testing.assert_array_equal(sheet.columns[1], [200, 400, np.nan])
assert session._session.undo_depth == before + 1
project.undo()
np.testing.assert_array_equal(sheet.columns[1], [20, 40, np.nan])
project.redo()
write("a.csv", "1,2000\n3,4000\n")
result = project.run(code + "\nraise RuntimeError('rollback import')")
assert not result["ok"]
np.testing.assert_array_equal(sheet.columns[1], [200, 400, np.nan])

# Relink uses hash equality and keeps original provenance. A missing source is locatable.
write("a.csv", "1,200\n3,400\n")
located = root / "located.csv"
located.write_bytes(a.read_bytes())
assert not source.relink(path=b)["ok"]
assert source.relink(path=located)["ok"]
assert source.info["original_path"].endswith("a.csv")
project.undo()
assert source.info["path"].endswith("a.csv")
assert source.relink(path=located)["ok"]
saved = root / "portable.plotlab"
session._session.save(str(saved))
session._session.open(str(saved))
project = session.project
sheet = project.sheet
source = sheet.import_sources[0]
assert Path(source.info["path"]) == located
located.write_text("X,Y\n[V],[A]\n1,2000\n3,4000\n", encoding="utf-8")
assert ready(source.refresh())["items"][0]["diff"]["changed_cells"] == 2

# One sheet by rows: no sorting/dedup; metadata belongs to row segments.
rows_session = WorksheetSession()
p = rows_session.project
c, d = write("c.csv"), write("d.csv", "1,7\n0,8\n")
ready(p.prepare_import([c, d], profile=profile, destination="append_rows"))
ready(p.apply_import())
s = p.sheet
np.testing.assert_array_equal(s.columns[0], [1, 3, 1, 0])
assert s.import_sources[1].info["first_row"] == 2
assert s.import_sources[1].info["metadata"][0]["value"] == "d"
write("d.csv", "1,70\n0,80\n")
ready(s.import_sources[1].refresh())
ready(p.apply_import())
np.testing.assert_array_equal(s.columns[1], [2, 4, 70, 80])
ready(p.prepare_import([c], profile=profile, destination="append_rows", sheet=s))
ready(p.apply_import())
np.testing.assert_array_equal(s.columns[0], [1, 3, 1, 0, 1, 3])
bad = copy.deepcopy(profile)
bad["mapping"][1]["units"] = "mA"
assert not p.prepare_import([c], profile=bad, destination="append_rows", sheet=s)["validated"]

# Real 16-file HZB batch, one independent X/Y/Y group per file, every value.
hzb = WorksheetSession()
hp = hzb.project
fixture = Path(os.environ.get("SST_JFM_GUI_HZB", "D:/SJCM/01_SemiconductorStudio/tools/ui-test/testdata/jfm/HZB"))
hz_profile = hzb.execute({"op": "import.profiles"})["profiles"]["HZB IV(T)"]
paths = sorted(fixture.glob("*.dat"))
ready(hp.prepare_import(paths, profile=hz_profile, destination="append_columns"))
ready(hp.apply_import())
assert len(paths) == len(hp.sheet.import_sources) == 16 and len(hp.sheet.columns) == 48
for i, path in enumerate(paths):
    expected = np.loadtxt(path)
    for column in range(3):
        np.testing.assert_allclose(hp.sheet.columns[i * 3 + column], expected[:, column], rtol=2e-15, atol=0)
print("plimp2 refresh and one-sheet parity passed", flush=True)
