import os
from pathlib import Path
import re
import subprocess


def test_headless_tags():
    result = subprocess.run([os.environ["PLOTLAB_EXE"], "--worksheet-script",
                             str(Path(__file__).with_name("tags_headless.py"))],
                            cwd=os.environ["PLOTINT1_RUN"], capture_output=True, text=True, timeout=120)
    assert result.returncode == 0, result.stdout + result.stderr
    assert "pltag1 headless tag parity passed" in result.stdout


def test_no_hardcoded_tag_names_in_tag_paths():
    prototypes = Path(__file__).resolve().parents[4]
    libraries = prototypes.parent / "SST-Libraries"
    paths = [libraries / "PlotLab-Engine" / name for name in (
        "include/sst/plotlab/Tags.hpp", "src/Tags.cpp", "src/GroupRules.cpp", "src/GraphTemplates.cpp")]
    paths += [prototypes / "Prototypes/PlotLab/src" / name for name in (
        "FolderImport.cpp", "TagPanel.cpp", "TagsYaml.cpp", "TagsPython.hpp", "PlotLabWorkspace.cpp", "PlotWorkflowPanel.cpp")]
    for path in paths:
        text = path.read_text(encoding="utf-8-sig")
        assert "T_K" not in text, path
        assert not re.search(r'\b(?:key|field|name)\s*=\s*"T"', text), path
    engine = (libraries / "PlotLab-Engine/include/sst/plotlab/Engine.hpp").read_text(encoding="utf-8-sig")
    assert 'key = "T_K"' not in engine
