"""Publication-edge checks for the shared Origin-style axis settings."""
import copy
import numpy as np
import pytest
from sst_plot_export.exporter import _scale_functions, build_figure
from test_axis_editor_export import cpp_fixture


@pytest.mark.parametrize('scale,values,intervals', [
    (0,[1,2,2.5,3,5,7,10],[[2,3],[6,8]]),
    (1,[1,2,2.5,3,5,7,10],[[2,3],[6,8]]),
    (2,[1,2,2.5,3,5,7,10],[[2,3],[6,8]]),
    (3,[1,2,2.5,3,5,7,10],[[2,3],[6,8]]),
    (4,[1,2,2.5,3,5,7,10],[[2,3],[6,8]]),
    (6,[.01,.2,.25,.3,.5,.6,.7,.8,.99],[[.2,.3],[.6,.8]]),
    (7,[.01,.2,.25,.3,.5,.6,.7,.8,.99],[[.2,.3],[.6,.8]]),
])
def test_export_transforms_and_breaks_recover_data(scale,values,intervals):
    forward,inverse=_scale_functions(dict(log=False,spec=dict(scale=scale,breaks=intervals,breakCompression=.02)))
    np.testing.assert_allclose(inverse(forward(np.array(values))),values,rtol=1e-10,atol=1e-12)


def test_export_preserves_axis_colors_rugs_and_line_gaps():
    snapshot=copy.deepcopy(cpp_fixture('cpp-axis-snapshot.json'))
    snapshot['x_axis']['spec'].update(scale=0,breaks=[[220,230]],breakCompression=.02,rugVisible=True,rugLengthPt=5)
    snapshot['axis_geometry']['strokes'][0]['color']=[1,0,0,1]
    figure=build_figure(snapshot)
    figure.canvas.draw()
    lines=figure.axes[0].lines
    assert any(line.get_gid()=='sst-rug' for line in lines)
    assert next(line for line in lines if line.get_gid()=='sst-axis-stroke').get_color()==[1,0,0,1]
    data=next(line for line in lines if line.get_gid() not in ('sst-rug','sst-axis-stroke'))
    assert np.any(np.isnan(data.get_xdata()))
