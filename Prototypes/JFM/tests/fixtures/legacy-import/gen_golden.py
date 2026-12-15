"""Regenerates golden.json: the Python jfm_import output (the reference) for cases.json.

Run: .venv/Scripts/python.exe Prototypes/JFM/tests/fixtures/legacy-import/gen_golden.py
Doubles are compared bit-exactly through an FNV-1a hash of their little-endian bytes.
"""
from __future__ import annotations

import json
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
JFM = HERE.parents[2]
sys.path.insert(0, str(JFM / "python"))
sys.path.insert(0, str(JFM.parents[1] / "Core" / "ScientificRuntime" / "Python"))
from jfm_import.cpp_adapter import _parse_options, _parser_name_for  # noqa: E402
from jfm_import.dat_parser import parse_dat  # noqa: E402
from jfm_import.scaps_iv_parser import parse_scaps_iv  # noqa: E402


def fnv(values) -> str:
    h = 0xCBF29CE484222325
    for byte in b"".join(struct.pack("<d", float(v)) for v in values):
        h = ((h ^ byte) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return f"{h:016x}"


def column(data, columns, role, fallback):
    index = next((i for i, c in enumerate(columns) if c.get("role") == role), fallback)
    return [] if index >= data.shape[1] else data[:, index].tolist()


def norm(text: str) -> str:
    return text.replace(str(JFM), "<ROOT>")


def run(case: dict) -> dict:
    options = dict(case["options"])
    if case.get("sample"):
        options["preview_bytes"] = 256 * 1024
    path = JFM / case["file"]
    name = options.get("parser", "auto")
    if name == "auto":
        name = _parser_name_for(path)
    parser = parse_scaps_iv if name == "scaps_iv" else parse_dat
    try:
        result = parser(path, _parse_options(options))
    except ValueError:
        return {"error": True}
    curves = []
    for index, curve in enumerate(result["curves"]):
        data, cols = curve["data"], curve["columns"]
        meta = curve["metadata"]
        current = next((i for i, c in enumerate(cols) if c.get("role") == "current"), 1)
        curves.append({
            "name": norm(curve["name"]),
            "record_key": str(index),
            "temperature": meta.get("temperature_K"),
            "temperature_source": meta.get("temperature_source"),
            "metadata": {k: norm("" if v is None else str(v)) for k, v in meta.items()},
            "columns": [[c["name"], c["unit"] or "", c["role"]] for c in cols],
            "sweep": [curve["sweep"]["direction"], curve["sweep"]["v_start"], curve["sweep"]["v_stop"], curve["sweep"]["n_points"]],
            "warnings": curve["warnings"],
            "header": "\n".join(curve["header_lines"]),
            "rows": int(data.shape[0]),
            "voltage": fnv(column(data, cols, "voltage", 0)),
            "current": fnv(column(data, cols, "current", 1)),
            "density": fnv(column(data, cols, "current_density", current)),
        })
    return {"parser": result["parser"], "warnings": result["warnings"], "curves": curves}


def main() -> None:
    cases = json.loads((HERE / "cases.json").read_text(encoding="utf-8"))
    golden = {case["id"]: run(case) for case in cases}
    (HERE / "golden.json").write_text(json.dumps(golden, indent=1, sort_keys=True), encoding="utf-8")
    print(len(golden), "cases")


main()
