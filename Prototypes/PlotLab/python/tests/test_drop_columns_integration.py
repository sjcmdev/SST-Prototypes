import os
from pathlib import Path
import subprocess


def test_shared_selection_drop_targets_undo_and_rejection():
    marker = Path(os.environ['PLOTINT1_RUN']) / 'drop-columns-passed.txt'
    marker.unlink(missing_ok=True)
    result = subprocess.run([os.environ['PLOTLAB_EXE'], '--worksheet-script',
                             str(Path(__file__).with_name('drop_columns_headless.py'))],
                            cwd=os.environ['PLOTINT1_RUN'], capture_output=True, text=True, timeout=180)
    assert result.returncode == 0, result.stdout + result.stderr
    assert marker.is_file(), result.stdout + result.stderr
    assert marker.read_text(encoding='utf-8') == 'pldrag2 headless drop passed'
