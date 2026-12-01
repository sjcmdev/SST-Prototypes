import importlib.util,os,tempfile,unittest
from pathlib import Path
SPEC=importlib.util.spec_from_file_location('gui_runner',Path(__file__).parents[1]/'run_plotlab_gui_tests.py')
runner=importlib.util.module_from_spec(SPEC);SPEC.loader.exec_module(runner)
class GuiRunner(unittest.TestCase):
    def test_incomplete_and_crashed_process_never_pass(self):
        with tempfile.TemporaryDirectory(dir=os.environ.get('SST_TEST_OUTPUT')) as tmp:
            folder=Path(tmp);(folder/'run.log').write_text('app assertion')
            self.assertIsNotNone(runner.read_case(folder,'PL_01_Test',0).find('failure'))
            (folder/'gui-tests.xml').write_text('<testsuite><testcase name="PL_01_Test" status="Success"/><testcase name="Other"><skipped/></testcase></testsuite>')
            self.assertIsNone(runner.read_case(folder,'PL_01_Test',0).find('failure'))
            self.assertIsNotNone(runner.read_case(folder,'PL_01_Test',1).find('failure'))
            (folder/'gui-tests.xml').write_text('<broken>')
            self.assertIsNotNone(runner.read_case(folder,'PL_01_Test',0).find('failure'))
            (folder/'gui-tests.xml').write_text('<testsuite><testcase name="PL_01_Test" status="Running"/></testsuite>')
            self.assertIsNotNone(runner.read_case(folder,'PL_01_Test',0).find('failure'))
if __name__=='__main__':unittest.main()
