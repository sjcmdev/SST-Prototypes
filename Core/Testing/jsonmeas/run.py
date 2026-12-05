"""Opt-in runner. One build/test process per build-lock acquisition.

python -B Core/Testing/jsonmeas/run.py --out <job directory> build|bench
No git commands; all native builds are MSVC Release in SST-Prototypes/build.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import time

ROOT=Path(__file__).resolve().parents[3]
STUDIO=ROOT.parents[2]
LIB=ROOT.parent/'SST-Libraries'
LOCK=STUDIO/'tools/agents/build-lock.sh'
BASH='D:/Aplications/Git/Git/usr/bin/bash.exe'
MSBUILD='C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/MSBuild/Current/Bin/MSBuild.exe'
CASES={
    'CapLab': ['fit','small','typical','large'],
    'JFM':['0','128','1024','4096'],
    'PlotLab':['column','project1m','project10m','graph100000','graph1000000','hdf','dlts'],
    'ScapsLab':['device'],
}

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out',type=Path,required=True)
    parser.add_argument('action',choices=['build','bench'])
    parser.add_argument('--module',choices=list(CASES))
    parser.add_argument('--case')
    parser.add_argument('--tag',default='baseline')
    parser.add_argument('--cap-leaf',action='store_true',help='Exact CV binding fallback; project execute remains NOT MEASURED')
    args=parser.parse_args()
    out=args.out.resolve();out.mkdir(parents=True,exist_ok=True)
    env=os.environ.copy()
    env.update(BUILD_LOCK_SLOTS='4',PYTHONDONTWRITEBYTECODE='1',OMP_NUM_THREADS='1',OPENBLAS_NUM_THREADS='1',MKL_NUM_THREADS='1',
               SST_BUILD_PROTOTYPES=','.join(CASES),SST_PYTHON_LIB_DIR=str(Path(sys.base_prefix)/'libs'),
               SST_SCAPS_CORE=str(STUDIO/'scaps_core'),JSONMEAS_COMMON=str(Path(__file__).parent),JSONMEAS_OUT=str(out),JSONMEAS_RUN=args.tag)
    def run(label,command):
        started=time.time()
        print(label,flush=True)
        if label.startswith('bench-'):
            state=subprocess.run(['tasklist','/FO','CSV'],capture_output=True,check=True)
            (out/(label+'.processes.csv')).write_bytes(state.stdout)
        log_path=out/(label+'.log')
        attempt=1
        while log_path.exists():
            attempt+=1;log_path=out/(label+f'-{attempt}.log')
        with log_path.open('wb') as log:
            log.write((json.dumps(list(map(str,command)))+'\n').encode());log.flush()
            code=subprocess.call([BASH,str(LOCK),*map(str,command)],cwd=ROOT,env=env,stdout=log,stderr=subprocess.STDOUT)
        with (out/'commands.jsonl').open('a',encoding='utf-8') as f:
            f.write(json.dumps(dict(label=label,log_file=str(log_path),command=list(map(str,command)),exit_code=code,wall_s=time.time()-started))+'\n')
        print(label,'exit',code,flush=True)
        if code: raise SystemExit(code)
    modules=[args.module] if args.module else CASES
    if args.action=='build':
        run('generate',[ROOT/'Vendor/Binaries/Premake/Windows/premake5.exe','--file=Core/Testing/jsonmeas/premake5.lua','vs2022'])
        for module in modules:
            target='CapLabJsonBench' if module=='CapLab' and args.cap_leaf else module+'Tests'
            run('build-'+target,[MSBUILD,ROOT/f'build/generated/vs2022/{target}/{target}.vcxproj',
                '-p:Configuration=Release','-p:Platform=x64','-nr:false','-m:3','-p:CL_MPCount=6','-v:minimal'])
    else:
        for module in modules:
            target='CapLabJsonBench' if module=='CapLab' and args.cap_leaf else module+'Tests'
            exe=ROOT/f'build/bin/Release-windows-x86_64/{target}/{target}.exe'
            with (out/'binaries.jsonl').open('a',encoding='utf-8') as f:
                f.write(json.dumps(dict(module=module,file=str(exe),sha256=hashlib.sha256(exe.read_bytes()).hexdigest()))+'\n')
            cases=['fit'] if args.cap_leaf and module=='CapLab' else CASES[module]
            for case in ([args.case] if args.case else cases):
                env['JSONMEAS_CASE']=case
                script=(LIB/'tests/bench_json_boundary.py' if case.startswith('graph') or case in ('hdf','dlts') else
                        ROOT/f'Prototypes/{module}/tests/bench_json_boundary.py')
                env['JSONMEAS_SCRIPT']=str(script)
                temporary=out/('scratch-'+module+'-'+case);temporary.mkdir(exist_ok=True)
                env['TEMP']=env['TMP']=str(temporary)
                env['SST_DIAGNOSTICS_ROOT']=str(out/('diagnostics-'+module+'-'+case+'-'+args.tag))
                run('bench-'+module+'-'+case+'-'+args.tag,[exe,'--gtest_also_run_disabled_tests',
                    f'--gtest_filter=JsonBoundaryBench.DISABLED_{module}',f'--gtest_output=xml:{out}/test-{module}-{case}.xml'])

if __name__=='__main__':main()
