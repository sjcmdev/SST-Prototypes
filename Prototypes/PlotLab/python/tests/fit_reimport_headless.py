"""Re-import closure for a fit: a changed source makes the attached fit stale; Recalculate rewrites the same output columns."""
import os
from pathlib import Path
import tempfile

import numpy as np
from sst_plotlab import WorksheetSession

root = Path(tempfile.mkdtemp(prefix="plreimp2-", dir=os.environ.get("PLREIMP2_ARTIFACTS")))
session = WorksheetSession()
project = session.project
profile = dict(name="Fit", version="1", delimiter=",", decimal=".", header=1, units_row=1,
               mapping=[dict(source="X", name="X", units="V", role=1),
                        dict(source="Y", name="Y", units="A", role=2)])
source_file = root / "fit.csv"


def write(data):
    source_file.write_text("X,Y\n[V],[A]\n" + data, encoding="utf-8")


def ready(response):
    assert response["ok"] and response["validated"], response
    assert all(not item["diagnostics"] for item in response["items"]), response
    return response


def parameter(report, name):
    return float(np.asarray(next(column for column in report.columns if column.name == name))[0])


write("0,2\n1,5\n2,8\n3,11\n")  # Y = 2 + 3 X
ready(project.prepare_import([source_file], profile=profile, destination="per_file_sheets"))
ready(project.apply_import())
sheet = project.sheet
x, y = sheet.columns[0], sheet.columns[1]
fit = sheet.analysis.fit("linear", x=x, y=y)
report = next(item for item in fit.accept() if item.name == "Fit report")
assert abs(parameter(report, "intercept") - 2) < 1e-9 and abs(parameter(report, "slope") - 3) < 1e-9
ids = [column.id for column in report.columns]

source = sheet.import_sources[0]
write("0,20\n1,50\n2,80\n3,110\n")  # Y = 20 + 30 X
assert ready(source.refresh())["items"][0]["diff"]["changed_cells"] == 4
ready(project.apply_import())
assert report._info["analysis_outdated"]

response = report.recalculate_fit()
assert response["ok"] and not response["analysis_outdated"], response
assert abs(parameter(report, "intercept") - 20) < 1e-9 and abs(parameter(report, "slope") - 30) < 1e-9
assert [column.id for column in report.columns] == ids
assert not report._info["analysis_outdated"]

project.undo()
assert abs(parameter(report, "intercept") - 2) < 1e-9
assert report._info["analysis_outdated"]
print("fit reimport headless passed", flush=True)
