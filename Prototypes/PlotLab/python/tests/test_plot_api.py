import ast
import os
from pathlib import Path
import subprocess


def test_plot_object_api():
    result = subprocess.run(
        [os.environ["PLOTLAB_EXE"], "--worksheet-script", str(Path(__file__).with_name("plot_api_headless.py"))],
        cwd=os.environ["PLOTINT1_RUN"], capture_output=True, text=True, timeout=180)
    assert result.returncode == 0, result.stdout + result.stderr
    assert "plapi1 raw publication regression passed" in result.stdout
    assert "plapi1 object API passed" in result.stdout


def test_plot_object_stubs_match_public_signatures():
    root = Path(__file__).parents[1] / "sst_plotlab"
    def signatures(path):
        tree = ast.parse(path.read_text(encoding="utf-8"))
        return {cls.name: [(node.name, ast.dump(node.args), ast.dump(node.returns) if node.returns else None,
                            [ast.dump(d) for d in node.decorator_list])
                           for node in cls.body if isinstance(node, ast.FunctionDef)
                           and (not node.name.startswith("_") or node.name in {"__init__", "__getitem__", "__iter__", "__len__", "__delitem__"})]
                for cls in tree.body if isinstance(cls, ast.ClassDef)}
    assert signatures(root / "graphs.py") == signatures(root / "graphs.pyi")
    stub = (root / "graphs.pyi").read_text(encoding="utf-8")
    assert "__getattr__" not in stub and "Any" not in stub
    assert (root / "py.typed").is_file()
