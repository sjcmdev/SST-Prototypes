"""Worksheet objects backed by stable native IDs and Core commands.

Arrays returned by NumPy are read-only snapshots. Assign through a column to
record edits and preserve undo. Row slices retain row IDs through sorting.
"""
from __future__ import annotations

import difflib
from contextvars import ContextVar
import keyword
import sys
import re
from typing import TYPE_CHECKING
if TYPE_CHECKING:
    from .graphs import Graph, Graphs
    from .analysis import SheetAnalysis
import numpy as np
from numpy.lib.mixins import NDArrayOperatorsMixin

current_project = ContextVar("plotlab_project", default=None)


class RunResult(dict):
    """JSON-serializable result with attribute access for interactive use."""
    __getattr__ = dict.__getitem__


def run_result(result):
    return RunResult(ok=result.ok, output=result.output, error=result.error,
                     line=result.line, row=result.row, error_code=result.error_code)


class PlotLabError(ValueError):
    """Rejected document operation, with a stable machine-readable code."""
    def __init__(self, message: str, code: str = "plot.object.invalid"):
        self.code = message.partition(":")[0] if message.startswith("plot.") else code
        super().__init__(message)


PlotEditError = PlotLabError  # Existing scripts keep their exception name.


class LookupError(KeyError):
    code = "lookup"


def identifier(name):
    # Hyphens in measurement names join letters: I-V 300 K -> IV_300_K.
    name = re.sub(r"(?<=\w)-(?=\w)", "", name)
    name = re.sub(r"\W+", "_", name).strip("_")
    if name[:1].isdigit():
        name = "_" + name
    return name + "_" if keyword.iskeyword(name) else name


class Project:
    """A live native document. Use run(code) for one atomic, undoable script."""
    def __init__(self, backend, active=0, bindings=None, reads=None, references=None):
        self._backend = backend
        self._identity = backend.project_id
        self._active = active
        self._bindings = {} if bindings is None else bindings
        self._reads = {} if reads is None else reads
        self._references = {} if references is None else references

    @property
    def _native(self):
        if self._backend is None or self._backend.project_id != self._identity:
            raise RuntimeError("This worksheet reference belongs to a closed or replaced project")
        return self._backend

    @_native.setter
    def _native(self, backend):
        self._backend = backend

    @property
    def selected_columns(self):
        return tuple(self.by_id(id) for id in self._native.selected_columns)

    def select_columns(self, columns=(), *, add=False):
        ids = self._column_ids(columns)
        self._native.select_columns(ids, add)
        return self.selected_columns

    def _column_ids(self, columns):
        ids = []
        for column in columns:
            if not isinstance(column, Column) or column._project._native is not self._native:
                raise PlotLabError("Select columns from this project", "plot.column.invalid")
            ids.append(column.id)
        return ids

    def drop_columns(self, columns=None, *, layer=None, graph=None, mappings=()):
        """Drop the shared selection: layer adds curves, graph creates a layer, neither creates a graph."""
        from _sst_plotlab import ColumnDrop, ColumnDropTarget
        request = ColumnDrop()
        request.project_id = self._native.project_id
        request.column_ids = list(self._native.selected_columns) if columns is None else self._column_ids(columns)
        for target in (layer, graph):
            if target is not None and target._project._native is not self._native:
                raise PlotLabError("Target belongs to another project", "plot.column.invalid")
        request.target = ColumnDropTarget.ExistingLayer if layer is not None else ColumnDropTarget.NewLayer if graph is not None else ColumnDropTarget.NewGraph
        request.layer_id = 0 if layer is None else layer.id
        request.graph_id = 0 if graph is None else graph.id
        request.mappings = list(mappings)
        try:
            return self.by_id(self._native.drop_columns(request))
        except (ValueError, IndexError, RuntimeError) as error:
            raise PlotLabError(str(error), "plot.column.drop") from error

    def copy_columns(self, columns=None):
        ids = list(self._native.selected_columns) if columns is None else self._column_ids(columns)
        return self._native.copy_columns(ids)

    def paste_special(self, clipboard, columns=None, *, formula=True, comments=True, units=True,
                      long_name=True, set_as=True, display_format=True, values=False, keep_source_links=False):
        from _sst_plotlab import ColumnPasteFields
        fields = ColumnPasteFields()
        fields.formula, fields.comments, fields.units = formula, comments, units
        fields.long_name, fields.set_as, fields.display_format = long_name, set_as, display_format
        fields.values = values
        ids = list(self._native.selected_columns) if columns is None else self._column_ids(columns)
        try:
            self._native.paste_special(clipboard, ids, fields, keep_source_links)
        except (ValueError, IndexError, RuntimeError) as error:
            raise PlotLabError(str(error), "plot.column.paste") from error

    def set_as(self, role, columns=None):
        from _sst_plotlab import ColumnRole
        roles = {"None": ColumnRole.None_, "X": ColumnRole.X, "Y": ColumnRole.Y,
                 "Z": ColumnRole.Z, "XError": ColumnRole.XError, "xErr": ColumnRole.XError,
                 "YError": ColumnRole.YError, "yErr": ColumnRole.YError,
                 "Label": ColumnRole.Label, "Disregard": ColumnRole.Disregard}
        if isinstance(role, str):
            if role not in roles:
                raise PlotLabError("Unknown column role", "plot.column.invalid")
            role = roles[role]
        ids = list(self._native.selected_columns) if columns is None else self._column_ids(columns)
        try:
            self._native.set_column_roles(ids, role)
        except (ValueError, IndexError, RuntimeError) as error:
            raise PlotLabError(str(error), "plot.column.invalid") from error

    @property
    def books(self):
        return Collection(self, 1)

    @property
    def sheets(self):
        return Collection(self, 2)

    @property
    def scripts(self):
        return Collection(self, 7)

    @property
    def graphs(self) -> Graphs:
        from .graphs import Graphs
        return Graphs(self)

    @property
    def history(self) -> tuple[str, ...]:
        return tuple(self._native.python_history)

    @property
    def sheet(self):
        active = self._active or self._native.active_sheet
        if not active:
            ids = self.sheets._ids()
            if not ids:
                raise LookupError("No worksheet; use sheets.new(name)")
            active = ids[0]
        return Sheet(self, active)

    def run(self, source, *, timeout_s=5, parameters=None):
        """Run Python off the owner thread; one undo step, rollback on error."""
        return run_result(self._native.run_python(source, self.sheet.id if len(self.sheets) else 0, timeout_s, parameters or {}))

    def run_script(self, script, *, parameters=None, timeout_s=5):
        """Run a saved script by stable ID or name, with parameter overrides."""
        if isinstance(script, int):
            script = self.by_id(script)
        elif isinstance(script, str):
            script = self.scripts[script]
        return self.run(script._info["source"], parameters={**script._info["parameters"], **(parameters or {})}, timeout_s=timeout_s)

    def undo(self):
        self._native.undo()

    def edit_plot(self, *, action, objects, layer=None, before=None, visible=True,
                  kind="", group=None, name=""):
        """Edit graph objects through the recorded document command path.

        objects contains existing Object references, never numeric IDs. move inserts
        before a curve, or appends to layer; group=None retains membership, "" ungroups.
        Every call is one undo step; project.run batches calls into one script step.
        """
        try:
            return self._native.object_command(action=action, objects=list(objects), layer=layer,
                                              before=before, visible=visible, kind=kind,
                                              group=group, name=name)
        except (ValueError, TypeError, RuntimeError, IndexError) as error:
            raise PlotEditError(str(error)) from error

    @property
    def root(self):
        return self._wrap(self._native.root_id)

    def define_tag(self, name, *, unit="", use_as="", values=(), ask=""):
        return self._native.tag_define(name, unit, use_as, ask, list(values))

    def rename_tag(self, old, new):
        self._native.tag_rename(old, new)

    def filter_tags(self, name, comparison="eq", value=None, *, unit=""):
        return [self._wrap(id) for id in self._native.tag_filter(name, comparison, value, unit)]

    def preview_tags(self, path=None, *, target=None):
        target = self.root if target is None else target
        if target._project._native is not self._native:
            raise ValueError("target must belong to this project")
        if path is None:
            return self._native.tags_preview_current(target.id)
        return self._native.tags_preview(target.id, str(path))

    def apply_tags(self):
        self._native.tags_apply()

    def save_tags(self, path):
        self._native.tags_save(str(path))

    def prepare_import(self, paths, *, profile, destination="per_file_sheets", sheet=None):
        """Validate all sources and preview affected cells; changes no document data."""
        if sheet is not None and (not isinstance(sheet, Sheet) or sheet._project._native is not self._native):
            raise ValueError("sheet must belong to this project")
        return self._native.import_prepare([str(p) for p in paths], profile, destination, sheet.id if sheet else 0)

    def apply_import(self, *, replace_local=False, accept_grid=False, as_new=False):
        """Apply the reviewed preview in one recorded operation; unchanged data is a no-op."""
        return self._native.import_apply(replace_local=replace_local, accept_grid=accept_grid, as_new=as_new)

    def apply_analysis_template(self, path, files, *, folder=None):
        """Each file becomes a new book with the template's chain; one undo step.

        Returns {stage, message, files: [{path, status: done|blocked|failed, message, workbook_id, sheet_ids,
        report_ids, graph_ids, preflight: [{step, expected, actual, blocked}]}]}. Blocked files do not stop the others.
        """
        from .graphs import checked
        return checked(self._native.analysis_template_apply, str(path), [str(f) for f in files], folder.id if folder else 0)["result"]

    def redo(self):
        self._native.redo()

    def by_id(self, id):
        """Resolve a stable ID (also used by History as Python)."""
        token = f"id:{id}"
        bound = self._bindings.get(token, id)
        self._references[token] = bound
        return self._wrap(bound)

    def _wrap(self, id):
        from .graphs import Graph, Layer, Curve
        kind = self._native.info(id)["type"]
        return {1: Book, 2: Sheet, 3: Column, 4: Graph, 5: Layer, 6: Curve, 7: Script}.get(kind, Object)(self, id)


class Object:
    def __init__(self, project, id):
        self._project, self.id = project, id

    @property
    def _info(self):
        return self._project._native.info(self.id)

    @property
    def name(self):
        return self._info["name"]

    @name.setter
    def name(self, name):
        self._project._native.rename(self.id, str(name))

    @property
    def long_name(self):
        return self._info.get("long_name", "")

    @long_name.setter
    def long_name(self, value):
        self._project._native.metadata(self.id, "long_name", str(value))

    @property
    def short_name(self):
        return self.name

    @short_name.setter
    def short_name(self, name):
        self.name = name

    @property
    def tags(self):
        return {name: self.tag(name) for name in self._project._native.tag_names(self.id)}

    def tag(self, name="", *, use_as="", unit="", row=None):
        """Resolve a source/inherited tag, including units, state and provenance."""
        return self._project._native.tag_resolve(self.id, name, use_as, unit, row)

    def set_tag_legend(self, pattern):
        """Set a curve legend pattern such as {tag name}; one Undo."""
        self._project._native.tag_legend(self.id, pattern)

    def set_tag(self, name, value, *, unit=""):
        """One Undo; None stops inheritance and manual values survive re-import."""
        self._project._native.tag_set(self.id, name, value, unit)

    def __repr__(self):
        return f"{type(self).__name__}({self.name!r}, id={self.id})"


class Collection:
    def __init__(self, project, kind, parent=0):
        self._project, self._kind, self._parent = project, kind, parent

    def _ids(self):
        return self._project._native.ids(self._kind, self._parent)

    def __len__(self):
        return len(self._ids())

    def __iter__(self):
        return (self._project._wrap(id) for id in self._ids())

    def _lookup(self, key, attribute=False):
        ids = self._ids()
        indexed = isinstance(key, (int, np.integer))
        token = f"{self._kind}:{self._parent}:{'index' if indexed else 'attr' if attribute else 'name'}:{key}"
        bound = self._project._bindings.get(token)
        if bound is not None:
            try:
                kind = self._project._native.info(bound)["type"]
            except (KeyError, IndexError):
                kind = -1
            if kind != self._kind:
                raise LookupError(f"Missing referenced object ID {bound}: {key}")
            self._project._references[token] = bound
            return bound
        if indexed:
            id = ids[key]
            self._project._references[token] = id
            return id
        matches, aliases, candidates = [], [], []
        for id in ids:
            info = self._project._native.info(id)
            names = [info["name"], info.get("long_name", "")]
            if self._kind == 3:
                ordinal = ids.index(id) + 1
                letters = ""
                while ordinal:
                    ordinal, remainder = divmod(ordinal - 1, 26)
                    letters = chr(65 + remainder) + letters
                if key == letters:
                    aliases.append(id)
            candidates.extend(n for n in names if n)
            if key in ([identifier(n) for n in names if n] if attribute else names):
                matches.append(id)
        if not matches:
            matches = aliases
        if len(matches) > 1:
            labels = []
            for id in matches:
                info = self._project._native.info(id)
                parent = self._project._native.info(info["parent"])["name"]
                labels.append(f"{parent}/{info['name']} (id={id})")
            raise LookupError(f"Ambiguous {key!r}: " + ", ".join(labels))
        if not matches:
            close = difflib.get_close_matches(str(key), candidates, n=3)
            hint = f"; did you mean {', '.join(repr(n) for n in close)}?" if close else ""
            raise LookupError(f"Unknown name {key!r}{hint}")
        self._project._references[token] = matches[0]
        return matches[0]

    def __getitem__(self, key):
        if isinstance(key, slice):
            return [self._project._wrap(id) for id in self._ids()[key]]
        return self._project._wrap(self._lookup(key))

    def __getattr__(self, name):
        if name.startswith("_"):
            raise AttributeError(name)
        try:
            return self._project._wrap(self._lookup(name, True))
        except LookupError as e:
            raise AttributeError(str(e)) from e

    def __setitem__(self, key, values):
        if self._kind != 3:
            raise TypeError("Assign values through a worksheet column")
        self[key][:] = values

    def __dir__(self):
        return sorted(set(super().__dir__()) | {
            identifier(name) for obj in self for name in (obj.name, obj._info.get("long_name", "")) if name
        })

    def new(self, name, df=None):
        """Create a workbook or worksheet, optionally populated from pandas."""
        if self._kind == 7:
            return self._project._wrap(self._project._native.save_script(str(name), str(df or ""), 0))
        if self._kind not in (1, 2):
            raise TypeError("Use sheet.add_column(name, values)")
        native = self._project._native
        native.begin("New worksheet" if self._kind == 2 else "New workbook")
        try:
            parent = self._parent
            if not parent:
                if self._kind == 2:
                    books = self._project.books._ids()
                    parent = books[0] if books else native.create(0, 1, "Book1")
            obj = self._project._wrap(native.create(parent, self._kind, str(name)))
            if df is not None:
                for label in df.columns:
                    array = df[label].to_numpy()
                    obj.add_column(str(label), array, role="None" if array.dtype.kind in "OUS" else "Y")
            native.end(True)
            return obj
        except BaseException:
            native.end(False)
            raise


class Script(Object):
    @property
    def source(self):
        return self._info["source"]

    @source.setter
    def source(self, source):
        self._project._native.save_script(self.name, str(source), self.id)

    @property
    def parameters(self):
        return self._info["parameters"]

    @parameters.setter
    def parameters(self, values):
        self._project._native.set_script_parameters(self.id, values)

    def run(self, *, parameters=None, timeout_s=5):
        return self._project.run_script(self.id, parameters=parameters, timeout_s=timeout_s)


class Book(Object):
    @property
    def sheets(self):
        return Collection(self._project, 2, self.id)

    def __getitem__(self, key):
        return self.sheets[key]

    def __getattr__(self, name):
        return getattr(self.sheets, name)


class ImportSource:
    def __init__(self, sheet, source_id):
        self.sheet, self.id = sheet, source_id

    @property
    def info(self):
        return next(source for source in self.sheet._info["import_sources"] if source["id"] == self.id)

    def refresh(self, *, path=None):
        """Refresh Preview / Re-import diff using the saved profile; no publication."""
        return self.sheet._project._native.import_refresh(worksheet=self.sheet.id, source=self.id,
                                                         path=None if path is None else str(path))

    def relink(self, *, path):
        """Record a new source path only after proving identical file bytes."""
        return self.sheet._project._native.import_relink(worksheet=self.sheet.id, source=self.id, path=str(path))


class SheetVariables:
    """Sheet-scoped variables: sheet.vars["T"] reads, sheet.vars["T"] = 300 sets (undoable), del removes."""

    def __init__(self, sheet):
        self._sheet = sheet

    def _entries(self):
        return self._sheet._project._native.sheet_variables(self._sheet.id)

    def _find(self, name):
        for entry in self._entries():
            if entry["name"] == name:
                return entry
        return None

    def __getitem__(self, name):
        entry = self._find(name)
        if entry is None:
            raise KeyError(name)
        return entry["value"]

    def __setitem__(self, name, value):
        self.set(name, value)

    def set(self, name, value, *, unit=None, comment=None):
        """Create or update a variable; unit and comment keep their old value unless given."""
        if isinstance(value, (int, np.integer)) and not isinstance(value, bool):
            value = float(value)
        current = self._find(name) or {"id": 0, "unit": "", "comment": ""}
        unit = current["unit"] if unit is None else unit
        comment = current["comment"] if comment is None else comment
        self._sheet._project._native.set_variable(self._sheet.id, current["id"], name, value, unit, comment)

    def __delitem__(self, name):
        entry = self._find(name)
        if entry is None:
            raise KeyError(name)
        self._sheet._project._native.remove_variable(self._sheet.id, entry["id"])

    def __contains__(self, name):
        return self._find(name) is not None

    def __iter__(self):
        return iter([entry["name"] for entry in self._entries()])

    def __len__(self):
        return len(self._entries())

    def keys(self):
        return [entry["name"] for entry in self._entries()]

    def items(self):
        return [(entry["name"], entry["value"]) for entry in self._entries()]


class Sheet(Object):
    @property
    def vars(self) -> SheetVariables:
        """Sheet-scoped variables, used in formulas as var("name")."""
        return SheetVariables(self)

    @property
    def analysis(self) -> SheetAnalysis:
        from .analysis import SheetAnalysis
        return SheetAnalysis(self)

    def recalculate_fit(self):
        """Re-run the fit attached to this report sheet; its existing output columns are rewritten as one undo step."""
        from .graphs import checked
        return checked(self._project._native.fit_recalculate, self.id)

    def save_analysis_template(self, path, name, *, graphs=()):
        """Capture this imported sheet's chain (formulas, variables, fits, given graphs) to a reusable template file."""
        from .graphs import checked
        return checked(self._project._native.analysis_template_save, self.id, str(path), name, [g.id for g in graphs])["result"]

    @property
    def import_sources(self):
        """Stable source objects; each owns a column group or row segment."""
        return [ImportSource(self, source["id"]) for source in self._info.get("import_sources", [])]

    def __dir__(self):
        return sorted(set(super().__dir__()) | {
            identifier(name) for col in self.columns for name in (col.name, col.long_name) if name
        })

    @property
    def columns(self):
        return Collection(self._project, 3, self.id)

    @property
    def rows(self):
        return Rows(self)

    def fit_column_width(self, columns=None):
        """Fit column widths to their content, like Column > Fit Column Width (one undo step). columns=None means all columns of this sheet."""
        ids = self._project._column_ids(self.columns if columns is None else columns)
        try:
            self._project._native.fit_column_widths(ids)
        except (ValueError, IndexError, RuntimeError) as error:
            raise PlotLabError(str(error), "plot.column.invalid") from error

    def __getitem__(self, key):
        return self.columns[key]

    def __getattr__(self, name):
        if name.startswith("_"):
            raise AttributeError(name)
        return getattr(self.columns, name)

    def __setitem__(self, key, values):
        try:
            column = self.columns[key]
        except LookupError as e:
            if isinstance(key, str) and str(e).find("Unknown name") >= 0:
                self.add_column(key, values)
                return
            raise
        column[:] = values

    def __delitem__(self, key):
        self._project._native.delete(self[key].id)

    def add_column(self, name, values=(), *, units="", role="Y"):
        """Add a named column; extend worksheet rows without truncating data."""
        native = self._project._native
        native.begin("Add column")
        try:
            array = np.asarray(values)
            if array.ndim != 1:
                raise ValueError("Column values must be one-dimensional")
            column = Column(self._project, native.add_column(self.id, str(name), array.dtype.kind in "OUS"))
            column[:] = array
            column.units = units
            column.role = role
            native.end(True)
            return column
        except BaseException:
            native.end(False)
            raise

    def sort(self, column, *, descending=False):
        """Sort whole rows by a column, keeping masks and row identities."""
        id = column.id if isinstance(column, Column) else self[column].id
        self._project._native.sort(self.id, id, bool(descending))

    @property
    def link_sets(self):
        """Linked column sets; a sort permutes every set that holds the key (see LinkSet.sort)."""
        return LinkSets(self)

    def sort_together(self, columns, *, descending=False, confirm_break_rows=False):
        """One-shot: sort the selected columns together by the leftmost one, without a persistent set."""
        ids = self._project._column_ids(columns)
        self._project._native.link_set_command("sort_selected", self.id, 0, "", 0, ids, 0, bool(descending), bool(confirm_break_rows))

    def to_pandas(self):
        import pandas as pd
        return pd.DataFrame({c.long_name or c.name: np.asarray(c) for c in self.columns})


class LinkSets:
    """Linked column sets of one sheet. Index by stable set ID."""

    def __init__(self, sheet):
        self._sheet = sheet

    def _items(self):
        native = self._sheet._project._native
        return [dict(id=set_id, name=native.link_set_name(self._sheet.id, set_id),
                     color=native.link_set_color(self._sheet.id, set_id),
                     members=native.link_set_members(self._sheet.id, set_id))
                for set_id in native.link_set_ids(self._sheet.id)]

    def __iter__(self):
        return iter([LinkSet(self._sheet, item["id"]) for item in self._items()])

    def __len__(self):
        return len(self._items())

    def __getitem__(self, set_id):
        if not any(item["id"] == set_id for item in self._items()):
            raise KeyError(f"No link set {set_id} on this sheet")
        return LinkSet(self._sheet, set_id)

    def create(self, name, columns, *, color=None):
        """Link columns into a new set. Overlap with other sets is allowed; the new set wins the shared alignment."""
        ids = self._sheet._project._column_ids(columns)
        new_id = self._sheet._project._native.link_set_command("create", self._sheet.id, 0, str(name), int(color or 0), ids, 0, False, False)
        return LinkSet(self._sheet, new_id)


class LinkSet:
    """One linked column set: members sort together and keep their record identity."""

    def __init__(self, sheet, set_id):
        self._sheet, self.id = sheet, set_id

    def _info(self):
        for item in self._sheet.link_sets._items():
            if item["id"] == self.id:
                return item
        raise KeyError(f"Link set {self.id} was deleted")

    @property
    def name(self):
        return self._info()["name"]

    @property
    def color(self):
        return self._info()["color"]

    @property
    def columns(self):
        return tuple(self._sheet._project.by_id(id) for id in self._info()["members"])

    def rename(self, name):
        self._sheet._project._native.link_set_command("rename", self._sheet.id, self.id, str(name), 0, [], 0, False, False)

    def sort(self, by, *, descending=False):
        """Sort by a member column. Every set that holds this column is permuted together."""
        key = by.id if isinstance(by, Column) else self._sheet[by].id
        self._sheet._project._native.link_set_command("sort", self._sheet.id, self.id, "", 0, [], key, bool(descending), False)

    def unlink(self, columns):
        ids = self._sheet._project._column_ids(columns)
        self._sheet._project._native.link_set_command("unlink", self._sheet.id, self.id, "", 0, ids, 0, False, False)

    def delete(self):
        self._sheet._project._native.link_set_command("delete", self._sheet.id, self.id, "", 0, [], 0, False, False)


class Column(Object, NDArrayOperatorsMixin):
    __array_priority__ = 1000

    def __array__(self, dtype=None, copy=None):
        self._project._reads[f"@{self.id}"] = self.id
        array = np.asarray(self._project._native.values(self.id), dtype=dtype)
        return array.copy() if copy else array

    def __array_ufunc__(self, ufunc, method, *inputs, **kwargs):
        if kwargs.get("out") is not None:
            raise TypeError("Assign the result to a column to preserve undo")
        return getattr(ufunc, method)(*(np.asarray(v) if isinstance(v, Column) else v for v in inputs), **kwargs)

    def __len__(self):
        return len(np.asarray(self))

    def __getitem__(self, key):
        return np.asarray(self)[key]

    def __setitem__(self, key, values):
        native = self._project._native
        if isinstance(key, slice) and key == slice(None):
            array = np.asarray(values)
            if array.ndim != 1:
                raise ValueError("Column values must be one-dimensional")
            native.set_values(self.id, array.tolist())
        elif isinstance(key, (int, np.integer)):
            index = int(key)
            if index < 0:
                index += len(self)
            if index < 0 or index >= len(self):
                raise IndexError("Column row index out of range")
            native.set_cells(self.id, index, [values])
        else:
            array = np.asarray(self).copy()
            array[key] = values
            native.set_values(self.id, array.tolist())

    @property
    def mask(self):
        return Mask(self)

    @property
    def valid(self):
        values = np.asarray(self)
        valid = ~np.asarray(self.mask)
        if values.dtype.kind in "fciu":
            valid &= np.isfinite(values)
        return values[valid]

    def max(self, *args, **kwargs):
        return self.valid.max(*args, **kwargs)

    def min(self, *args, **kwargs):
        return self.valid.min(*args, **kwargs)

    def mean(self, *args, **kwargs):
        return self.valid.mean(*args, **kwargs)

    def set_values(self, expression, *, mode="python", recalculate="Auto"):
        """Set a Python or legacy col(A) formula; stable reads drive recalc."""
        return run_result(self._project._native.set_formula(self.id, expression, mode, recalculate))

    def set_cell_formula(self, row, expression):
        """Set a persistent cell formula; row is zero-based, A1 references are one-based."""
        self._project._native.set_cell_formula(self.id, row, expression)

    def indexof(self, x, atol=0.0, rtol=0.0, n=1):
        """Rows whose value is within atol + rtol*|x| of x, nearest first. Rows are zero-based.

        n=1 (default) returns one (row, value, distance) tuple or None; n=0 returns all matches;
        n>1 at most n. n != 1 returns a NumPy structured array with fields row, value, distance.
        """
        if n < 0:
            raise ValueError("n must be 0 (all matches) or a positive count")
        rows, values, distances, _total = self._project._native.lookup_indexof(self.id, float(x), float(atol), float(rtol), int(n))
        if n == 1:
            return (int(rows[0]), float(values[0]), float(distances[0])) if len(rows) else None
        return np.rec.fromarrays([rows.astype(np.int64), values, distances], names="row,value,distance")

    def nearest(self, x):
        """Closest row to x regardless of tolerance (ties keep the lower row); zero-based, None when empty."""
        return self.indexof(x, sys.float_info.max, 0.0, 1)

    def value(self, row):
        """Value at a zero-based row; None when out of range, masked or not finite."""
        return self._project._native.lookup_value(self.id, int(row))

    def count_matches(self, x, atol=0.0, rtol=0.0):
        """Number of rows within the tolerance, even when indexof would cut the list."""
        return int(self._project._native.lookup_indexof(self.id, float(x), float(atol), float(rtol), 1)[3])


def _metadata(name):
    def get(self):
        return self._info[name]
    def set(self, value):
        self._project._native.metadata(self.id, name, str(value))
    return property(get, set)


for _name in ("units", "long_name", "comments", "role"):
    setattr(Column, _name, _metadata(_name))


class Mask:
    def __init__(self, column):
        self.column = column

    def __array__(self, dtype=None, copy=None):
        self.column._project._reads[f"@{self.column.id}"] = self.column.id
        return np.array(self.column._project._native.masks(self.column.id), dtype=dtype or bool)

    def __getitem__(self, key):
        return np.asarray(self)[key]

    def __setitem__(self, key, value):
        array = np.asarray(self)
        array[key] = value
        self.column._project._native.set_masks(self.column.id, array.tolist())


class Rows:
    def __init__(self, sheet, ids=None):
        self.sheet, self._row_ids = sheet, ids

    def _ids(self):
        return self.sheet._project._native.rows(self.sheet.id) if self._row_ids is None else self._row_ids

    def __len__(self):
        return len(self._ids())

    def __iter__(self):
        return (Row(self.sheet, id) for id in self._ids())

    def __getitem__(self, key):
        ids = self._ids()
        return Rows(self.sheet, ids[key]) if isinstance(key, slice) else Row(self.sheet, ids[key])

    def append(self, **values):
        """Append one row; names are resolved before any changes are made."""
        native = self.sheet._project._native
        columns = {self.sheet.columns._lookup(k, True): v for k, v in values.items()}
        native.begin("Append row")
        try:
            native.grow(self.sheet.id, len(self.sheet.rows) + 1)
            row = self.sheet.rows[-1]
            for id, value in columns.items():
                row._set(Column(self.sheet._project, id), value)
            native.end(True)
        except BaseException:
            native.end(False)
            raise


class Row:
    def __init__(self, sheet, id):
        object.__setattr__(self, "sheet", sheet)
        object.__setattr__(self, "id", id)

    def _index(self):
        return self.sheet._project._native.rows(self.sheet.id).index(self.id)

    def __getitem__(self, key):
        return self.sheet[key][self._index()]

    def __getattr__(self, name):
        return getattr(self.sheet, name)[self._index()]

    def _set(self, column, value):
        column[self._index()] = value

    def __setitem__(self, key, value):
        self._set(self.sheet[key], value)

    def __setattr__(self, name, value):
        self._set(getattr(self.sheet, name), value)


def plot(x: Column | None, y: Column, *, kind: str = "line+symbol", y_error: Column | None = None,
         x_error: Column | None = None, label: Column | None = None) -> Graph:
    """Plot worksheet columns through the shared Core command and undo path."""
    if not isinstance(y, Column) or any(not isinstance(c, Column) or c._project._native is not y._project._native for c in (x, y_error, x_error, label) if c is not None):
        raise PlotLabError("plot requires columns from the same project", "plot.object.project")
    from .graphs import Graph, kind_index, checked
    from _sst_plotlab import ColumnMapping
    mapping = ColumnMapping()
    mapping.y = y.id
    mapping.x = x.id if x is not None else 0
    mapping.y_error = y_error.id if y_error is not None else 0
    mapping.x_error = x_error.id if x_error is not None else 0
    mapping.label = label.id if label is not None else 0
    result = checked(y._project._native.plot_columns, y._info["parent"], [y.id], kind_index(kind), 0, 0, 0, [mapping])
    return Graph(y._project, result["graph_id"])


def namespace(project):
    return dict(project=project, books=project.books, sheets=project.sheets, graphs=project.graphs,
                sheet=project.sheet if len(project.sheets) else None, np=np, plot=plot)
