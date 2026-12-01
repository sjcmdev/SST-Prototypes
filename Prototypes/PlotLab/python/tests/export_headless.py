"""Exercise the shared Core export command/job through the real nanobind host."""
import json
import os
from pathlib import Path
import shutil
from PIL import Image

import _sst_plotlab
from sst_plotlab import WorksheetSession
from sst_plotlab.worksheet import plot

root = Path(os.environ["SST_PLOT_EXPORT_TEST_RUN"])
session = WorksheetSession()
sheet = session.project.sheets.new("Export fixture")
x = sheet.add_column("Voltage", [0., 1., 2.], units="V", role="X")
y = sheet.add_column("Signal", [1., 2., 1.5], units="mA", role="Y")
graph = plot(x, y)
project = root / "source.plotlab"
session._session.save(str(project))
editor = _sst_plotlab.PlotSession(project.read_text(encoding="utf-8"))
layer = session._session.ids(5, graph.id)[0]
assert editor.edit(layer, dict(action="legend", legend=dict(visible=True, outside=True, position=4)))["ok"]
options = dict(format="png", width_mm=80., height_mm=60., dpi=254., quality=89,
               pixels=False, as_shown=False, transparent=False, background=[1., 1., 1.])
for format in ("png", "svg", "pdf", "eps", "emf", "jpeg", "tiff", "bmp", "webp"):

    options.update(format=format, transparent=format in ("png", "tiff"))
    destination = root / ("graph." + format)
    result = editor.export_graph(graph.id, str(destination), options)
    assert result["ok"], result
    assert destination.stat().st_size > 500
    if directory := os.environ.get("SST_PLOT_EXPORT_ARTIFACT_DIR"):
        shutil.copyfile(destination, Path(directory) / ("plotlab." + format))

# Settings survive the actual project file edge and a fresh binding session.
saved = root / "export-session.plotlab"
editor.save(str(saved))
reopened = _sst_plotlab.PlotSession(saved.read_text(encoding="utf-8"))
stored = next(obj["exportOptions"] for obj in json.loads(reopened.project_json())["objects"] if "exportOptions" in obj)
assert stored == options
for quality in (10, 95):
    destination = root / f"quality-{quality}.jpeg"
    result = reopened.export_graph(graph.id, str(destination), dict(options, format="jpeg", quality=quality, transparent=False))
    assert result["ok"], result
with Image.open(root / "quality-10.jpeg") as low, Image.open(root / "quality-95.jpeg") as high:
    assert sum(low.quantization[0]) > sum(high.quantization[0])

# The new shared command must not replace a file with a different format.
protected = root / "measurement.csv"
protected.write_bytes(b"measurement data")
options.update(format="png", transparent=False)
result = reopened.export_graph(graph.id, str(protected), options)
assert not result["ok"] and result["error"]["code"] == "plot.export.invalid"
assert protected.read_bytes() == b"measurement data"

# Matching image extensions must also protect an imported source image.
image = root / "source-image.png"
image.write_bytes(b"original source image")
data = json.loads(reopened.project_json())
worksheet = next(obj for obj in data["objects"] if obj["type"] == 2)
worksheet["source"]["path"] = str(image)
source_session = _sst_plotlab.PlotSession(json.dumps(data))
result = source_session.export_graph(graph.id, str(image), options)
assert not result["ok"] and image.read_bytes() == b"original source image"
invalid = root / "invalid.jpeg"
invalid.write_bytes(b"previous export")
result = reopened.export_graph(graph.id, str(invalid), dict(options, format="jpeg", quality=94.5))
assert not result["ok"] and invalid.read_bytes() == b"previous export"

# The batch operation uses the same command and stages every graph before commit.
second_graph = plot(x, y, kind="scatter")
session._session.save(str(project))
batch_data = json.loads(project.read_text(encoding="utf-8"))
for obj in batch_data["objects"]:
    if obj["id"] in (graph.id, second_graph.id): obj["name"] = "Pomiar żółć"
batch = _sst_plotlab.PlotSession(json.dumps(batch_data, ensure_ascii=False))
directory = root / "batch"
directory.mkdir()
result = batch.export_all(str(directory), options)
assert result["ok"] and len(result["paths"]) == 2, result
assert len(list(directory.glob("*.png"))) == 2
assert all(Path(path).name.startswith("Pomiar żółć-") for path in result["paths"])
print("shared graph export command passed: eight formats, settings round-trip, source protection, batch", flush=True)
