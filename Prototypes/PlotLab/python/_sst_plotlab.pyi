"""Typed scientific status edge of the embedded PlotLab module."""
from typing import Any, Literal, TypedDict
from enum import Enum
import numpy as np
import numpy.typing as npt
from sst_plotlab.worksheet import Object

class AnalysisStatus:
    @property
    def job_id(self) -> int: ...
    @property
    def progress_fraction(self) -> float: ...
    @property
    def stage(self) -> str: ...
    @property
    def exact(self) -> bool: ...
    @property
    def error(self) -> str: ...
    @property
    def message(self) -> str: ...
    @property
    def previous_preview(self) -> bool: ...
    @property
    def items(self) -> list[dict[str, Any]]: ...
    @property
    def worksheet_ids(self) -> list[int]: ...

class AnalysisStatusSuccess(TypedDict):
    ok: Literal[True]
    result: AnalysisStatus

class AnalysisFailure(TypedDict):
    ok: Literal[False]
    error: dict[str, str]

AnalysisStatusResponse = AnalysisStatusSuccess | AnalysisFailure

class BatchPlotLegacyOptions(TypedDict, total=False):
    group_tag: str
    order_tag: str
    export_files: bool
    name_pattern: str
    output_directory: str
    width_mm: float
    height_mm: float
    preflight_only: bool

class BatchPreviewSeries:
    plot_id: int
    label: str
    x: npt.NDArray[np.float64]
    y: npt.NDArray[np.float64]
    z: npt.NDArray[np.float64]

class BatchPreview:
    graph_id: int
    width_mm: float
    height_mm: float
    x_unit: str
    y_unit: str
    series: list[BatchPreviewSeries]
    layers: list[BatchPreview]

class BatchPlotOptions:
    def __init__(self) -> None: ...
    group_tag: str
    order_tag: str
    name_pattern: str
    output_directory: str
    export_files: bool
    format: str
    size_mm: tuple[float, float] | None

class BatchPlotInput:
    def __init__(self) -> None: ...
    worksheet_id: int
    destination: str
    bindings: dict[str, int]

class TemplateIssueCode(Enum):
    Missing = 0
    Ambiguous = 1
    InvalidBinding = 2
    Collision = 3
    InvalidDestination = 4

class BatchItemStage(Enum):
    Pending = 0
    Creating = 1
    Exporting = 2
    Completed = 3
    Failed = 4
    Cancelled = 5

class TemplateIssue:
    code: TemplateIssueCode
    key: str
    message: str
    required: bool

class TemplateMapping:
    columns: dict[str, int]
    issues: list[TemplateIssue]
    valid: bool

class BatchPlotMember:
    worksheet_id: int
    mapping: TemplateMapping

class BatchPlotItem:
    worksheet_id: int
    graph_name: str
    group_value: str
    destination: str
    mapping: TemplateMapping
    members: list[BatchPlotMember]

class BatchPlotPlan:
    items: list[BatchPlotItem]
    source_project_id: int
    source_revision: int
    format: str
    valid: bool

class BatchPlotStatus:
    graph_ids: list[int]
    errors: list[str]
    running: bool
    cancelled: bool
    items: list[BatchItemStatus]

class BatchItemStatus:
    worksheet_id: int
    graph_id: int
    name: str
    message: str
    stage: BatchItemStage

class ColumnMapping:
    def __init__(self) -> None: ...
    y: int
    x: int | None
    y_error: int | None
    x_error: int | None
    label: int | None
    z: int | None

class ColumnClipboard:
    size: int

class ColumnPasteFields:
    def __init__(self) -> None: ...
    formula: bool
    comments: bool
    units: bool
    long_name: bool
    set_as: bool
    display_format: bool
    values: bool

class WorksheetSession:
    def copy_columns(self, columns: list[int]) -> ColumnClipboard: ...
    def paste_special(self, clipboard: ColumnClipboard, columns: list[int], fields: ColumnPasteFields, keep_source_links: bool = False) -> None: ...
    selected_columns: list[int]
    def select_columns(self, columns: list[int], add: bool = False) -> None: ...
    def set_column_roles(self, columns: list[int], role: ColumnRole) -> None: ...
    def fit_column_widths(self, columns: list[int]) -> None: ...
    def plot_columns(self, worksheet_id: int, column_ids: list[int], kind: int = 2, graph_id: int = 0, x_column_id: int = 0, y_error_column_id: int = 0, mappings: list[ColumnMapping] = ...) -> dict[str, object]: ...
    def drop_columns(self, request: ColumnDrop) -> int: ...
    def add_columns(self, layer_id: int, worksheet_id: int, column_ids: list[int], mappings: list[ColumnMapping] = ...) -> None: ...
    def graph_ranges(self, layer_id: int) -> dict: ...
    def set_graph_range(self, layer_id: int, request: dict) -> dict: ...
    def remove_graph_range(self, layer_id: int, range_id: int) -> dict: ...
    def quick_fit_range(self, layer_id: int, range_id: int, save: bool = False, wait: bool = True) -> dict: ...
    @property
    def python_history(self) -> list[str]: ...
    @property
    def plot_operations(self) -> list[dict[str, str]]: ...
    def plot_info(self, object_id: int) -> dict[str, object]: ...
    def plot_format(self, object_id: int) -> dict[str, object]: ...
    def plot_edit(self, layer_id: int, request: dict[str, object]) -> dict[str, object]: ...
    def export_graph(self, graph_id: int, destination: str, settings: dict[str, object], overwrite: bool = False) -> dict[str, object]: ...
    def object_command(self, action: Literal["visibility", "move", "kind", "group", "remove", "rename", "add_layer"], objects: list[Object], layer: Object | None = None, before: Object | None = None, visible: bool = True, kind: str = "", group: str | None = None, name: str = "") -> dict[str, Any]: ...
    def template_batch_preview(self, template_file: str, worksheet_id: int, bindings: dict[str, int] = ..., options: dict[str, float] = ...) -> dict[str, Any]: ...
    def template_batch_plan(self, template_file: str, inputs: list[BatchPlotInput], options: BatchPlotOptions) -> BatchPlotPlan: ...
    def template_batch_run(self, plan: BatchPlotPlan, wait: bool = True) -> BatchPlotStatus: ...
    def template_batch_poll(self) -> BatchPlotStatus: ...
    def template_batch_plan_preview(self, plan: BatchPlotPlan, item: int = 0) -> BatchPreview: ...
    def apply_graph_style(self, source_graph_id: int, graph_ids: list[int]) -> None: ...
    def template_batch(self, template_file: str, inputs: list[dict[str, Any]], format: str = "png", wait: bool = True, options: BatchPlotLegacyOptions = ...) -> dict[str, Any]: ...
    def group_command(self, layer_id: int, request: dict[str, Any]) -> dict[str, Any]: ...
    def analysis_status(self, job_id: int, include_arrays: bool = False) -> AnalysisStatusResponse: ...
    def analysis_wait(self, job_id: int, include_arrays: bool = True) -> AnalysisStatusResponse: ...
    def analysis_cancel(self, job_id: int) -> AnalysisStatusResponse: ...
    def analysis_accept(self, job_id: int, folder_id: int = 0) -> AnalysisStatusResponse: ...
    def __getattr__(self, name: str) -> Any: ...

def __getattr__(name: str) -> Any: ...

class ColumnRole(Enum):
    None_ = 0
    X = 1
    Y = 2
    Z = 3
    YError = 4
    Label = 5
    XError = 6
    Disregard = 7

class ColumnDropTarget:
    ExistingLayer: ColumnDropTarget
    NewLayer: ColumnDropTarget
    NewGraph: ColumnDropTarget
class ColumnDrop:
    project_id: int
    column_ids: list[int]
    target: ColumnDropTarget
    graph_id: int
    layer_id: int
    mappings: list[ColumnMapping]
    def __init__(self) -> None: ...
