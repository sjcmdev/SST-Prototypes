import os
from pathlib import Path
import subprocess

def test_group_rules_metadata_persistence_and_export():
    result=subprocess.run([os.environ['PLOTLAB_EXE'],'--worksheet-script',str(Path(__file__).with_name('groups_headless.py'))],cwd=os.environ['PLOTINT1_RUN'],capture_output=True,text=True,timeout=180)
    assert result.returncode==0,result.stdout+result.stderr
    assert 'plgroups2 headless groups passed' in result.stdout
