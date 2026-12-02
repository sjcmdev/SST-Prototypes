"""Run each real-app GUI test in a fresh process; keep crashes/dialogs isolated."""
from __future__ import annotations
import argparse,copy,re,shutil,subprocess,sys
from pathlib import Path
import xml.etree.ElementTree as ET

def read_case(folder: Path,name: str,returncode: int):
    case=None
    result=folder/'gui-tests.xml'
    if result.exists():
        try:case=next((copy.deepcopy(test) for test in ET.parse(result).iter('testcase') if test.get('name')==name),None)
        except ET.ParseError:pass
    if case is None:
        case=ET.Element('testcase',name=name,classname='PlotLab')
        ET.SubElement(case,'failure',message='Missing or malformed result for requested test')
    if returncode!=0 and case.find('failure') is None:
        ET.SubElement(case,'failure',message=f'GUI process exited {returncode}; see run.log').text=(folder/'run.log').read_text(encoding='utf-8')[-12000:]
    if case.find('skipped') is not None or case.get('status') in ('Unknown','Queued','Running'):
        ET.SubElement(case,'failure',message='Test did not complete')
    return case

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--app',choices=('PlotLab','JFM','ScapsLab'),default='PlotLab')
    parser.add_argument('--exe',type=Path,required=True)
    parser.add_argument('--output',type=Path,required=True)
    parser.add_argument('--filter',default='')
    parser.add_argument('--bash',default=shutil.which('bash'))
    args=parser.parse_args()
    root=Path(__file__).resolve().parents[1]
    lock=next((parent/'tools/agents/build-lock.sh' for parent in root.parents if (parent/'tools/agents/build-lock.sh').is_file()),None)
    names=re.findall(r'add\("([A-Za-z0-9_]+)"', (root/'Prototypes'/args.app/'gui-tests'/f'{args.app}GuiTests.cpp').read_text(encoding='utf-8'))
    names=[name for name in names if args.filter in name]
    if not names or not args.exe.is_file() or lock is None or not args.bash:
        parser.error('No matching tests, executable, bash or build-lock.sh')
    output=args.output.resolve();output.mkdir(parents=True,exist_ok=True)
    suite=ET.Element('testsuite',name=f'{args.app}GuiTests',tests=str(len(names)),failures='0',errors='0')
    failed=0
    for name in names:
        folder=output/name;folder.mkdir(parents=True,exist_ok=True)
        with (folder/'run.log').open('w',encoding='utf-8') as log:
            run=subprocess.run([args.bash,lock.as_posix(),args.exe.resolve().as_posix(),'--gui-tests',name,'--output',folder.as_posix()],stdout=log,stderr=subprocess.STDOUT)
        case=read_case(folder,name,run.returncode)
        bad=case.find('failure') is not None or case.find('error') is not None
        failed+=bad;suite.append(case)
        print(('FAIL' if bad else 'PASS')+' '+name,flush=True)
        # Preserve evidence after each process, including interrupted larger runs.
        suite.set('failures',str(failed));ET.ElementTree(suite).write(output/'gui-tests.xml',encoding='utf-8',xml_declaration=True)
    print(f'{len(names)-failed}/{len(names)} PASS; {failed} FAIL; {output}',flush=True)
    return bool(failed)
if __name__=='__main__':sys.exit(main())
