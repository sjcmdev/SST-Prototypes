import os
from pathlib import Path
import subprocess


def test_folder_command_job_commit_headless():
    result = subprocess.run([os.environ["PLOTLAB_EXE"], "--worksheet-script",
                             str(Path(__file__).with_name("folder_import_headless.py"))],
                            cwd=os.environ["PLOTINT1_RUN"], capture_output=True, text=True, timeout=180)
    assert result.returncode == 0, result.stdout + result.stderr
    assert "pltag2 folder headless parity passed" in result.stdout
