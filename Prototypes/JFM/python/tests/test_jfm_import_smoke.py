from __future__ import annotations

from pathlib import Path
import sys
from types import SimpleNamespace

import numpy as np
import pytest

ROOT = Path(__file__).resolve().parents[1]
REPO = ROOT.parents[2]
sys.path.insert(0, str(ROOT))

from jfm_import.dat_parser import parse_dat
from jfm_import.scaps_iv_parser import parse_scaps_iv
from jfm_import.common import build_curve_name


@pytest.fixture
def synthetic_file(tmp_path):
    path = tmp_path / "T-300K/I0-1e-10__A-1p5/clean.dat"
    path.parent.mkdir(parents=True)
    path.write_text("voltage_V\tcurrent_A\n0\t0\n0.1\t1.218e-9\n0.2\t1.728e-8\n", encoding="utf-8")
    return path


@pytest.fixture
def dat_file(real_data_file):
    return real_data_file("C002/IVT C002_Z015_6/IV_C002_Z015_6_300,0K.dat")


def test_dat_parser_returns_unified_shape(dat_file) -> None:
    result = parse_dat(dat_file)

    assert result["ok"] is True
    assert result["parser"] == "dat"
    assert result["curves"]
    assert isinstance(result["curves"][0]["data"], np.ndarray)
    assert result["temperature_K"] == 300.0
    assert result["curves"][0]["sweep"]["direction"] in {
        "increasing",
        "decreasing",
        "non_monotonic",
        "loop",
    }


def test_scaps_parser_returns_curves() -> None:
    result = parse_scaps_iv(REPO / "Prototypes/JFM/example-data/scaps-batch-file.iv")

    assert result["ok"] is True
    assert result["parser"] == "scaps_iv"
    assert result["curves"]
    assert isinstance(result["curves"][0]["data"], np.ndarray)


def test_cpp_adapter_returns_bound_shape(monkeypatch, dat_file) -> None:
    class JFMColumn:
        pass

    class JFMSweepInfo:
        pass

    class JFMQualityControl:
        pass

    class JFMCharacteristic:
        pass

    monkeypatch.setitem(
        sys.modules,
        "sst_jfm",
        SimpleNamespace(
            JFMColumn=JFMColumn,
            JFMSweepInfo=JFMSweepInfo,
            JFMQualityControl=JFMQualityControl,
            JFMCharacteristic=JFMCharacteristic,
            JFMCharacteristicInfo=SimpleNamespace,
            JFMCharacteristicData=SimpleNamespace,
        ),
    )

    from jfm_import.cpp_adapter import import_file

    result = import_file(dat_file)
    characteristic = result["characteristics"][0]

    assert result["parser"] == "dat"
    assert characteristic.info.source_path.endswith("IV_C002_Z015_6_300,0K.dat")
    assert characteristic.info.source_record_key == "0"
    assert characteristic.info.columns[0].role == "voltage"
    assert characteristic.info.temperature_K == 300.0
    assert characteristic.data.voltage
    assert len(characteristic.data.current) == len(characteristic.data.voltage)


def test_cpp_adapter_applies_parse_options(monkeypatch, dat_file) -> None:
    class JFMColumn:
        pass

    class JFMSweepInfo:
        pass

    class JFMQualityControl:
        pass

    class JFMCharacteristic:
        pass

    monkeypatch.setitem(
        sys.modules,
        "sst_jfm",
        SimpleNamespace(
            JFMColumn=JFMColumn,
            JFMSweepInfo=JFMSweepInfo,
            JFMQualityControl=JFMQualityControl,
            JFMCharacteristic=JFMCharacteristic,
            JFMCharacteristicInfo=SimpleNamespace,
            JFMCharacteristicData=SimpleNamespace,
        ),
    )

    from jfm_import.cpp_adapter import import_file

    result = import_file(
        dat_file,
        {
            "parser": "dat",
            "name_pattern": "curve_{stem}",
            "short_name_pattern": "{sample}_{T}",
            "variable_delimiter": "_",
            "custom_variables": [
                {
                    "name": "sample",
                    "source": "stem",
                    "token_index": 1,
                    "substring_start": 0,
                    "substring_length": -1,
                }
            ],
            "decimal_separator": "auto",
        },
    )

    assert result["characteristics"][0].info.name.startswith("curve_IV_C002")
    assert result["characteristics"][0].info.metadata["short_name"] == "C002_300.0"


def test_import_variables_include_paths_and_allow_overrides(monkeypatch, dat_file) -> None:
    class JFMColumn:
        pass

    class JFMSweepInfo:
        pass

    class JFMQualityControl:
        pass

    class JFMCharacteristic:
        pass

    monkeypatch.setitem(
        sys.modules,
        "sst_jfm",
        SimpleNamespace(
            JFMColumn=JFMColumn,
            JFMSweepInfo=JFMSweepInfo,
            JFMQualityControl=JFMQualityControl,
            JFMCharacteristic=JFMCharacteristic,
            JFMCharacteristicInfo=SimpleNamespace,
            JFMCharacteristicData=SimpleNamespace,
        ),
    )

    from jfm_import.cpp_adapter import import_file

    result = import_file(
        dat_file,
        {
            "parser": "dat",
            "short_name_pattern": "{T}_{parent_folder_1}_{file_name}",
            "variable_delimiter": "_",
            "custom_variables": [
                {
                    "name": "T",
                    "source": "parent_folder_1",
                    "token_index": -1,
                    "substring_start": 0,
                    "substring_length": -1,
                }
            ],
        },
    )

    metadata = result["characteristics"][0].info.metadata
    assert metadata["T"] == "C002"
    assert metadata["file_name"].endswith(".dat")
    assert metadata["parent_folder_1"] == "C002"
    assert Path(metadata["parent_path_1"]) == dat_file.parent.parent
    assert metadata["short_name"].startswith("C002_C002_IV_C002")


def test_synthetic_single_diode_import_gets_temperature_from_path(synthetic_file) -> None:
    result = parse_dat(synthetic_file)

    metadata = result["curves"][0]["metadata"]
    assert result["temperature_K"] == 300.0
    assert metadata["temperature_source"] == "path"
    assert metadata["parent_folder_1"] == "T-300K"


def test_custom_variable_override_tolerates_partial_numeric_fields(synthetic_file) -> None:
    result = parse_dat(
        synthetic_file,
        {
            "short_name_pattern": "{T}_{stem}",
            "custom_variables": [
                {
                    "name": "T",
                    "source": "parent_folder_1",
                    "token_index": "",
                    "substring_start": "",
                    "substring_length": "",
                }
            ],
        },
    )

    metadata = result["curves"][0]["metadata"]
    assert metadata["T"] == "T-300K"
    assert metadata["short_name"] == "T-300K_clean"
    assert metadata["temperature_K"] == 300.0
    assert metadata["temperature_source"] == "path"


def test_incomplete_name_pattern_keeps_preview_metadata_alive() -> None:
    assert build_curve_name({"stem": "sample"}, "{stem") == "sample"


def test_cpp_adapter_custom_script(monkeypatch, tmp_path: Path) -> None:
    class JFMColumn:
        pass

    class JFMSweepInfo:
        pass

    class JFMQualityControl:
        pass

    class JFMCharacteristic:
        pass

    monkeypatch.setitem(
        sys.modules,
        "sst_jfm",
        SimpleNamespace(
            JFMColumn=JFMColumn,
            JFMSweepInfo=JFMSweepInfo,
            JFMQualityControl=JFMQualityControl,
            JFMCharacteristic=JFMCharacteristic,
            JFMCharacteristicInfo=SimpleNamespace,
            JFMCharacteristicData=SimpleNamespace,
        ),
    )
    script = tmp_path / "custom_parser.py"
    script.write_text(
        "import numpy as np\n"
        "def parse(path, options):\n"
        "    return {'parser': 'custom', 'warnings': [], 'curves': [{\n"
        "        'name': 'custom_curve', 'measurement': 'IV',\n"
        "        'columns': [{'name': 'V', 'unit': 'V', 'role': 'voltage'}, {'name': 'I', 'unit': 'A', 'role': 'current'}],\n"
        "        'data': np.asarray([[0.0, 1.0], [1.0, 2.0]]),\n"
        "        'sweep': {'direction': 'increasing', 'v_start': 0.0, 'v_stop': 1.0, 'n_points': 2},\n"
        "        'metadata': {'temperature_source': 'missing'}, 'warnings': []\n"
        "    }]}\n",
        encoding="utf-8",
    )

    from jfm_import.cpp_adapter import import_file

    result = import_file("dummy.dat", {"parser": "custom", "custom_script_path": str(script)})

    assert result["parser"] == "custom"
    assert result["characteristics"][0].info.name == "custom_curve"


def test_preview_bounds_file_read_before_parsing(tmp_path, monkeypatch):
    source = tmp_path / "sample_T300.dat"
    source.write_text("0 1\n" * 100000 + "broken tail\n")
    read_text = Path.read_text

    def reject_full_read(path, *args, **kwargs):
        assert path != source, "A bounded preview must not read the entire source"
        return read_text(path, *args, **kwargs)

    monkeypatch.setattr(Path, "read_text", reject_full_read)
    result = parse_dat(source, {"preview_bytes": 1024})
    assert 0 < len(result["curves"][0]["data"]) <= 256


def test_shared_hzb_profile_through_core_import_job(real_data_file):
    native = pytest.importorskip("sst_jfm")
    path = real_data_file("dat/ivd_HZB25_T181_L0.dat")
    result = native.import_series(path=str(path), profile=native.hzb_import_profile())
    assert result["ok"], result
    assert len(result["series"]) == 1 and result["series"][0]["temperature_K"] == 181
    assert {field["name"] for field in result["series"][0]["metadata"]} == {"sample_id", "temperature", "light_token"}


def test_shared_metadata_decision_through_core_import_job(tmp_path):
    native = pytest.importorskip("sst_jfm")
    path = tmp_path / "sample_T280.dat"
    path.write_text("# T = 290 K\n0 1\n1 2\n")
    profile = dict(schema_version=2, index_base=0, name="Reviewed", variables=[], resolutions=[
        dict(path=str(path), field="temperature_K", rule="jfm.header_temperature/header", reason="Header reviewed")])
    result = native.import_series(path=str(path), profile=profile)
    assert result["ok"], result
    assert result["series"][0]["temperature_K"] == 290
    assert result["series"][0]["metadata"][0]["resolution"] == "Header reviewed"


def test_unsupported_shared_mapping_is_not_silently_ignored(tmp_path):
    native = pytest.importorskip("sst_jfm")
    path = tmp_path / "sample_T300.dat"
    path.write_text("0 1\n1 2\n")
    result = native.import_series(path=str(path), profile=dict(name="Unsupported mapping", mapping=[dict(source="C1", name="X")]))
    assert not result["ok"] and "Unsupported measurement profile" in result["error"]


def test_shared_profile_with_scripted_parser_rejects_unsupported_column_mapping(tmp_path):
    native = pytest.importorskip("sst_jfm")
    path = tmp_path / "sample.iv"
    path.write_text("source placeholder")
    result = native.import_series(path=str(path), profile=native.hzb_import_profile())
    assert not result["ok"] and "Unsupported measurement profile" in result["error"]


def test_shared_rules_with_scaps_and_scripted_dat(tmp_path):
    native = pytest.importorskip("sst_jfm")
    profile = dict(schema_version=2, index_base=0, name="Shared parser metadata", variables=[
        dict(id="user.tag", field="arbitrary_user_key", delimiter="", numeric=False, confirm=True)])
    for source, parser in [(REPO / "Prototypes/JFM/example-data/scaps-batch-file.iv", "scaps_iv"),
                           (tmp_path / "sample_T300.dat", "dat_python")]:
        if parser == "dat_python":
            source.write_text("0 1\n1 2\n")
        result = native.import_series(path=str(source), parser=parser, profile=profile)
        assert result["ok"], result
        assert result["series"]
        for series in result["series"]:
            tag = next(f for f in series["metadata"] if f["name"] == "arbitrary_user_key")
            assert tag["value"] == source.stem


def test_shared_temperature_unit_mismatch_is_rejected(tmp_path):
    native = pytest.importorskip("sst_jfm")
    path = tmp_path / "sample_280.dat"
    path.write_text("0 1\n1 2\n")
    profile = dict(schema_version=2, index_base=0, name="Wrong temperature unit", variables=[
        dict(id="user.temperature", field="temperature_K", token=1, numeric=True, units="C", confirm=True)])
    result = native.import_series(path=str(path), profile=profile)
    assert not result["ok"] and "requires K" in result["error"]


def test_confirmed_header_profile_still_requires_filename_conflict_review(tmp_path):
    native = pytest.importorskip("sst_jfm")
    path = tmp_path / "sample_T295.dat"
    path.write_text("# T = 280 K\n0 1\n1 2\n")
    profile = dict(schema_version=2, index_base=0, name="Header profile", variables=[
        dict(id="user.header", field="temperature_K", source=2, key="# T", delimiter="", suffix=" K", numeric=True, units="K", confirm=True)])
    result = native.import_series(path=str(path), profile=profile)
    assert not result["ok"] and "Metadata conflict" in result["error"]
