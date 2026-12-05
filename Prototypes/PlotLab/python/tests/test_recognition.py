import os
from pathlib import Path
import re
import subprocess


def test_recognition_command_job_commit_headless():
    result = subprocess.run([os.environ["PLOTLAB_EXE"], "--worksheet-script",
                             str(Path(__file__).with_name("recognition_headless.py"))],
                            cwd=os.environ["PLOTINT1_RUN"], capture_output=True, text=True, timeout=180)
    assert result.returncode == 0, result.stdout + result.stderr
    assert "pltag3 recognition headless parity passed" in result.stdout


def test_changed_recognition_paths_know_roles_not_tag_names():
    prototypes = Path(__file__).resolve().parents[4]
    engine = prototypes.parent / "SST-Libraries/PlotLab-Engine"
    files = [engine / "src/MeasurementRecognition.cpp", engine / "include/sst/plotlab/MeasurementRecognition.hpp"]
    files += [engine / "src/ImportWorkflow.cpp", engine / "include/sst/plotlab/ImportWorkflow.hpp"]
    files += [prototypes / "Prototypes/PlotLab/src" / name for name in
              ("FolderImport.cpp", "ImportPanel.cpp", "WorksheetRuntime.cpp")]
    for path in files:
        text = path.read_text(encoding="utf-8")
        assert not re.search(r'"(?:T|T_K|Area|Temperature|temperature_K|Sample|Contact)"', text), path
    assert 'resolveTagRole(p,sheet,"area")' in files[0].read_text(encoding="utf-8")
    assert 'resolveTagRole(p,sheet,"temperature")' in files[0].read_text(encoding="utf-8")
