"""REC native binding parity: the same import command/job/commit as the GUI."""
import os
from pathlib import Path
import numpy as np
import _sst_plotlab as native
from sst_plotlab import WorksheetSession

run = Path(os.environ["PLOTINT1_RUN"])
root = run / "recognition-python"
root.mkdir(exist_ok=True)
(root / "tags.yaml").write_text("define: {Footprint: {unit: cm2, use_as: area}}\ntags: {Footprint: 0.5}\n")
(root / "iv.dat").write_text("U\tI\nV\tA\n1\t.1\n2\t.1\n3\t.1\n4\t.08\n")
session = WorksheetSession()
preview = session.import_validate([root], {})
assert not preview["validated"], preview
recognition = session.import_recognitions[0]
assert isinstance(recognition, native.MeasurementRecognition)
assert recognition.selected == "iv" and not recognition.processing_confirmed
assert recognition.candidates[0].profile == "iv"
settings = dict(extra={"measurement.confirm.iv": "1"})
preview = session.import_validate([root], settings)
assert preview["validated"], preview
result = session.import_commit()
assert result["items"][0]["worksheet_id"], result
assert session._session.undo_depth == 1
sheet = session.sheets[0]
np.testing.assert_allclose(np.asarray(sheet.columns[1]), [.1, .1, .1, .08])
np.testing.assert_allclose(np.asarray(sheet.columns[2]), [.2, .2, .2, .16])
assert len(session.graphs) == 1
session.project.undo()
assert len(session.books) == 0
session.project.redo()
assert len(session.books) == 1
saved = run / "recognition-python.plotlab"
session._session.save(str(saved))
reopened = WorksheetSession()
reopened._session.open(str(saved))
np.testing.assert_allclose(np.asarray(reopened.sheets[0].columns[2]), [.2, .2, .2, .16])

# Owner extension: native profile data uses the existing validator and graph processor.
profile = native.MeasurementProfile()
profile.id, profile.label = "owner-signal", "Owner signal"
columns = []
for name, unit in (("Exposure", "s"), ("Signal", "V")):
    column = native.MeasurementColumn()
    column.name, column.unit = name, unit
    columns.append(column)
profile.columns = columns
native.register_measurement_profile(profile)
custom = run / "custom-profile.dat"
custom.write_text("Exposure\tSignal\ns\tV\n1\t2\n3\t4\n")
other = WorksheetSession()
preview = other.import_validate([custom], dict(extra={"measurement.confirm.owner-signal": "1"}))
assert preview["validated"], preview
assert other.import_recognitions[0].selected == profile.id
assert other.import_commit()["items"][0]["worksheet_id"]
assert len(other.graphs) == 1
print("pltag3 recognition headless parity passed", flush=True)
