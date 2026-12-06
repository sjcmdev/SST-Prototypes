import os
from pathlib import Path
import subprocess


def test_shared_selection_and_atomic_native_set_as():
    marker = Path(os.environ['PLOTINT1_RUN']) / 'selection-passed.txt'
    marker.unlink(missing_ok=True)
    result = subprocess.run([os.environ['PLOTLAB_EXE'], '--worksheet-script',
                             str(Path(__file__).with_name('selection_headless.py'))],
                            cwd=os.environ['PLOTINT1_RUN'], capture_output=True, text=True, timeout=180)
    assert result.returncode == 0, result.stdout + result.stderr
    assert marker.is_file(), result.stdout + result.stderr
    assert marker.read_text(encoding='utf-8') == 'plselect1 headless selection passed'
