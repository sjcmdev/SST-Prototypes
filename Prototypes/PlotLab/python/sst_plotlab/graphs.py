"""Editable graph objects over PlotLab's native document commands.

Collections use zero-based indices or unambiguous GUI names. No numeric data is
copied when inspecting graph settings; curves keep references to project columns.
"""
from __future__ import annotations

from collections.abc import Callable, Iterator, Sequence
from os import PathLike
from pathlib import Path
from typing import Generic, TypeVar, overload
import math

from .worksheet import Collection, Column, Object, Project, PlotLabError

Color = str | Sequence[float]
RGBA = tuple[float, float, float, float]
Range = tuple[float, float] | None
KINDS = ("line", "scatter", "line_symbol", "error_bars", "surface", "scatter_3d", "line_3d", "heatmap",
         "column", "horizontal_bar", "stacked_column", "100_percent_column", "stacked_bar", "100_percent_bar",
         "histogram", "box", "filled_area", "waterfall", "error_band", "horizontal_step", "vertical_step", "spline_connected")
LINES = ("solid", "dashed", "dotted", "dash_dot")
SYMBOLS = ("none", "circle", "square", "diamond", "cross", "plus", "asterisk", "up", "down", "left", "right")
CONNECTS = ("straight", "step_horizontal", "step_vertical", "step_horizontal_center", "step_vertical_center")
SCALES = ("linear", "log10", "ln", "log2", "reciprocal", "offset_reciprocal", "probability", "logit", "formula")
POSITIONS = ("top_right", "top_left", "bottom_right", "bottom_left", "outside_right", "outside_top", "outside_bottom")

T = TypeVar("T")


def checked(function: Callable[..., T], *args: object, **kwargs: object) -> T:
    """Normalize native validation and lookup errors at the public Python edge."""
    try:
        result = function(*args, **kwargs)
    except PlotLabError:
        raise
    except (ValueError, TypeError, RuntimeError, IndexError, KeyError) as error:
        raise PlotLabError(str(error)) from error
    if isinstance(result, dict) and result.get("ok") is False:
        error = result["error"]
        raise PlotLabError(error["message"], error.get("code", error.get("type", "plot.object.invalid")))
    return result


def choice(value: str, values: tuple[str, ...]) -> int:
    try:
        return values.index(value)
    except ValueError as error:
        raise PlotLabError(f"Expected one of {', '.join(values)}; got {value!r}", "plot.value") from error


def kind_index(kind: str) -> int:
    # Keep the original plot() spellings as aliases.
    aliases = {"line+symbol": "line_symbol", "line+scatter": "line_symbol", "bar": "horizontal_bar",
               "percent-column": "100_percent_column", "percent-bar": "100_percent_bar", "area": "filled_area", "spline": "spline_connected",
               "error": "error_bars", "scatter3d": "scatter_3d", "line3d": "line_3d"}
    return choice(aliases.get(kind, kind.replace("-", "_")), KINDS)


def rgba(value: Color) -> RGBA:
    """Accept named colours, #RGB/#RGBA/#RRGGBB/#RRGGBBAA, or RGBA [0,1]."""
    if isinstance(value, str):
        # Reuse the installed export backend's colour vocabulary at this Python edge.
        from matplotlib.colors import to_rgba
        return checked(to_rgba, value)
    try:
        channels = tuple(float(c) for c in value)
    except (TypeError, ValueError) as error:
        raise PlotLabError("Expected a colour name, hex string or four RGBA channels", "plot.color") from error
    if len(channels) != 4 or any(not math.isfinite(c) or c < 0 or c > 1 for c in channels):
        raise PlotLabError("Expected four finite RGBA channels in [0,1]", "plot.color")
    return channels


class GraphObject(Object):
    id: int

    def __init__(self, project: Project, id: int):
        super().__init__(project, id)

    @property
    def _info(self) -> dict:
        return checked(self._project._native.info, self.id)

    @property
    def _settings(self) -> dict:
        return checked(self._project._native.plot_info, self.id)

    @property
    def name(self) -> str:
        return self._info["name"]

    @name.setter
    def name(self, value: str) -> None:
        checked(self._project._native.rename, self.id, value)

    def remove(self) -> None:
        """Remove this object and its owned children through the document command."""
        checked(self._project._native.delete, self.id)

    def get_format(self) -> dict[str, object]:
        """Return the GUI Copy Format schema (no worksheet arrays)."""
        return checked(self._project._native.plot_format, self.id)

    def apply_format(self, format: dict[str, object], *, scope: str = "all") -> None:
        layer = self if isinstance(self, Layer) else self.layers[0] if isinstance(self, Graph) else Layer(self._project, self._info["parent"])
        layer.edit(action="format", format=format, targets=[self.id], scope=choice(scope, ("all", "series", "axes", "legend", "text")))


G = TypeVar("G", bound=GraphObject)


class GraphCollection(Collection, Generic[G]):
    def __len__(self) -> int:
        return checked(super().__len__)

    @overload
    def __getitem__(self, key: int | str) -> G: ...
    @overload
    def __getitem__(self, key: slice) -> list[G]: ...
    def __getitem__(self, key: int | str | slice) -> G | list[G]:
        return checked(super().__getitem__, key)

    def __iter__(self) -> Iterator[G]:
        return (self._project._wrap(id) for id in checked(self._ids))

    def __delitem__(self, key: int | str) -> None:
        self[key].remove()


class Graphs(GraphCollection["Graph"]):
    def __init__(self, project: Project):
        super().__init__(project, 4)


class Layers(GraphCollection["Layer"]):
    def __init__(self, graph: Graph):
        super().__init__(graph._project, 5, graph.id)
        self._graph = graph

    def new(self, name: str = "Layer", axes: str = "right_y") -> Layer:
        """Add a layer over the active one, like Graph > New Layer (Axes).

        axes: right_y (linked X), top_x (linked Y), top_x_right_y, offset_left_y (linked X),
        offset_right_y (linked X) or bottom_x_right_y; one undo step.
        """
        result = self._project.edit_plot(action="add_layer", objects=[self._graph], name=name,
                                         kind="" if axes == "right_y" else axes)
        return Layer(self._project, result["object_id"])


class Curves(GraphCollection["Curve"]):
    def __init__(self, layer: Layer):
        super().__init__(layer._project, 6, layer.id)
        self._layer = layer

    def add(self, x: Column | None, y: Column, *, name: str | None = None, kind: str = "line_symbol", y_error: Column | None = None,
            x_error: Column | None = None, label: Column | None = None) -> Curve:
        """Add editable project columns to this layer, as one Undo step."""
        if not isinstance(y, Column) or any(not isinstance(c, Column) or c._project._native is not self._project._native for c in (x, y, y_error, x_error, label) if c is not None):
            raise PlotLabError("Use columns from this project", "plot.object.project")
        index = kind_index(kind)
        native = self._project._native
        checked(native.begin, "Add curve")
        try:
            before = set(native.ids(6, 0))
            from _sst_plotlab import ColumnMapping
            mapping = ColumnMapping()
            mapping.y = y.id
            mapping.x = x.id if x is not None else 0
            mapping.y_error = y_error.id if y_error is not None else 0
            mapping.x_error = x_error.id if x_error is not None else 0
            mapping.label = label.id if label is not None else 0
            checked(native.plot_columns, y._info["parent"], [y.id], index, self._layer._info["parent"], 0, 0, [mapping])
            id, = set(native.ids(6, 0)) - before
            curve = Curve(self._project, id)
            if curve._info["parent"] != self._layer.id:
                curve.move(self._layer)
            if name is not None:
                curve.name = name
            native.end(True)
            return curve
        except BaseException:
            native.end(False)
            raise


class Graph(GraphObject):
    @property
    def layers(self) -> Layers:
        return Layers(self)

    @property
    def width_mm(self) -> float:
        return self._settings["width_mm"]

    @width_mm.setter
    def width_mm(self, value: float) -> None:
        self.layers[0].edit(action="page", page={"width_mm": value})

    @property
    def height_mm(self) -> float:
        return self._settings["height_mm"]

    @height_mm.setter
    def height_mm(self, value: float) -> None:
        self.layers[0].edit(action="page", page={"height_mm": value})

    def arrange_layers(self, columns: int = 1, *, shared_x: bool = False, shared_y: bool = False) -> None:
        checked(self._project._native.arrange_layers, self.id, columns, shared_x, shared_y)

    def export(self, path: str | PathLike[str], *, format: str | None = None, as_shown: bool = True,
               width_mm: float | None = None, height_mm: float | None = None, dpi: float = 300,
               quality: int = 95, pixels: bool = False, transparent: bool = False,
               background: Color = "white", overwrite: bool = False) -> None:
        """Use Export window settings; existing files require overwrite=True.

        Files are external effects and are not reverted by document Undo.
        """
        destination = Path(path)
        if destination.exists() and not overwrite:
            raise PlotLabError(f"File exists: {destination}", "plot.export.exists")
        if (width_mm is None) != (height_mm is None):
            raise PlotLabError("Provide both width_mm and height_mm", "plot.export.size")
        if width_mm is not None and as_shown:
            raise PlotLabError("Use as_shown=False with custom dimensions", "plot.export.size")
        options = dict(format=format or destination.suffix.lstrip(".").lower(), as_shown=as_shown,
                       width_mm=self.width_mm if width_mm is None else width_mm,
                       height_mm=self.height_mm if height_mm is None else height_mm,
                       dpi=dpi, quality=quality, pixels=pixels, transparent=transparent, background=rgba(background)[:3])
        checked(self._project._native.export_graph, self.id, str(destination), options, overwrite)


class Layer(GraphObject):
    def toggle_axis(self, side: str) -> None:
        """Show or hide the top or right axis of this layer (one undo step)."""
        self._project.edit_plot(action="toggle_axis", objects=[self], kind=side)

    def add_columns(self, worksheet_id: int, column_ids: list[int], mappings=()) -> None:
        """Resolve designated column groups and add them atomically through Core Undo."""
        self._project._native.add_columns(self.id, worksheet_id, column_ids, mappings)

    def set_range(self, *, range_id: int = 0, **settings: object) -> GraphRange:
        """Store final settings; range uses source X units, rows are zero-based.

        Quick Fit operation: linear, polynomial (degree=2..5), exponential,
        boltzmann, or user (the existing NamedModel / NLFit operation).
        parameters uses the analysis parameter schema, including fixed starts.
        axis_scale captures current axes; log_x/log_y can capture them explicitly.
        find_x_at_y_y_units and find_y_at_x_x_units use physical coordinates.
        New ranges save one combined report with one row per selected curve.
        """
        result = checked(self._project._native.set_graph_range, self.id, dict(range_id=range_id, **settings))
        return GraphRange(self, result['result']['range_id'])

    @property
    def ranges(self) -> list[GraphRange]:
        values = checked(self._project._native.graph_ranges, self.id)['result']
        return [GraphRange(self, value['range_id']) for value in values]

    @property
    def curves(self) -> Curves:
        return Curves(self)

    @property
    def x(self) -> Axis:
        return Axis(self, "bottom")

    @property
    def y(self) -> Axis:
        return Axis(self, "left")

    @property
    def top(self) -> Axis:
        return Axis(self, "top")

    @property
    def right(self) -> Axis:
        return Axis(self, "right")

    @property
    def legend(self) -> Legend:
        return Legend(self)

    def edit(self, *, action: str, **settings: object) -> None:
        """Advanced settings use the existing edit_plot schema at the Python edge."""
        checked(self._project._native.plot_edit, self.id, dict(action=action, **settings))

    def rescale(self) -> None:
        self.edit(action="rescale")


class Curve(GraphObject):
    def _edit(self, action: str, **settings: object) -> None:
        Layer(self._project, self._info["parent"]).edit(action=action, series_ids=[self.id], **settings)

    @GraphObject.name.setter
    def name(self, value: str) -> None:
        self._project.edit_plot(action="rename", objects=[self], name=value)

    @property
    def color(self) -> RGBA:
        return tuple(self._settings["color"])

    @color.setter
    def color(self, value: Color) -> None:
        self._edit("style", style={"color": rgba(value)})

    @property
    def line(self) -> str:
        return LINES[self._settings["line_style"]]

    @line.setter
    def line(self, value: str) -> None:
        self._edit("style", style={"line_style": choice(value, LINES)})

    @property
    def symbol(self) -> str:
        return SYMBOLS[self._settings["marker"]]

    @symbol.setter
    def symbol(self, value: str) -> None:
        self._edit("style", style={"marker": choice(value, SYMBOLS)})

    @property
    def connect(self) -> str:
        """How successive points are joined (Plot Details > Line > Connect); symbols stay."""
        return CONNECTS[self._settings["connect"]]

    @connect.setter
    def connect(self, value: str) -> None:
        self._edit("style", style={"connect": choice(value, CONNECTS)})

    @property
    def visible(self) -> bool:
        return self._settings["visible"]

    @visible.setter
    def visible(self, value: bool) -> None:
        self._project.edit_plot(action="visibility", objects=[self], visible=value)

    @property
    def kind(self) -> str:
        return KINDS[self._settings["kind"]]

    @kind.setter
    def kind(self, value: str) -> None:
        self._edit("kind", kind=kind_index(value))

    def move(self, layer: Layer, *, before: Curve | None = None) -> None:
        self._project.edit_plot(action="move", objects=[self], layer=layer, before=before)

    def remove(self) -> None:
        self._project.edit_plot(action="remove", objects=[self])


class Axis:
    def __init__(self, layer: Layer, side: str):
        self._layer, self._side = layer, side

    @property
    def id(self) -> tuple[int, str]:
        return self._layer.id, self._side

    @property
    def _settings(self) -> dict:
        return self._layer._settings["axes"][self._side]

    def _edit(self, **axis: object) -> None:
        self._layer.edit(action="axis", side=self._side, axis=axis)

    @property
    def title(self) -> str:
        settings = self._settings
        return settings["title"]["text"] or settings["label"]

    @title.setter
    def title(self, value: str) -> None:
        self._edit(title={"text": value}, label=value)

    @property
    def unit(self) -> str:
        return self._settings["unit"]

    @unit.setter
    def unit(self, value: str) -> None:
        self._edit(unit=value)

    @property
    def scale(self) -> str:
        return SCALES[self._settings["scale"]]

    @scale.setter
    def scale(self, value: str) -> None:
        self._edit(scale=choice(value, SCALES))

    @property
    def range(self) -> Range:
        value = self._settings["range"]
        return tuple(value) if value is not None else None

    @range.setter
    def range(self, value: Range) -> None:
        self._edit(range=value)

    @property
    def ticks(self) -> tuple[float, ...] | None:
        value = self._settings["ticks"]
        return tuple(value["positions"]) if value["mode"] == 3 else None

    @ticks.setter
    def ticks(self, values: Sequence[float] | None) -> None:
        self._edit(ticks={"mode": 0 if values is None else 3, "positions": [] if values is None else list(values)})


class Legend:
    def __init__(self, layer: Layer):
        self._layer = layer

    @property
    def id(self) -> int:
        return self._layer.id

    @property
    def _settings(self) -> dict:
        return self._layer._settings["legend"]

    def _edit(self, **legend: object) -> None:
        self._layer.edit(action="legend", legend=legend)

    @property
    def visible(self) -> bool:
        return self._settings["visible"]

    @visible.setter
    def visible(self, value: bool) -> None:
        self._edit(visible=value)

    @property
    def position(self) -> str:
        return POSITIONS[self._settings["position"]]

    @position.setter
    def position(self, value: str) -> None:
        self._edit(position=choice(value, POSITIONS), relative_position=None)

    @property
    def text(self) -> str:
        return self._settings["text"]

    @text.setter
    def text(self, value: str) -> None:
        self._edit(text=value)

    @property
    def reverse(self) -> bool:
        """Reversed legend entries; the curve plotting order stays."""
        return self._settings["reverse"]

    @reverse.setter
    def reverse(self, value: bool) -> None:
        self._edit(reverse=value)

    @property
    def horizontal(self) -> bool:
        """Every entry in one row; the column count is kept for switching back."""
        return self._settings["horizontal"]

    @horizontal.setter
    def horizontal(self, value: bool) -> None:
        self._edit(horizontal=value)


class GraphRange:
    """A persistent graph range shared by graph tools. No mouse events are recorded."""
    def __init__(self, layer: Layer, range_id: int):
        self.layer, self.id = layer, range_id

    @property
    def settings(self) -> dict:
        ranges = checked(self.layer._project._native.graph_ranges, self.layer.id)['result']
        for value in ranges:
            if value['range_id'] == self.id:
                return dict(value)
        raise PlotLabError('Unknown graph range ID', 'invalid_input')

    def update(self, **settings: object) -> GraphRange:
        return self.layer.set_range(range_id=self.id, **settings)

    def fit(self, *, save: bool = False, model: object = None) -> dict:
        """Run the same Core command/job as Quick Fit; save recomputes an independent report."""
        status = checked(self.layer._project._native.quick_fit_range, self.layer.id, self.id, save, True,
                         None if model is None else model.descriptor(),
                         None if model is None else model.evaluate)['result']
        if status.stage in ('failed', 'stale', 'cancelled'):
            raise PlotLabError(status.message, status.error)
        return dict(stage=status.stage, job_id=status.job_id, exact=status.exact,
                    items=list(status.items), worksheet_ids=list(status.worksheet_ids))

    def remove(self) -> None:
        checked(self.layer._project._native.remove_graph_range, self.layer.id, self.id)
