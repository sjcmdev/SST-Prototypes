"""Analysis template file (plreimp4): capture a chain to a file, apply it in another project to new files."""
import os
from pathlib import Path
import tempfile

import numpy as np
from sst_plotlab import WorksheetSession

root = Path(tempfile.mkdtemp(prefix="plreimp4-", dir=os.environ.get("PLREIMP4_ARTIFACTS")))
profile = dict(name="Template", version="1", delimiter=",", decimal=".", header=1, units_row=1,
               mapping=[dict(source="X", name="X", units="V", role=1),
                        dict(source="Y", name="Y", units="A", role=2)])


def write(name, text):
    path = root / name
    path.write_text(text, encoding="utf-8")
    return path


def linear(a, b):  # Y = a + b X on four rows
    return "X,Y\n[V],[A]\n" + "".join(f"{x},{a + b * x}\n" for x in range(4))


def ready(response):
    assert response["ok"] and response["validated"], response
    return response


def parameter(report, name):
    return float(np.asarray(next(column for column in report.columns if column.name == name))[0])


# Source chain: import Y = 2 + 3X, Z = 2Y, linear fit on Z.
session = WorksheetSession()
project = session.project
ready(project.prepare_import([write("first.csv", linear(2, 3))], profile=profile, destination="per_file_sheets"))
ready(project.apply_import())
sheet = project.sheet
x = sheet.columns[0]
z = sheet.add_column("Z", [0, 0, 0, 0], role="Y")
z.set_values("col(Y)*2", mode="origin")
session.recalculate(wait=True)  # formula columns recalculate asynchronously
assert np.allclose(np.asarray(z), [4, 10, 16, 22]), np.asarray(z)
report = next(item for item in sheet.analysis.fit("linear", x=x, y=z).accept() if item.name == "Fit report")
assert abs(parameter(report, "intercept") - 4) < 1e-9 and abs(parameter(report, "slope") - 6) < 1e-9, \
    (parameter(report, "intercept"), parameter(report, "slope"))

template = root / "chain.plotanalysis"
info = sheet.save_analysis_template(template, "Linear chain")
assert info["name"] == "Linear chain" and info["formulas"] == 1 and info["fits"] == 1, info
assert template.is_file()

# Another project that never saw the chain: a file without Y is blocked, the good file completes.
other = WorksheetSession().project
result = other.apply_analysis_template(template, [write("missing.csv", "X,W\n[V],[A]\n0,1\n1,2\n2,3\n3,4\n"),
                                                  write("good.csv", linear(20, 30))])
assert result["stage"] == "published", result
blocked, done = result["files"]
assert blocked["status"] == "blocked" and blocked["workbook_id"] == 0, blocked
assert blocked["preflight"] and blocked["preflight"][0]["blocked"], blocked
assert done["status"] == "done" and done["workbook_id"] and len(done["report_ids"]) == 1, done
replayed = other.by_id(done["report_ids"][0])
assert abs(parameter(replayed, "intercept") - 40) < 1e-9 and abs(parameter(replayed, "slope") - 60) < 1e-9, \
    (parameter(replayed, "intercept"), parameter(replayed, "slope"))

# One undo removes the replayed book.
other.undo()
try:
    other.by_id(done["workbook_id"])
    raise AssertionError("undo must remove the replayed book")
except (ValueError, KeyError, IndexError, RuntimeError):
    pass
print("analysis template headless passed", flush=True)
