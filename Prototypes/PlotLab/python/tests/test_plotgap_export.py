import copy
import csv
import math
import os
import json
from pathlib import Path

import numpy as np
import pytest
from PIL import Image
from sst_plotlab.exporter import build_figure, export_graph, export_data
from sst_plot_export.exporter import export_plots, _scene
from sst_plot_export.files import commit_files


def test_cpp_typed_map_matches_export_geometry():
    directory=os.environ.get("PLOTGAP_ARTIFACT_DIR")
    if not directory: pytest.skip("Set PLOTGAP_ARTIFACT_DIR to the native PlotTypes test artifacts")
    snapshot=json.loads((Path(directory)/"snapshot.json").read_text(encoding="utf-8"))
    assert snapshot["series"][0]["x"]==[0,1,2,0,1,2]
    assert snapshot["x_axis"]["unit"]=="um" and snapshot["z_axis"]["unit"]=="counts"
    lines=snapshot["series"][0]["contours"];assert lines
    for line in lines:
        for x,y in (line["a"],line["b"]): assert 1+x+3*y==pytest.approx(line["level"])
    scene=_scene(snapshot,96)
    actual=[p for p in scene["geometry"] if p["kind"]==0 and np.allclose(p["color"],snapshot["contour_style"]["color"])]
    for line in lines:
        a,b=project(snapshot,*line["a"],dpi=96),project(snapshot,*line["b"],dpi=96)
        assert any(np.allclose(p["values"][:4],[*a,*b],atol=.001) for p in actual)
    with Image.open(Path(directory)/"map.jpg") as image:
        assert image.size==(314,236)
        assert image.getpixel((0,0))==pytest.approx((51,102,153),abs=2)


def map_snapshot():
    axis = lambda label, unit: dict(label=label, unit=unit, log=False, grid=False, ticks=[])
    return dict(width_mm=80, height_mm=60, font_family="DejaVu Sans", font_pt=8,
                ranges=[9, 15, 85, 105], x_axis=axis("X", "um"), y_axis=axis("Y", "K"), z_axis=axis("Intensity", "counts"),
                legend=dict(visible=False, outside=False), color_scale=False,
                series=[dict(kind=7, label="Map", x=[10,12,14,10,12,14], y=[100,100,100,90,90,90],
                             z=[1,10,None,100,1000,10000], mask=[0,0,0,0,1,0], grid_columns=3, y_error=[])])


def project(snapshot,x,y,dpi=300):
    w,h=[int(math.nextafter(snapshot[k]*dpi/25.4, math.inf)) for k in ("width_mm","height_mm")]
    left,bottom,width,height=snapshot.get("data_frame",[.16,.2,.7,.66]);x0,x1,y0,y1=snapshot["ranges"]
    return [w*(left+width*(x-x0)/(x1-x0)),h*(1-bottom-height*(y-y0)/(y1-y0))]


def test_map_orientation_extent_log_policy_and_units():
    snapshot=map_snapshot();snapshot["z_axis"]["log"]=True
    scene=_scene(snapshot,300)
    cells=[p for p in scene["geometry"] if p["kind"]==1]
    assert len(cells)==4
    x,y=project(snapshot,9,105);xx,yy=project(snapshot,11,95)
    assert cells[0]["values"][:4] == pytest.approx([x,y,xx-x,yy-y],abs=.001)
    texts={p["text"] for p in scene["geometry"] if p["kind"]==3}
    assert "X (um)" in texts and "Y (K)" in texts
    snapshot["series"][0]["z"][1]=0
    assert len([p for p in _scene(snapshot,300)["geometry"] if p["kind"]==1])==3
    snapshot["nonpositive_color"]=1
    with pytest.raises(ValueError,match="positive"):_scene(snapshot,300)
    snapshot["nonpositive_color"]=0;snapshot["color_range"]=[0,100]
    with pytest.raises(ValueError,match="positive"):_scene(snapshot,300)


def test_shared_contour_segments_and_labels():
    snapshot=map_snapshot();snapshot["contour_style"]=dict(levels=[2.5],color=[1,0,0,1],line_pt=1.5,labels=True)
    snapshot["series"][0]["contours"]=[dict(level=2.5,a=[10,95],b=[14,95])]
    scene=_scene(snapshot,300)
    line=next(p for p in scene["geometry"] if p["kind"]==0 and p["color"]==[1,0,0,1])
    assert line["values"][:4] == pytest.approx([*project(snapshot,10,95),*project(snapshot,14,95)],abs=.001)
    assert line["values"][4] == pytest.approx(1.5*300/72)
    assert any(p["text"]=="2.5" for p in scene["geometry"] if p["kind"]==3)


@pytest.mark.parametrize("format", ["jpeg", "jpg", "png", "svg", "pdf"])
def test_publication_formats_physical_size_background_and_limits(tmp_path,format):
    snapshot=map_snapshot();target=tmp_path/f"map.{format}"
    assert export_graph(snapshot,target,format,300,background=(.2,.4,.6)) == (9,15,85,105)
    if format in ("jpeg","jpg","png"):
        with Image.open(target) as image:
            assert image.size == (944,708)
            if format in ("jpeg","jpg"):
                assert image.mode == "RGB"
                assert image.getpixel((0,0)) == pytest.approx((51,102,153),abs=2)
    if format in ("jpeg","jpg"):
        before=target.read_bytes()
        with pytest.raises(ValueError,match="explicit opaque"):export_graph(snapshot,target,format)
        assert target.read_bytes()==before


def table_snapshot():
    return dict(columns=[dict(id=1,name="Napięcie, µ",unit="V",values=[.12345678901234567,None,-2.5],mask=[0,0,1]),
                         dict(id=2,name="Signal",unit="A",values=[1e-200,math.nan,1e200],mask=[0,0,0])],
                rows=[2,0,1],mask_policy="preserve",missing_policy="empty",source_paths=[])


@pytest.mark.parametrize("format",["csv","tsv","dat"])
def test_data_precision_unicode_units_order_missing_and_mask_roundtrip(tmp_path,format):
    snapshot=table_snapshot();target=tmp_path/f"data.{format}";export_data(snapshot,target,format)
    with target.open(encoding="utf-8",newline="") as stream: rows=list(csv.reader(stream,delimiter="," if format=="csv" else "\t"))
    assert rows[0]==["Napięcie, µ","Napięcie, µ__masked","Signal","Signal__masked"]
    assert rows[1]==["V","","A",""]
    assert rows[2]==["-2.5","1","1e+200","0"]
    assert float(rows[3][0])==snapshot["columns"][0]["values"][0]
    assert float(rows[3][2])==1e-200
    assert rows[4]==["","0","","0"]
    snapshot["mask_policy"]="missing";snapshot["missing_policy"]="nan";export_data(snapshot,target,format)
    with target.open(encoding="utf-8",newline="") as stream: rows=list(csv.reader(stream,delimiter="," if format=="csv" else "\t"))
    assert rows[2]==["NaN","1e+200"]
    snapshot["mask_policy"]="omit_rows";export_data(snapshot,target,format)
    assert len(target.read_text(encoding="utf-8").splitlines())==4


def test_data_cancel_failure_and_source_protection(tmp_path):
    snapshot=table_snapshot();target=tmp_path/"data.csv";target.write_text("previous",encoding="utf-8")
    with pytest.raises(RuntimeError,match="cancelled"):export_data(snapshot,target,"csv",lambda:True)
    assert target.read_text()=="previous"
    snapshot["columns"][0]["values"][0]=math.inf
    with pytest.raises(ValueError,match="Infinite"):export_data(snapshot,target,"csv")
    assert target.read_text()=="previous"
    snapshot["source_paths"]=[str(target)]
    with pytest.raises(ValueError,match="source"):export_data(snapshot,target,"csv")
    assert [p.name for p in tmp_path.iterdir()]==["data.csv"]


def test_atomic_batch_rollback_and_completed_item_survives_cancel(tmp_path,monkeypatch):
    import sst_plot_export.files as files
    first,second=tmp_path/"first",tmp_path/"second";first.write_bytes(b"old1");second.write_bytes(b"old2")
    a,b=tmp_path/"a",tmp_path/"b";a.write_bytes(b"new1");b.write_bytes(b"new2")
    replace=files.os.replace
    def fail_second(source,destination):
        if Path(source)==b:raise OSError("injected commit failure")
        replace(source,destination)
    monkeypatch.setattr(files.os,"replace",fail_second)
    with pytest.raises(OSError,match="injected"):commit_files([(a,first),(b,second)])
    assert first.read_bytes()==b"old1" and second.read_bytes()==b"old2"
    snapshot=map_snapshot();export_graph(snapshot,first,"png")
    completed=first.read_bytes()
    with pytest.raises(RuntimeError,match="cancelled"):
        export_plots([dict(snapshot=snapshot,destination=second,format="png",dpi=100)],lambda:True)
    assert first.read_bytes()==completed and second.read_bytes()==b"old2"
