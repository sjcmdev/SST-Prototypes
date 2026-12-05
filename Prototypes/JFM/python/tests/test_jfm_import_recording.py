import json

import sst_jfm


def test_import_publishes_domain_ids_and_replays_its_full_options(tmp_path):
    path = tmp_path / "record's_300K.dat"
    path.write_text("V [V];I [A]\n0;1,5\n1;2,5\n")
    project = sst_jfm.new_import_project("recording")
    request = dict(paths=[str(path)], options=dict(
        series_layout="single", delimiter=";", decimal_separator=",",
        temperature_extraction="auto", name_pattern="{stem}"), series_name="Owner series")
    original = sst_jfm.import_data(request)
    assert original["ok"], original
    assert original["project_id"] == project
    assert original["series"][0]["characteristic_id"] > 0
    assert original["series"][0]["current_A"] == [1.5, 2.5]
    source = sst_jfm.import_history(project)
    assert "import_data" in source and "decimal_separator" in source
    replay_project = sst_jfm.new_import_project("replay")
    scope = {}
    exec(source, scope)
    replay = scope["_import"]
    assert replay["project_id"] == replay_project
    assert replay["series"] == original["series"]
    assert sst_jfm.import_history(replay_project) == source
    json.dumps(replay, allow_nan=False)


def test_existing_import_series_also_publishes_domain_data(tmp_path):
    path = tmp_path / "series_310K.dat"
    path.write_text("V;I_300K;I_310K\n0;1;2\n1;3;4\n")
    sst_jfm.new_import_project("existing entry point")
    result = sst_jfm.import_series(str(path), "wide")
    assert result["ok"], result
    assert len({curve["characteristic_id"] for curve in result["series"]}) == 2
    assert all(curve["characteristic_id"] for curve in result["series"])


def test_reimport_uses_the_same_domain_command_and_recording_undo(tmp_path):
    path = tmp_path / "reimport_300K.dat"
    path.write_text("V [V];I [A]\n0;1\n1;2\n")
    sst_jfm.new_import_project("reimport")
    imported = sst_jfm.import_series(str(path), "single")
    assert imported["ok"]
    same = sst_jfm.reimport(dict(preview_only=False))
    assert same["ok"] and same["diffs"][0]["unchanged"], same
    assert same["revision_before"] == same["revision_after"]
    path.write_text("V [V];I [A]\n0;3\n2;4\n")
    blocked = sst_jfm.reimport(dict(preview_only=False))
    assert not blocked["ok"] and blocked["diffs"][0]["grid_changed"], blocked
    applied = sst_jfm.reimport(dict(preview_only=False, accept_grid=True))
    assert applied["ok"], applied
    history = sst_jfm.import_history()
    assert "sst_jfm.reimport" in history
    assert sst_jfm.undo()["ok"]
    assert "sst_jfm.reimport" not in sst_jfm.import_history()
    assert sst_jfm.redo()["ok"]
    assert sst_jfm.import_history() == history
