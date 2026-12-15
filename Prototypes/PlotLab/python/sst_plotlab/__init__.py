"""Headless PlotLab Core commands, worksheet operations and publication export."""
from typing import TYPE_CHECKING
if TYPE_CHECKING:
    from .graphs import Graphs
    from .worksheet import Project, Collection, Sheet, plot
    project: Project
    graphs: Graphs
    books: Collection
    sheets: Collection
    sheet: Sheet

def __getattr__(name):
    if name in {"IntegralBaseline", "AnalysisRecipe", "AnalysisSettings", "AnalysisMethod", "ScientificOperation", "RecomputeState", "RecomputeInfo", "ColumnDrop", "ColumnDropTarget", "ColumnClipboard", "ColumnPasteFields", "ColumnRole", "BatchPreview", "BatchPreviewSeries", "BatchPlotOptions", "BatchPlotInput", "BatchPlotPlan", "BatchPlotStatus", "BatchItemStage", "ReaderStatus", "ReaderPoint", "ReaderReadout", "TagComparison", "TagFilter", "SavedTagView", "FolderItemKind", "FolderItem"}:
        import _sst_plotlab
        return getattr(_sst_plotlab, name)
    if name == "plot":
        from .worksheet import plot
        return plot
    if name in {"project", "books", "sheets", "sheet", "graphs"}:
        import _sst_plotlab
        from .worksheet import Project, current_project
        project = current_project.get() or Project(_sst_plotlab.active_document)
        return project if name == "project" else getattr(project, name)
    if name == "export_graph":
        from .exporter import export_graph
        return export_graph
    raise AttributeError(name)


from .graphs import Graph, Layer, Curve, Axis, Legend, GraphRange
from .worksheet import PlotLabError

__all__ = ["batch", "IntegralBaseline", "AnalysisRecipe", "AnalysisSettings", "AnalysisMethod", "ScientificOperation", "RecomputeState", "RecomputeInfo", "export_graph", "project", "books", "sheets", "sheet", "graphs", "plot",
           "Graph", "Layer", "Curve", "Axis", "Legend", "GraphRange", "PlotLabError",
           "ReaderStatus", "ReaderPoint", "ReaderReadout", "ColumnRole", "ColumnClipboard", "ColumnPasteFields", "ColumnDrop", "ColumnDropTarget"]


def batch(files, x, y, *, name="Batch", import_recipe=None, sigma="", metadata=(), analysis=None):
    """Batch Processing: one template (import + X/Y(/sigma) + analysis settings + metadata) over many files.

    Publishes one summary workbook as one undo step; a rerun with the same name refreshes that workbook in place and reuses unchanged files.
    Returns {stage, message, workbook_id, analysed, reused, failed, rows: [{path, status, parameters, ...}]}.
    """
    import _sst_plotlab
    from .worksheet import current_project
    current = current_project.get()
    native = current._native if current is not None else _sst_plotlab.active_document
    request = dict(name=name, x=x, y=y, sigma=sigma, metadata=list(metadata), files=[str(f) for f in files])
    if import_recipe is not None:
        request["import"] = import_recipe
    if analysis is not None:
        request["analysis"] = analysis
    response = native.batch_run(request)
    if not response.get("ok", False):
        raise PlotLabError(response["error"]["message"], "plot.batch.failed")
    return response["result"]


class WorksheetSession:
    """Embedded worksheet commands with JSON-compatible dict inputs and outputs.

    Stable project IDs; data-operation ranges are zero-based and half-open.
    Physical values use explicitly named *_column_units fields.
    Masked analysis samples are JSON null; date_time uses Unix seconds in UTC.
    Failures return {ok: False, error: {type, message}}.
    clear_cells takes worksheet_id, column_ids and optional stable row_ids;
    omitted/empty row_ids clears all visible rows in one Core undo group.
    """

    def __init__(self, active=False):
        import _sst_plotlab
        from .worksheet import current_project
        current = current_project.get()
        self._session = (current._native if active and current is not None else _sst_plotlab.active_document if active
                         else _sst_plotlab.WorksheetSession())

    def derive(self, recipe):
        """Publish a typed Manual derivative/integral/smoothing recipe; return its stable Y output ID."""
        return self._session.derive(recipe)

    def derived_recipe(self, output_id):
        return self._session.derived_recipe(output_id)

    def update_derived(self, output_id, recipe):
        """Mark outputs stale. A changed x_column_id explicitly replaces the saved X dependency."""
        return self._session.update_derived(output_id, recipe)

    def recalculate(self, *, wait=True):
        return self._session.recalculate(wait)

    def cancel_recalculation(self):
        return self._session.cancel_recalculation()

    def recompute_info(self, output_id):
        return self._session.recompute_info(output_id)

    def batch(self, request):
        """Native batch_run: request = {files, x, y, name?, sigma?, metadata?, import?, analysis?}."""
        return self._session.batch_run(request)

    @property
    def analysis(self):
        from .analysis import AnalysisSession
        return AnalysisSession(self._session)

    def reader_mode(self, layer_id, enabled=True, *, cursor=0, linked_x=False):
        """View state only: cursor 0=A, 1=B. Matching physical units and axis transforms gate linked X."""
        return self._session.reader_mode(layer_id, enabled, cursor, linked_x)

    def reader_pick(self, layer_id, curve_id, row_id, *, cursor=0, toggle=False):
        """Select a stable source row; return a typed ReaderPoint in original physical units."""
        return self._session.reader_pick(layer_id, curve_id, row_id, cursor, toggle)

    def reader_readout(self, layer_id):
        """Typed A/B points and B-A differences; invalid or incompatible values have no delta."""
        return self._session.reader_readout(layer_id)

    def reader_axes_compatible(self, curve_id, layer_id):
        return self._session.reader_axes_compatible(curve_id, layer_id)

    def reader_end(self):
        return self._session.reader_end()

    def folder_contents(self, folder_id=0, *, view_id=0):
        """Typed records; saved views resolve current tags, including descendant sheets/curves."""
        return self._session.folder_contents(folder_id, view_id)

    def folder_create(self, name="Folder", *, folder_id=0):
        return self._session.folder_create(folder_id, name)

    def objects_move(self, ids, folder_id):
        return self._session.objects_move(ids, folder_id)

    def objects_delete(self, ids):
        """Delete selected objects and dependents in one undoable Core command."""
        return self._session.objects_delete(ids)

    def object_rename(self, id, name):
        return self._session.object_rename(id, name)

    def saved_tag_views(self):
        return self._session.saved_tag_views()

    def save_tag_view(self, view):
        return self._session.save_tag_view(view)

    def remove_tag_view(self, view_id):
        return self._session.remove_tag_view(view_id)

    def enter_subproject(self, folder_id=0):
        return self._session.enter_subproject(folder_id)

    def subproject_windows(self):
        return self._session.subproject_windows()

    def note_create(self, name="Note", *, folder_id=0):
        return self._session.note_create(folder_id, name)

    def note_text(self, id):
        return self._session.note_text(id)

    def note_set_text(self, id, text):
        return self._session.note_set_text(id, text)

    @property
    def analysis_recipes(self):
        """Accepted, versioned native recipes keyed by their output workbook IDs."""
        return self._session.analysis_recipes

    @property
    def project(self):
        from .worksheet import Project
        return Project(self._session)

    @property
    def books(self):
        return self.project.books

    @property
    def sheets(self):
        return self.project.sheets

    @property
    def graphs(self):
        return self.project.graphs

    @property
    def sheet(self):
        return self.project.sheet

    def run(self, source, *, timeout_s=5, parameters=None):
        return self.project.run(source, timeout_s=timeout_s, parameters=parameters)

    def console(self, source):
        from .worksheet import run_result
        return run_result(self._session.console(source, self.sheet.id if len(self.sheets) else 0))

    def complete(self, source, cursor=None, *, console=False):
        entries = self._session.complete(source if cursor is None else source[:cursor], self.sheet.id if len(self.sheets) else 0, console)
        return [dict(insert=insert, signature=signature, documentation=doc) for insert, signature, doc in entries]

    def command(self, request):
        import json
        return json.loads(self._session.command_json(json.dumps(request, allow_nan=False)))

    @property
    def import_recognitions(self):
        """Typed native candidates and evidence for the current import preview, in source order."""
        return self._session.import_recognitions

    def import_preview(self, paths, recipe, *, wait=True):
        """Bounded UTF-8 sample, with no project changes. Validate All checks every row.

        Explicit legacy Python hooks retain full-input preview and require trust.
        Commit verifies source hashes and publishes selected files as one undo step.
        """
        return self._session.import_preview([str(p) for p in paths], recipe, wait)

    def import_validate(self, paths, recipe, *, wait=True):
        """Validate complete files. Folders recurse, inherit tags.yaml and retain their tree.

        Invalid data files stay in the report while valid folder sources can commit;
        invalid tags.yaml cancels the whole transaction. Repeating a folder updates
        changed sources and preserves manual tags. One commit is one Undo.
        """
        return self._session.import_validate([str(p) for p in paths], recipe, wait)

    def execute(self, request):
        """Import edge: JSON-compatible request/response; shared native Core commands."""
        operation = request['op']
        if operation in ('import.preview', 'import.validate'):
            method = self.import_preview if operation == 'import.preview' else self.import_validate
            return method(request['paths'], request['profile'], wait=request.get('wait', True))
        if operation == 'import.commit':
            return self.import_commit(wait=request.get('wait', True))
        if operation == 'import.status':
            return self.import_status()
        if operation == 'import.cancel':
            self.import_cancel()
            return {'ok': True}
        if operation == 'import.profiles':
            import _sst_plotlab
            return {'ok': True, 'profiles': {**self._session.import_presets, 'HZB IV(T)': _sst_plotlab.hzb_import_profile()}}
        if operation == 'import.collect':
            return self._session.collect_import_sources([str(p) for p in request['paths']], request.get('recursive', False))
        if operation == 'import.profile.load':
            return {'ok': True, 'profiles': self.load_import_presets(request['path'])}
        if operation == 'import.profile.save':
            self.save_import_presets(request['path'], request['profiles'])
            return {'ok': True}
        raise ValueError(f'Unknown import operation: {operation}')

    def import_commit(self, *, wait=True):
        return self._session.import_commit(wait)

    def import_status(self):
        return self._session.import_status()

    def import_cancel(self):
        self._session.import_cancel()

    def trust_import_recipe(self, recipe):
        """Explicitly grant this exact recipe the worksheet Python permissions."""
        self._session.trust_import_recipe(recipe)

    def save_import_presets(self, path, presets):
        self._session.save_import_presets(str(path), presets)

    def load_import_presets(self, path):
        return self._session.load_import_presets(str(path))

    @property
    def import_recipes(self):
        """Immutable accepted recipe versions, keyed by stable fingerprint."""
        return self._session.import_recipes

    def drop_columns(self, request):
        """Drop stable column IDs through the same atomic Core command as the GUI."""
        return self._session.drop_columns(request)

    def plot_columns(self, worksheet_id, column_ids, kind=2, graph_id=0,
                     x_column_id=0, y_error_column_id=0, mappings=()):
        """Plot stable column IDs; kinds: 0 line, 1 scatter, 2 line+symbol, 8 column.

        graph_id=0 creates a graph; otherwise adds to its first layer.
        X defaults to the nearest designated X column or one-based row numbers.
        Returns {ok, graph_id, error}; uses the GUI's Core command/undo path.
        """
        return self._session.plot_columns(worksheet_id, column_ids, kind, graph_id,
                                          x_column_id, y_error_column_id, mappings)

    def create_map(self, request):
        return self._session.create_map(request)

    def group_command(self, layer_id, request):
        """Group rules/overrides/explicit series metadata via the shared Core command path."""
        return self._session.group_command(layer_id, request)

    def edit_plot(self, layer_id, request):
        """Typed Core command: kind/style/errors/group/transfer; stable IDs and coordinate units."""
        return self._session.plot_edit(layer_id, request)

    def create_layer(self, graph_id, request):
        """Frame is [left, bottom, width, height] in page fractions; copy_layer_id creates an inset."""
        return self._session.create_layer(graph_id, request)

    def edit_layer(self, layer_id, request):
        return self._session.edit_layer(layer_id, request)

    def arrange_layers(self, graph_id, columns=1, *, shared_x=False, shared_y=False):
        return self._session.arrange_layers(graph_id, columns, shared_x, shared_y)

    def import_image(self, path, calibration):
        return self._session.import_image(str(path), calibration)

    def save_graph_template(self, graph_id, path):
        return self._session.save_graph_template(graph_id, str(path))

    def template_batch_plan(self, path, inputs, options):
        return self._session.template_batch_plan(str(path), inputs, options)

    def template_batch_run(self, plan, *, wait=True):
        return self._session.template_batch_run(plan, wait)

    def template_batch_poll(self):
        return self._session.template_batch_poll()

    def template_batch_cancel(self):
        self._session.template_batch_cancel()

    def template_batch_plan_preview(self, plan, item=0):
        return self._session.template_batch_plan_preview(plan, item)

    def apply_graph_style(self, source_graph_id, graph_ids):
        return self._session.apply_graph_style(source_graph_id, graph_ids)

    def template_batch(self, path, inputs, *, format="png", wait=True, options=None):
        return self._session.template_batch(str(path), inputs, format, wait, options or {})

    def template_batch_preview(self, path, worksheet_id, *, bindings=None, options=None):
        return self._session.template_batch_preview(str(path), worksheet_id, bindings or {}, options or {})

    def export_data(self, request):
        return self._session.export_data(request)

    def export_figure(self, graph_id, path, format, *, dpi=300, width_mm=None, height_mm=None, background_rgb=(1, 1, 1)):
        return self._session.export_figure(graph_id, str(path), format, dpi, width_mm, height_mm, background_rgb)


__all__.append("WorksheetSession")
