"""Exercise the shared native tag command/job/commit path without a window."""
import json
import os
from pathlib import Path
from sst_plotlab import WorksheetSession
from sst_plotlab.worksheet import plot

root = Path(os.environ["PLOTINT1_RUN"])
s = WorksheetSession()
p = s.project
sheet = p.sheets.new("Measurement")
column = sheet.add_column("Signal", [1, 2, 3], role="Y", units="A")
stable = p.define_tag("Thermal reading", unit="degC", use_as="temperature")
p.root.set_tag("Thermal reading", 26.85, unit="degC")
assert abs(column.tag(use_as="temperature", unit="K")["value"] - 300) < 1e-10
assert column.tag("Thermal reading")["inherited"]
p.root.set_tag("Run token", "001")
assert column.tag("Run token")["value"] == "001"
graph = plot(None, column)
layer = p._native.ids(5, graph.id)[0]
curve = p.by_id(p._native.ids(6, layer)[0])
curve.set_tag_legend("Run {Run token}")
objects = s.command({"action": "snapshot"})["result"]["objects"]
assert next(item for item in objects if item["id"] == curve.id)["legendTagPattern"] == "Run {Run token}"
assert sheet.id in [item.id for item in p.filter_tags("Thermal reading", "gt", 299, unit="K")]
p.rename_tag("Thermal reading", "Measured heat")
assert column.tag("Measured heat")["definition_id"] == stable
column.set_tag("Measured heat", None)
assert column.tag("Measured heat")["state"] == "suppressed"
p.undo()
assert column.tag("Measured heat")["state"] == "resolved"
p.redo()
assert column.tag("Measured heat")["state"] == "suppressed"
p.undo()
yaml = root / "headless-tags.yaml"
yaml.write_text("tags:\n  Measured heat: 99 degC\n  Run token: 002\n", encoding="utf-8")
preview = p.preview_tags(yaml)
assert preview[0]["after"]["value"] == 26.85  # own/manual beats the sidecar
assert preview[1]["after"]["value"] == "001"
p.save_tags(root / "headless-saved.yaml")
p.apply_tags()
assert column.tag("Measured heat")["value"] == 26.85
p.preview_tags()
p.save_tags(root / "headless-current.yaml")
p.root.set_tag("Unexpected unit", 7, unit="unknown")
assert column.tag("Unexpected unit")["state"] == "unknown_unit"
assert column.tag("Nothing here")["state"] == "missing"
try:
    p.apply_tags()
except ValueError as error:
    assert "tag.preview" in str(error)
else:
    raise AssertionError("stale preview applied")
project_file = root / "headless-tags.plotlab"
s._session.save(str(project_file))
other = WorksheetSession()
other._session.open(str(project_file))
assert other.project.by_id(column.id).tag("Run token")["value"] == "001"
assert other.project.by_id(column.id).tag("Measured heat")["definition_id"] == stable
before = column.tag("Run token")["value"]
p.run('project.root.set_tag("Run token", "007")\nproject.root.set_tag("Extra", "OK")')
assert column.tag("Run token")["value"] == "007"
p.undo()
assert column.tag("Run token")["value"] == before
assert column.tag("Extra")["state"] == "missing"
json.dumps(column.tags)  # all public resolver output is JSON serializable
print("pltag1 headless tag parity passed", flush=True)
