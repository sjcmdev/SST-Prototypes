"""Regenerates golden.json: output of python/jfm_arrhenius/fit_arrhenius.py (the reference) on fixed inputs.

Run: .venv/Scripts/python.exe Prototypes/JFM/tests/fixtures/arrhenius-te/gen_golden.py
"""
from __future__ import annotations

import json
import math
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
JFM = HERE.parents[2]
SCRIPT = JFM / "python" / "jfm_arrhenius" / "fit_arrhenius.py"
KB = 1.380649e-23 / 1.602176634e-19


def z_coth(e00: float, T: float) -> float:
    z = e00 / (KB * T)
    return z / math.tanh(z)


def make_rows(count: int, scr: bool, with_std: bool, wobble: float) -> list[list[float]]:
    rows = []
    for i in range(count):
        T = 340.0 - 15.0 * i
        if scr:
            e00, estar = 0.018, 0.045
            kbt = KB * T
            a = 1.0 / (0.5 * (1.0 - e00 * e00 / (3 * kbt * kbt) + kbt / estar))
        else:
            a = z_coth(0.022, T)
        a *= 1.0 + wobble * math.sin(1.7 * i + 0.3)
        std = 0.02 * a if with_std else 0.0
        rows.append([T, 1000.0 / T, a, std, a, std, 1e-9 * math.exp(-i), 1e-10])
    return rows


def run(mode: str, quantity: str, rows) -> dict:
    with tempfile.TemporaryDirectory() as tmp:
        src, out = Path(tmp) / "in.tsv", Path(tmp) / "out.tsv"
        lines = [f"mode\t{mode}", f"quantity\t{quantity}", "name\tT\tx\ty\tsigma_y\tA\tA_std\tI0\tI0_std"]
        for i, r in enumerate(rows):
            lines.append(f"p{i}\t" + "\t".join(repr(v) for v in r))
        src.write_text("\n".join(lines) + "\n", encoding="utf-8")
        rc = subprocess.run([sys.executable, str(SCRIPT), str(src), str(out)]).returncode
        values = dict(line.split("\t", 1) for line in out.read_text(encoding="utf-8").splitlines())
    if values.get("ok") != "1":
        return {"ok": False}
    result = {"ok": True}
    for key, value in values.items():
        if key in ("ok", "mode"):
            continue
        result[key] = [float(v) for v in value.split(",")] if key in ("fit_x", "fit_y") else float(value)
    return result


def main() -> None:
    cases = []
    for mode in ("te_ir", "te_scr"):
        for quantity in ("A", "InvA"):
            for count, scr, with_std, wobble in ((9, False, True, 0.01), (9, True, True, 0.01), (7, False, False, 0.02),
                                                 (7, True, False, 0.02), (3, False, True, 0.0), (3, True, True, 0.005),
                                                 (2, False, True, 0.0), (12, True, True, 0.05)):
                rows = make_rows(count, scr, with_std, wobble)
                cases.append({"id": f"{mode}:{quantity}:n{count}:{'scr' if scr else 'ir'}:{'std' if with_std else 'nostd'}:{wobble}",
                              "mode": mode, "quantity": quantity, "rows": rows, "expected": run(mode, quantity, rows)})
    (HERE / "golden.json").write_text(json.dumps(cases, indent=1), encoding="utf-8")
    print(len(cases), "cases,", sum(c["expected"]["ok"] for c in cases), "ok")


main()
