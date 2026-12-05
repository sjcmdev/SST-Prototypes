import pytest
from caplab import execute, parse_lab_as, project_from_preview


def project():
    return project_from_preview(parse_lab_as("100 1e-9 1e6\n1000 2e-9 1e6", "initial.dat"), 300)


def test_bounded_preview_then_full_validation_rejects_bad_tail(tmp_path):
    source = tmp_path / "large.dat"
    source.write_text("".join(f"{i} 1e-9 1e6\n" for i in range(1, 30001)) + "broken tail\n")
    before = project()
    sample = execute(before, dict(operation="preview", path=str(source), sample_only=True))
    assert sample["ok"], sample
    item = sample["sources"][0]
    assert not item["fully_validated"]
    assert 0 < len(item["preview"]["columns"][0]) < 30000
    assert sample["project"] == before
    validated = execute(before, dict(operation="import", path=str(source)))
    assert not validated["ok"] and validated["project"] == before


def test_arbitrary_metadata_and_recorded_header_decision(tmp_path):
    source = tmp_path / "sample_300K.dat"
    source.write_text("# T = 280 K\n100 1e-9 1e6\n1000 2e-9 1e6\n")
    before = project()
    options = dict(profile="lab_as_cp_rp", metadata_rules={"arbitrary_operator_key": "{stem_0}"})
    blocked = execute(before, dict(operation="import", path=str(source), options=options))
    assert not blocked["ok"] and blocked["project"] == before
    profile = dict(schema_version=2, index_base=0, name="Reviewed header", variables=[],
                   resolutions=[dict(path=str(source), field="temperature_K", rule="caplab.header/header", reason="Instrument header reviewed")])
    accepted = execute(before, dict(operation="import", path=str(source), options=options, measurement_profile=profile))
    assert accepted["ok"], accepted
    metadata = [field for obj in accepted["project"]["engine"]["objects"] for field in obj.get("importMetadata", [])]
    assert any(field["name"] == "arbitrary_operator_key" and field["value"] == "sample" for field in metadata)
    assert any(field["name"] == "temperature_K" and field["value"] == 280 and field["resolution"] == "Instrument header reviewed" for field in metadata)


def test_confirmed_profile_temperature_reaches_domain_once(tmp_path):
    source = tmp_path / "sample_295K.dat"
    source.write_text("100 1e-9 1e6\n1000 2e-9 1e6\n")
    rule = dict(id="user.temperature", field="temperature_K", token=1, suffix="K", numeric=True, units="K", confirm=True)
    profile = dict(schema_version=2, index_base=0, name="Confirmed T", variables=[rule])
    result = execute(project(), dict(operation="import", path=str(source), measurement_profile=profile))
    assert result["ok"], result
    assert result["project"]["sweeps"][-1]["temperature_K"] == 295


def test_profile_temperature_unit_mismatch_never_relabels_celsius_as_kelvin(tmp_path):
    source = tmp_path / "sample_295C.dat"
    source.write_text("100 1e-9 1e6\n1000 2e-9 1e6\n")
    profile = dict(schema_version=2, index_base=0, name="Wrong unit", variables=[
        dict(id="user.temperature", field="temperature_K", token=1, suffix="C", numeric=True, units="C", confirm=True)])
    before = project()
    result = execute(before, dict(operation="import", path=str(source), measurement_profile=profile))
    assert not result["ok"] and result["project"] == before


@pytest.mark.parametrize("header, options", [("# T = 280 K", {}), ("", {"temperature_K": 280})])
def test_automatic_profile_confirmation_cannot_hide_header_filename_conflict(tmp_path, header, options):
    source = tmp_path / "sample_295K.dat"
    source.write_text(header + "\n100 1e-9 1e6\n1000 2e-9 1e6\n")
    profile = dict(schema_version=2, index_base=0, name="Matching candidates only", variables=[
        dict(id="user.temperature", field="temperature_K", token=1, suffix="K", numeric=True, units="K", confirm=True)])
    before = project()
    result = execute(before, dict(operation="import", path=str(source), options=options, measurement_profile=profile))
    assert not result["ok"] and result["project"] == before


@pytest.mark.parametrize("field, value", [
    ("source_columns", None), ("source_columns", [["bad"]]),
    ("source_columns", [[True]]), ("source_columns", [[float("inf")]]),
    ("source_column_rows", None), ("source_column_rows", [-1]),
    ("source_column_rows", [1.5]), ("source_column_rows", [True]),
])
def test_invalid_parser_source_buffers_never_publish_project(tmp_path, monkeypatch, field, value):
    import caplab

    source = tmp_path / "source.dat"
    source.write_text("100 1e-9 1e6\n1000 2e-9 1e6\n")
    before = project()
    parse = caplab.preview_data

    def malformed_output(*args, **kwargs):
        output = parse(*args, **kwargs)
        measurements = ([m for sample in output["samples"] for m in sample["measurements"]]
                        if "samples" in output else [output])
        for measurement in measurements:
            measurement[field] = value
        return output

    monkeypatch.setattr(caplab, "preview_data", malformed_output)
    result = execute(before, dict(operation="import", path=str(source)))
    assert not result["ok"] and result["project"] == before
    assert result["error"]
