import os
from pathlib import Path
import subprocess


def test_typed_folder_contents_headless():
    result = subprocess.run([os.environ["PLOTLAB_EXE"], "--worksheet-script",
                             str(Path(__file__).with_name("folder_contents_headless.py"))],
                            cwd=os.environ["PLOTINT1_RUN"], capture_output=True, text=True, timeout=120)
    assert result.returncode == 0, result.stdout + result.stderr
    assert "plfolder1 typed Python parity passed" in result.stdout
