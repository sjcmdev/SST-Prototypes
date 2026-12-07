import os
from pathlib import Path
import subprocess


def test_quick_fit_rest_native_command_job(tmp_path, monkeypatch):
    monkeypatch.setenv('PLGAD3_RUN', str(tmp_path))
    monkeypatch.setenv('SST_PLOTLAB_TRUST_FILE', str(tmp_path / 'trust.json'))
    result = subprocess.run([os.environ['PLOTLAB_EXE'], '--worksheet-script',
                             str(Path(__file__).with_name('quick_fit_rest_headless.py'))],
                            cwd=tmp_path, capture_output=True, text=True, timeout=180)
    assert result.returncode == 0, result.stdout + result.stderr
    assert (tmp_path / 'quick-fit-rest-passed.txt').read_text(encoding='utf8') == 'passed'
