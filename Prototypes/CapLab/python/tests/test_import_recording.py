import json

from caplab import empty_project, execute, import_history


def test_native_import_history_replays_domain_data_and_provenance(tmp_path):
    path = tmp_path / "owner's_300K.dat"
    path.write_text("100 1e-9 1e6\n1000 2e-9 1e6\n")
    request = dict(operation="import", path=str(path), options=dict(
        profile="lab_as_cp_rp", temperature_K=300,
        metadata_rules={"arbitrary_operator_key": "{stem_0}"}))
    imported = execute(empty_project(), request)
    assert imported["ok"], imported
    project = imported["project"]
    profile = execute(project, dict(operation="profile", action="save", name="owner's instrument",
                                   options=dict(profile="lab_as_cp_rp", custom_owner_option="keep")))
    assert profile["ok"], profile
    project = profile["project"]
    assert project["measurements"] or project["sweeps"]
    script = import_history(project)
    assert "caplab.execute" in script and "arbitrary_operator_key" in script
    scope = {}
    exec(script, scope)
    replay = scope["project"]
    # A replay creates a distinct project; imported stable object IDs remain equal.
    replay["id"] = project["id"]
    replay["engine"]["id"] = project["engine"]["id"]
    assert replay == project
    json.dumps(scope["project"], allow_nan=False)


def test_recording_survives_file_roundtrip(tmp_path):
    path = tmp_path / "measurement_300K.dat"
    path.write_text("100 1e-9 1e6\n1000 2e-9 1e6\n")
    result = execute(empty_project(), dict(operation="import", path=str(path),
        options=dict(profile="lab_as_cp_rp", temperature_K=300)))
    assert result["ok"], result
    saved = execute(result["project"], dict(operation="save_as", path=str(tmp_path / "record.caplab.json")))
    assert saved["ok"], saved
    reopened = execute(empty_project(), dict(operation="open", path=str(tmp_path / "record.caplab.json")))
    assert reopened["ok"], reopened
    assert import_history(reopened["project"]) == import_history(result["project"])
