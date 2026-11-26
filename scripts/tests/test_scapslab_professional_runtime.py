"""ScapsLab additions to the shared runtime subprocess acceptance."""
import json
import os
from pathlib import Path
import subprocess
import time
import pytest

ROOT=Path(__file__).resolve().parents[2]
EXE=ROOT/'build/bin/Release-windows-x86_64/ScapsLab/ScapsLab.exe'
TESTS=EXE.parent.parent/'ScapsLabTests/ScapsLabTests.exe'

def env(root):
    return dict(os.environ,SST_DIAGNOSTICS_ROOT=str(root/'diag'),SST_PORTABLE_ROOT=str(root/'portable'))

@pytest.mark.parametrize('args',[
    ['--tutorial-verify'],['--tutorial-verify',''],['--tutorial-report','x.json'],
    ['--tutorial-verify','x','--tutorial-report'],['--tutorial-verify','x','--tutorial-report','--help'],
    ['--tutorial-verify','x','--unknown'],['--tutorial-verify','x','--version'],
    ['--tutorial-verify','x','--tutorial-verify','y'],
    ['--tutorial-verify','x','--tutorial-report','a.json','--tutorial-report','b.json'],
])
def test_tutorial_usage_is_validated_before_bootstrap(args,tmp_path):
    result=subprocess.run([EXE,*args],cwd=tmp_path,env=env(tmp_path),capture_output=True,timeout=15)
    assert result.returncode==2,(result.returncode,result.stderr)
    assert b'--help' in result.stderr
    assert not list(tmp_path.iterdir())

def test_about_identity_includes_solver_source(tmp_path):
    result=subprocess.run([EXE,'--version'],cwd=tmp_path,env=env(tmp_path),capture_output=True,timeout=15)
    assert result.returncode==0
    manifest=json.loads(EXE.with_suffix('.build.json').read_text())
    assert len(manifest['dependency_sha256']['scaps_core'])==64
    assert b'scaps_core=' in result.stdout

def test_real_kill_checkpoint_restores_copy_and_preserves_original(tmp_path):
    environment=env(tmp_path);environment['SST_SCAPSLAB_RECOVERY_TEST_MODE']='write'
    command=[TESTS,'--gtest_filter=ScapsLabRecoveryProcess.KillCheckpointAndRestoreCopy']
    with (tmp_path/'writer.log').open('wb') as log:
        process=subprocess.Popen(command,cwd=tmp_path,env=environment,stdout=log,stderr=subprocess.STDOUT)
        try:
            deadline=time.monotonic()+30
            while not (tmp_path/'kill-ready').is_file():
                assert process.poll() is None,(process.returncode,(tmp_path/'writer.log').read_text())
                assert time.monotonic()<deadline
                time.sleep(.02)
            process.kill();process.wait(timeout=15)
        finally:
            if process.poll() is None:process.kill();process.wait(timeout=15)
    environment['SST_SCAPSLAB_RECOVERY_TEST_MODE']='restore'
    result=subprocess.run(command,cwd=tmp_path,env=environment,capture_output=True,timeout=30)
    (tmp_path/'restore.log').write_bytes(result.stdout+result.stderr)
    assert result.returncode==0,result.stdout+result.stderr
