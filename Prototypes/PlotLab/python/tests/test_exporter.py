"""The app adapter shares its renderer and validation with PlotLab-Host's edge suite."""
from sst_plotlab import exporter as app
from sst_plot_export import exporter as shared


def test_plotlab_exporter_uses_shared_renderer():
    assert app.build_figure is shared.build_figure
    assert app.export_graph is shared.export_graph
    assert app.resolve_font is shared.resolve_font
