"""Runs inside CapLabTests' embedded Python to build the gallery project."""
import json
import os
import subprocess
import sys
from pathlib import Path


def test_build_gallery_project(tmp_path):
    root = Path(__file__).resolve().parents[2]
    output = Path(os.environ.get("SST_GALLERY_PROJECT", str(tmp_path / "gallery.caplab.json")))
    if "sst_caplab" not in sys.modules:
        from scripts.prototype_cli import target_executable_path
        executable = next((target_executable_path("CapLabTests", configuration) for configuration in ("Release", "Debug")
                           if target_executable_path("CapLabTests", configuration).is_file()), None)
        assert executable is not None, "Build CapLabTests before running the gallery integration test"
        environment = dict(os.environ, SST_GALLERY_PROJECT=output.as_posix(), SST_RUN_PYTEST=Path(__file__).as_posix(),
                           SST_ROOT_PYTHON_PATHS=json.dumps(sys.path),
                           PYTEST_ADDOPTS="--basetemp=" + (tmp_path / "embedded").as_posix())
        result = subprocess.run([executable, "--gtest_filter=PrototypePython.EmbeddedRoundtrip"], cwd=root,
                                env=environment, capture_output=True, text=True)
        assert result.returncode == 0, result.stdout + result.stderr
        assert json.loads(output.read_text(encoding="utf-8"))["sweeps"][0]["temperature_K"] == 100
        return
    from caplab import parse_lab_as, project_from_preview
    fixture = root / "Prototypes/CapLab/tests/fixtures/cf_100K_7.dat"
    project = project_from_preview(parse_lab_as(fixture.read_text(), str(fixture)), 100)
    assert project["sweeps"][0]["temperature_K"] == 100
    output.write_text(json.dumps(project, indent=2), encoding="utf-8")
