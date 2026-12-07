import os
from pathlib import Path
import subprocess


def test_analysis_methods_native_objects(tmp_path, monkeypatch):
    monkeypatch.setenv('PLGAD1_RUN', str(tmp_path))
    monkeypatch.setenv('SST_PLOTLAB_TRUST_FILE', str(tmp_path / 'trust.json'))
    result = subprocess.run([os.environ['PLOTLAB_EXE'], '--worksheet-script',
                             str(Path(__file__).with_name('analysis_methods_headless.py'))],
                            cwd=tmp_path, capture_output=True, text=True, timeout=180)
    assert result.returncode == 0, result.stdout + result.stderr
    assert (tmp_path / 'analysis-methods-passed.txt').read_text(encoding='utf-8') == 'passed'
