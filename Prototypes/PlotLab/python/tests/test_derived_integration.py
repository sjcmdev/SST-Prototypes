import os
from pathlib import Path
import subprocess


def test_typed_manual_derived_columns():
    marker = Path(os.environ['PLOTINT1_RUN']) / 'derived-passed.txt'
    marker.unlink(missing_ok=True)
    result = subprocess.run([os.environ['PLOTLAB_EXE'], '--worksheet-script',
                             str(Path(__file__).with_name('derived_headless.py'))],
                            cwd=os.environ['PLOTINT1_RUN'], capture_output=True, text=True, timeout=180)
    assert result.returncode == 0, result.stdout + result.stderr
    assert marker.read_text(encoding='utf-8') == 'plderive1 typed headless passed'
