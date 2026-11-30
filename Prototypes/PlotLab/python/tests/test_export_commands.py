import os
from pathlib import Path
import subprocess


def test_shared_export_command_formats_persistence_and_source_protection(tmp_path):
    repo = Path(__file__).resolve().parents[4]
    executable = os.environ.get("PLOTLAB_EXE", str(repo / "build/bin/Debug-windows-x86_64/PlotLab/PlotLab.exe"))
    env = dict(os.environ, SST_PLOT_EXPORT_TEST_RUN=str(tmp_path), SST_PORTABLE_ROOT=str(tmp_path / "portable"))
    result = subprocess.run([executable, "--worksheet-script", str(Path(__file__).with_name("export_headless.py"))],
                            cwd=tmp_path, env=env, capture_output=True, text=True, timeout=120)
    assert result.returncode == 0, result.stdout + result.stderr
    assert "shared graph export command passed" in result.stdout
