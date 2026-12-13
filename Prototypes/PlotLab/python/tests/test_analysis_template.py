"""Exercise the embedded nanobind session for analysis template file."""
import os
from pathlib import Path
import subprocess


def test_embedded_analysis_template(tmp_path, monkeypatch):
    monkeypatch.setenv("SST_PLOTLAB_TRUST_FILE", str(tmp_path / "trust.json"))
    repo = Path(__file__).resolve().parents[4]
    executable = Path(os.environ.get("PLOTLAB_EXE", repo / "build/bin/Debug-windows-x86_64/PlotLab/PlotLab.exe"))
    script = Path(__file__).with_name("analysis_template_headless.py")
    result = subprocess.run([str(executable), "--worksheet-script", str(script)], cwd=repo,
                            capture_output=True, text=True, timeout=120)
    assert result.returncode == 0, result.stdout + result.stderr
    assert "analysis template headless passed" in result.stdout
