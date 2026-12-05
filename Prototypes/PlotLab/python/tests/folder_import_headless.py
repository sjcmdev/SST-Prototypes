"""Folder import uses the GUI command/job/commit path, without a window."""
import json
import os
from pathlib import Path
from sst_plotlab import WorksheetSession

run = Path(os.environ["PLOTINT1_RUN"])
root = Path(os.environ.get("PLTAG2_DATA", str(run / "fixture-folders")))
summary = []
for name in ("R072_15.04", "C002", "R084", "HZB"):
    session = WorksheetSession()
    profile = dict(mapping=[dict(source=column, role=role, required=False, numeric=True)
                           for column, role in (("C1", 1), ("C2", 2), ("U", 1), ("I", 2),
                                                ("Time_(s)", 1), ("Voltage_(V)", 2))])
    before = session._session.undo_depth
    sample = session.import_preview([root / name], profile)
    assert sample["ok"] and len(sample["items"]) > 0, sample
    assert session._session.undo_depth == before
    result = session.import_validate([root / name], profile)
    assert result["ok"] and result["validated"], result
    items = result["items"]
    conflicts = sum(any(f["status"] == 3 for f in i["metadata"]) for i in items)
    record = dict(folder=name, files=len(items), names_read=sum(bool(i["name_pattern"]) for i in items),
                  conflicts=conflicts, unread=sum(bool(i["unread_name"]) for i in items),
                  ready=sum(i["ready"] for i in items),
                  unmatched=[Path(i["path"]).name for i in items if not i["name_pattern"]])
    assert record["ready"] == record["files"], result
    assert record["conflicts"] == 0, result
    committed = session.import_commit()
    assert all(i["worksheet_id"] for i in committed["items"]), committed
    assert session._session.undo_depth == before + 1
    snapshot = session.command({"action": "snapshot"})["result"]
    saved = run / (root.name + "-" + name + ".plotlab")
    session._session.save(str(saved))
    reopened = WorksheetSession()
    reopened._session.open(str(saved))
    reopened_snapshot = reopened.command({"action": "snapshot"})["result"]
    for state in (snapshot, reopened_snapshot):
        for obj in state["objects"]:
            for link in obj.get("importLinks", []):
                link["path"] = link["path"].replace(chr(92), "/")
    assert reopened_snapshot["nextObjectRevision"] >= snapshot["nextObjectRevision"]
    for state in (snapshot, reopened_snapshot):
        state.pop("nextObjectRevision")
    if reopened_snapshot != snapshot:
        (run / "snapshot-before.json").write_text(json.dumps(snapshot, indent=2), encoding="utf-8")
        (run / "snapshot-after.json").write_text(json.dumps(reopened_snapshot, indent=2), encoding="utf-8")
    assert reopened_snapshot == snapshot
    session.project.undo()
    assert len(session.books) == 0
    session.project.redo()
    depth = session._session.undo_depth
    session.import_validate([root / name], profile)
    repeated = session.import_commit()
    assert session._session.undo_depth == depth, repeated
    assert all(i["reused"] and i["diff"]["unchanged"] for i in repeated["items"]), repeated
    if name == "C002":
        decimals = {i["parsed"]["source"]["decimal"] for i in items}
        assert decimals == {".", ","}, decimals
        assert all(any(f["field"] == "Thermal reading" and isinstance(f["value"], (int, float)) for f in i["metadata"]) for i in items)
    if name == "R072_15.04":
        same = [i for i in committed["items"] if Path(i["path"]).name == "Og002_001_T290K.dat"]
        assert len(same) == 2
        assert same[0]["worksheet_id"] != same[1]["worksheet_id"]
        blue = [i for i in items if "blueLED100_dark" in i["path"]]
        assert blue and all("blueLED100" in i["unread_name"] for i in blue)
        assert any(not Path(i["path"]).suffix for i in items)
    summary.append(record)
(run / (root.name + "-acceptance.json")).write_text(json.dumps(summary, indent=2), encoding="utf-8")
print("pltag2 folder headless parity passed", json.dumps(summary), flush=True)
