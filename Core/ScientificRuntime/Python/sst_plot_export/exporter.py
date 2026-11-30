"""No pyplot/global GUI backend; caller supplies ranges and ticks, never auto-fit."""
from pathlib import Path
import math
import os
import tempfile
from threading import RLock

import matplotlib as mpl
from matplotlib.backends.backend_agg import FigureCanvasAgg
from matplotlib.figure import Figure
from matplotlib.font_manager import FontProperties, findfont
from matplotlib.ft2font import FT2Font
from matplotlib.ticker import FixedLocator, FixedFormatter, FuncFormatter
from matplotlib.lines import Line2D
from matplotlib.patches import Rectangle, Polygon
from matplotlib.transforms import Affine2D
import re
import numpy as np
from .colormaps import COLORS


_export_lock = RLock()  # rc_context touches matplotlib globals while native draws may release the GIL.

def resolve_font(family, filename=""):
    """Resolve once for both ImGui and export; never substitute a missing font."""
    bundled = {"DejaVu Sans": "DejaVuSans.ttf", "DejaVu Serif": "DejaVuSerif.ttf",
               "DejaVu Sans Mono": "DejaVuSansMono.ttf"}
    if filename:
        path = Path(filename).expanduser().resolve(strict=True)
        if path.suffix.lower() not in (".ttf", ".otf"):
            raise ValueError("Choose a .ttf or .otf font")
    elif family in bundled:
        root = Path(mpl.get_data_path())
        # Source tree and installed app use the identical bundled font files.
        directory = root / "fonts/ttf"
        path = directory / bundled[family]
    else:
        path = Path(findfont(FontProperties(family=family), fallback_to_default=False))
    face = FT2Font(str(path))  # Validate before passing untrusted font bytes to ImGui.
    if filename and family and face.family_name != family:
        raise ValueError(f"Font family mismatch: expected {family}, got {face.family_name}")
    return str(path), face.family_name


def axis_label(config):
    unit = config.get("unit", "")
    return config["label"] + (f" ({unit})" if unit else "")


def _spatial_coordinate(values, config):
    # Project logarithmic geometry explicitly; mplot3d's log axes distort surfaces.
    return np.log10(values) if config["log"] else values


def draw_spatial(fig, ax, snapshot, series, x, y, font, three):
    kind = series["kind"]
    if (kind != 7) != three:
        raise ValueError("Separate heatmap and 3D plots")
    z = np.asarray(series["z"], dtype=float)
    mask = np.asarray(series.get("mask", []), dtype=bool)
    if z.shape != x.shape or (mask.size and mask.shape != x.shape) or np.any(np.isinf(z)):
        raise ValueError("Invalid Z/mask dimensions or infinite Z")
    valid = np.isfinite(x) & np.isfinite(y) & np.isfinite(z)
    if mask.size: valid &= ~mask
    log_color = snapshot["z_axis"]["log"] or snapshot["z_axis"].get("spec", {}).get("scale") in (1, 2, 3)
    policy = snapshot.get("nonpositive_color", 0)
    if policy not in (0, 1): raise ValueError("Invalid nonpositive colour policy")
    if log_color:
        if policy == 1 and np.any(valid & (z <= 0)):
            raise ValueError("Log colour scale requires positive Z; select Mask to omit nonpositive cells")
        valid &= z > 0
    for values, key in ((x, "x_axis"), (y, "y_axis"), (z, "z_axis")):
        if snapshot[key]["log"] and (key != "z_axis" or three): valid &= values > 0
    if kind in (5, 6):
        style = series["style"]
        xx, yy, zz = (np.where(valid, v, np.nan) for v in (x, y, z))
        xx, yy, zz = (_spatial_coordinate(v, snapshot[key]) for v, key in
                      zip((xx, yy, zz), ("x_axis", "y_axis", "z_axis")))
        label = series["label"] if style["legend"] else "_nolegend_"
        marker = ("", "o", "s", "D", "x", "+", "*")[style["marker"]]
        if kind == 5:
            ax.scatter(xx, yy, zz, marker=marker or "o", facecolors=style["fill"], edgecolors=style["outline"],
                       linewidths=style["line_pt"], s=(style["marker_pt"])**2, label=label, depthshade=False)
        else:
            ax.plot(xx, yy, zz, color=style["color"], linewidth=style["line_pt"], marker=marker,
                    markersize=style["marker_pt"], markerfacecolor=style["fill"], markeredgecolor=style["outline"], label=label)
        return
    cols = series["grid_columns"]
    if not isinstance(cols, int) or cols < 2 or len(x) % cols or len(x)//cols < 2:
        raise ValueError("Grid requires at least 2x2 row-major cells")
    rows = len(x)//cols
    xx, yy = x.reshape(rows, cols), y.reshape(rows, cols)
    if not (np.all(np.isfinite(x)) and np.all(np.isfinite(y)) and
            (np.all(np.diff(xx[0]) > 0) or np.all(np.diff(xx[0]) < 0)) and
            (np.all(np.diff(yy[:, 0]) > 0) or np.all(np.diff(yy[:, 0]) < 0)) and
            np.allclose(xx, xx[0], rtol=1e-12, atol=0) and np.allclose(yy, yy[:, :1], rtol=1e-12, atol=0)):
        raise ValueError("Non-uniform rows or unordered coordinates: expected a rectilinear grid")
    zz = np.where(valid, z, np.nan).reshape(rows, cols)
    color_range = snapshot.get("color_range")
    if color_range is None:
        color_valid = np.isfinite(z)
        if mask.size: color_valid &= ~mask
        if log_color: color_valid &= z > 0
        values = z[color_valid]
        lo, hi = (float(values.min()), float(values.max())) if values.size else ((1, 10) if log_color else (0, 1))
        if lo == hi:
            if log_color: lo, hi = lo/math.sqrt(10), hi*math.sqrt(10)
            else:
                padding = (abs(lo) if lo else 1)*.05
                lo, hi = lo-padding, hi+padding
    else:
        if len(color_range) != 2 or not all(math.isfinite(v) for v in color_range) or color_range[0] >= color_range[1]:
            raise ValueError("Invalid color range")
        lo, hi = color_range
    if log_color and lo <= 0: raise ValueError("Log colour limits must be positive")
    name = snapshot.get("colormap", "Viridis")
    if name not in COLORS: raise ValueError("Unknown colormap")
    keys = np.array([[(v >> shift) & 255 for shift in (0, 8, 16, 24)] for v in COLORS[name]])/255
    cmap = (mpl.colors.ListedColormap(keys, name) if name in ("Deep", "Dark", "Pastel", "Paired")
            else mpl.colors.LinearSegmentedColormap.from_list(name, keys, N=256))
    norm = mpl.colors.LogNorm(lo, hi) if kind == 7 and log_color else mpl.colors.Normalize(lo, hi)
    if kind == 4:
        # Drop the whole quad when any corner is missing, matching ImPlot3D.
        cells = valid.reshape(rows, cols)
        good = cells[:-1, :-1] & cells[1:, :-1] & cells[:-1, 1:] & cells[1:, 1:]
        from mpl_toolkits.mplot3d.art3d import Poly3DCollection
        corners = np.stack((xx, yy, zz), axis=-1)
        quads = np.stack((corners[:-1, :-1], corners[:-1, 1:], corners[1:, 1:], corners[1:, :-1]), axis=2)[good]
        colors = cmap(norm(quads[:, :, 2])).mean(axis=1)
        for i, key in enumerate(("x_axis", "y_axis", "z_axis")):
            quads[:, :, i] = _spatial_coordinate(quads[:, :, i], snapshot[key])
        ax.add_collection3d(Poly3DCollection(quads, facecolors=colors, edgecolors="none", zsort="average"))
        artist = mpl.cm.ScalarMappable(norm=norm, cmap=cmap)
    else:
        def edges(centres, logarithmic):
            v = np.log(centres) if logarithmic else centres
            mid = v[:-1]+np.diff(v)*.5
            out = np.r_[2*v[0]-mid[0], mid, 2*v[-1]-mid[-1]]
            return np.exp(out) if logarithmic else out
        xe = edges(xx[0], snapshot["x_axis"]["log"])
        ye = edges(yy[:, 0], snapshot["y_axis"]["log"])
        artist = ax.pcolormesh(xe, ye, np.ma.masked_invalid(zz), cmap=cmap, norm=norm, shading="flat")
        contour = snapshot.get("contour_style", {})
        lines = series.get("contours", [])
        if contour.get("levels") and "contours" not in series:
            raise ValueError("Contours require the shared typed contour geometry")
        from matplotlib.collections import LineCollection
        segments, labelled = [], set()
        for line in lines:
            points = np.asarray([line["a"], line["b"]], dtype=float)
            level = line["level"]
            if points.shape != (2, 2) or not np.all(np.isfinite(points)) or not math.isfinite(level):
                raise ValueError("Invalid contour geometry")
            segments.append(points)
            midpoint = points.mean(axis=0)
            limits = snapshot["ranges"]
            if (contour.get("labels", True) and level not in labelled and
                    limits[0] <= midpoint[0] <= limits[1] and limits[2] <= midpoint[1] <= limits[3]):
                ax.text(*midpoint, f"{level:.6g}", color=contour.get("color", "black"), fontproperties=font, clip_on=True)
                labelled.add(level)
        if segments:
            ax.add_collection(LineCollection(segments, colors=[contour.get("color", "black")],
                                            linewidths=contour.get("line_pt", 1), clip_on=True))
    if snapshot.get("color_scale", True):
        bar = fig.colorbar(artist, ax=ax, pad=.14 if three else .04, fraction=.05)
        z_axis = snapshot["z_axis"]
        magnitude = max(abs(lo), abs(hi))
        exponent = max(-24, min(24, 3 * math.floor(math.log10(magnitude) / 3))) if magnitude else 0
        scale = 10.0 ** exponent
        prefix = ("y", "z", "a", "f", "p", "n", "µ", "m", "", "k", "M", "G", "T", "P", "E", "Z", "Y")[exponent // 3 + 8]
        bar.formatter = FuncFormatter(lambda value, _: f"{value / scale:.4g}")
        bar.update_ticks()
        bar.set_label(axis_label(dict(z_axis, unit=prefix + z_axis.get("unit", ""))), fontproperties=font)
        for tick in bar.ax.get_yticklabels(): tick.set_fontproperties(font)


_LINE_STYLES = ("-", (0, (6, 3)), (0, (1, 3)), (0, (6, 1.5, 1, 1.5)))


def _errors(series, minus_key, plus_key, values, config):
    if not series.get(minus_key):
        if series.get(plus_key): raise ValueError("Plus error requires minus error")
        return None
    minus = np.asarray(series[minus_key], dtype=float)
    plus = np.asarray(series.get(plus_key) or series[minus_key], dtype=float)
    if minus.shape != values.shape or plus.shape != values.shape or np.any(minus < 0) or np.any(plus < 0) or np.any(np.isinf(minus)) or np.any(np.isinf(plus)):
        raise ValueError("Invalid yErr" if minus_key == "y_error" else "Invalid xErr")
    scale = config.get("spec", {}).get("scale", 1 if config["log"] else 0)
    valid = np.isfinite(minus) & np.isfinite(plus)
    if scale in (1, 2, 3): valid &= values-minus > 0
    if scale == 4: valid &= (values-minus)*(values+plus) > 0
    return np.array([np.where(valid, minus, np.nan), np.where(valid, plus, np.nan)])

def _base_scale_functions(config):
    scale = config.get("spec", {}).get("scale", 1 if config["log"] else 0)
    if scale == 0: return lambda x: x, lambda x: x
    if scale in (1, 2, 3):
        function = (np.log10, np.log, np.log2)[scale-1]
        def logarithm(x):
            with np.errstate(divide="ignore", invalid="ignore"):
                return function(x)
        return logarithm, (lambda x: np.power(10., x)) if scale == 1 else np.exp if scale == 2 else (lambda x: np.power(2., x))
    if scale in (4, 5):
        offset = config.get("spec", {}).get("offset", 0) if scale == 5 else 0
        def reciprocal(x):
            with np.errstate(divide="ignore", invalid="ignore"):
                # FuncScale needs the increasing equivalent to preserve the requested axis direction.
                return np.divide(-1., np.asarray(x)-offset)
        return reciprocal, lambda x: offset+np.divide(-1., x)
    if scale in (6, 7):
        from scipy.special import ndtri, ndtr, logit, expit
        return (ndtri, ndtr) if scale == 6 else (logit, expit)
    raise ValueError("Formula scale export is unsupported")


def _scale_functions(config):
    forward, inverse = _base_scale_functions(config)
    spec = config.get("spec", {})
    intervals = sorted(sorted((float(forward(a)), float(forward(b)))) for a,b in spec.get("breaks", []))
    if not intervals: return forward, inverse
    compression = spec.get("breakCompression", .02)
    if not 0 < compression <= 1 or any(not math.isfinite(a+b) or a >= b for a,b in intervals):
        raise ValueError("Invalid axis break")
    def compressed(x):
        original = np.asarray(forward(x))
        result = original.copy()
        for a,b in intervals: result = result-np.clip(original-a, 0, b-a)*(1-compression)
        return result
    def expanded(x):
        x = np.asarray(x)
        result = x.copy()
        removed = 0
        for a,b in intervals:
            start = a-removed
            end = start+(b-a)*compression
            result = np.where(x >= end, result+(b-a)*(1-compression), result)
            result = np.where((x > start) & (x < end), a+(x-start)/compression, result)
            removed += (b-a)*(1-compression)
        return inverse(result)
    return compressed, expanded


def _rich_runs(text, math_text):
    if not math_text: return [(text, 1., 0.)]
    greek = dict(alpha="α", beta="β", gamma="γ", delta="δ", epsilon="ε", theta="θ", lambda_="λ",
                 mu="μ", nu="ν", pi="π", rho="ρ", sigma="σ", tau="τ", phi="φ", omega="ω", Delta="Δ", Sigma="Σ", Omega="Ω")
    for name, value in greek.items(): text = text.replace("\\" + name.rstrip("_"), value)
    text = text.replace("$", "")
    runs, start = [], 0
    for match in re.finditer(r"([_^])(?:\{([^}]*)\}|(.))", text):
        if match.start() > start: runs.append((text[start:match.start()], 1., 0.))
        runs.append((match[2] if match[2] is not None else match[3], .7, -.35 if match[1] == "^" else .3))
        start = match.end()
    if start < len(text): runs.append((text[start:], 1., 0.))
    return runs


def _text_width(fig, text, font):
    return fig.canvas.get_renderer().get_text_width_height_descent(text, font, False)[0] * 72 / fig.dpi


def _draw_axis_geometry(fig, ax, snapshot, font):
    geometry = snapshot.get("axis_geometry")
    if geometry is None: return
    width, height = snapshot["width_mm"] * 72 / 25.4, snapshot["height_mm"] * 72 / 25.4
    ax.set_axis_off()
    for stroke in geometry["strokes"]:
        a, b = stroke["from_pt"], stroke["to_pt"]
        alpha = (.10 if stroke["minor"] else .22) if stroke["grid"] and not stroke["reference"] else 1
        color = stroke.get("color", (0, 0, 0, -1))
        line = Line2D([a[0]/width, b[0]/width], [1-a[1]/height, 1-b[1]/height],
                      transform=fig.transFigure, linewidth=stroke["width_pt"], color=color if color[3] >= 0 else (0, 0, 0, alpha),
                      linestyle=_LINE_STYLES[stroke["style"]], solid_capstyle="butt", dash_capstyle="butt",
                      clip_on=False, zorder=.5 if stroke["grid"] else 5)
        line.set_gid("sst-axis-stroke")
        ax.add_artist(line)
    for caption in geometry["captions"]:
        props = font.copy()
        if caption["font_family"] and caption["font_family"] != font.get_name():
            path, family = resolve_font(caption["font_family"])
            props = FontProperties(family=family, fname=path)
        size = caption["font_pt"]
        runs = _rich_runs(caption["text"], caption["math"])
        widths = []
        for text, scale, _ in runs:
            props.set_size(size*scale); widths.append(_text_width(fig, text, props))
        anchor = caption["anchor_pt"]
        x = anchor[0] - sum(widths)*caption["alignment"][0]
        top = anchor[1] - size*caption["alignment"][1]
        rotation = caption["rotation_deg"]
        transform = Affine2D().rotate_deg_around(anchor[0], height-anchor[1], rotation).scale(1/width, 1/height) + fig.transFigure
        for (text, scale, shift), advance in zip(runs, widths):
            props.set_size(size*scale)
            artist = fig.text(x, height-top-size*shift, text, fontproperties=props.copy(),
                             ha="left", va="top", rotation=rotation, rotation_mode="anchor", transform=transform, zorder=6)
            artist.set_gid("sst-axis-caption")
            x += advance


def _draw_legend(fig, snapshot, font):
    legend, entries = snapshot["legend"], snapshot.get("legend_entries", [])
    if not legend["visible"] or not entries: return
    props = font.copy(); size = legend.get("font_pt") or snapshot["font_pt"]; props.set_size(size)
    gap, row = 6., size+6.
    columns = legend.get("columns", 1)
    if not isinstance(columns, int) or not 1 <= columns <= 16: raise ValueError("Invalid legend column count")
    cell = max(_text_width(fig, e["label"], props)+size*3+gap for e in entries)
    box_width = cell*min(columns, len(entries))+2*gap
    box_height = row*math.ceil(len(entries)/columns)+2*gap
    width, height = snapshot["width_mm"]*72/25.4, snapshot["height_mm"]*72/25.4
    frame = snapshot["data_frame"]
    left, right = frame[0]*width, (frame[0]+frame[2])*width
    top, bottom = (1-frame[1]-frame[3])*height, (1-frame[1])*height
    position = legend.get("position", 0)
    if position == 0 and legend["outside"]: position = 4
    x, y = right-box_width-gap, top+gap
    if position == 1: x = left+gap
    if position in (2, 3): y = bottom-box_height-gap
    if position == 3: x = left+gap
    if position == 4: x, y = right+gap, top
    if position == 5: x, y = left, top-box_height-40
    if position == 6: x, y = left, bottom+40
    relative = legend.get("relative_position")
    if relative is not None:
        if len(relative) != 2 or any(not math.isfinite(v) or abs(v) > 100000 for v in relative):
            raise ValueError("Invalid relative legend position")
        x, y = left+relative[0]*(right-left), top+relative[1]*(bottom-top)
    layout = snapshot.get("legend_geometry")
    if layout:
        x,y,box_width,box_height = layout["box_pt"]
        cell,row,size = layout["cell_pt"],layout["row_pt"],layout["font_pt"]
        props.set_size(size)
    box = Rectangle((x/width, 1-(y+box_height)/height), box_width/width, box_height/height,
                    transform=fig.transFigure, facecolor="white", edgecolor="black" if legend.get("frame", True) else "none",
                    linewidth=.5, zorder=10)
    box.set_gid("sst-legend-frame"); fig.add_artist(box)
    for i, entry in enumerate(entries):
        xx, yy = x+gap+cell*(i % columns), y+gap+row*(i//columns)
        alpha = 1 if entry["visible"] else .35
        if entry.get("kind") in (8, 9, 10, 11, 12, 13, 14, 15, 16, 18):
            line = Rectangle(((xx+size*.5)/width, 1-(yy+size)/height), size/width, size/height,
                             transform=fig.transFigure, facecolor=entry["color"], alpha=alpha, zorder=11)
        else:
            line = Line2D([xx/width, (xx+size*2)/width], [1-(yy+size/2)/height]*2,
                          transform=fig.transFigure, color=entry["color"], linewidth=entry["line_pt"],
                          solid_capstyle="butt", dash_capstyle="butt",
                          linestyle="none" if entry.get("kind", 0) == 1 else _LINE_STYLES[entry.get("line_style", 0)], alpha=alpha, zorder=11)
        line.set_gid("sst-legend-sample"); fig.add_artist(line)
        if entry["marker"]:
            marker = Line2D([(xx+size)/width], [1-(yy+size/2)/height], transform=fig.transFigure,
                            marker=("", "o", "s", "D", "x", "+", "*")[entry["marker"]],
                            markersize=entry["marker_pt"], markerfacecolor=entry["fill"], markeredgecolor=entry["outline"],
                            alpha=alpha, linestyle="none", zorder=12)
            fig.add_artist(marker)
        fig.text((xx+size*2.5)/width, 1-yy/height, entry["label"], fontproperties=props,
                 ha="left", va="top", alpha=1 if entry["visible"] else .4, zorder=11)
    # Physical coordinates for deterministic geometry tests; not used to transport runtime data.
    fig._sst_legend_box_pt = (x, y, box_width, box_height)


@mpl.rc_context({"lines.scale_dashes": False})
def build_figure(snapshot, dpi=300, _figure=None):
    width, height = snapshot["width_mm"], snapshot["height_mm"]
    if not all(math.isfinite(v) and v > 0 for v in (width, height, dpi, snapshot["font_pt"])):
        raise ValueError("Size, font size and DPI must be finite and positive")
    limits = snapshot["ranges"]
    if len(limits) != 4 or not all(math.isfinite(v) for v in limits) or limits[0] >= limits[1] or limits[2] >= limits[3]:
        raise ValueError("Invalid snapshot ranges")
    font_path, family = resolve_font(snapshot["font_family"], snapshot.get("font_file", ""))
    font = FontProperties(family=family, fname=font_path, size=snapshot["font_pt"])
    fig = _figure if _figure is not None else Figure(figsize=(width / 25.4, height / 25.4), dpi=dpi)
    if _figure is None: FigureCanvasAgg(fig)
    page_background = snapshot.get("page_background", (0, 0, 0, -1))
    if page_background[3] >= 0:
        fig.set_facecolor(page_background)
    three = any(e["kind"] in (4, 5, 6) for e in snapshot["series"])
    heatmap = any(e["kind"] == 7 for e in snapshot["series"])
    if (three and any(e["kind"] not in (4, 5, 6) for e in snapshot["series"]) or
            heatmap and any(e["kind"] != 7 for e in snapshot["series"])):
        raise ValueError("Separate 2D, heatmap and 3D series into different plots")
    if sum(e["kind"] in (4, 7) for e in snapshot["series"]) > 1:
        raise ValueError("Use one surface/heatmap grid per plot")
    ax = fig.add_axes(snapshot.get("data_frame", (0.16, 0.20, 0.66 if any(e["kind"] in (4, 7) for e in snapshot["series"]) else 0.78, 0.72)),
                      projection="3d" if three else None)
    layer_background = snapshot.get("layer_background", (0, 0, 0, -1))
    if layer_background[3] >= 0:
        ax.set_facecolor(layer_background)
    if three:
        ax.set_proj_type("ortho")
        ax.set_box_aspect((1, 1, 1))
        camera = snapshot.get("camera")
        if not camera: raise ValueError("3D export requires a resolved camera view")
        if camera:
            q = np.asarray(camera["rotation_xyzw"], dtype=float)
            ranges = camera["axis_limits"]
            if q.shape != (4,) or not np.all(np.isfinite(q)) or not np.isclose(q @ q, 1, atol=1e-4):
                raise ValueError("Invalid camera quaternion")
            if len(ranges) != 6 or not all(math.isfinite(v) for v in ranges) or any(ranges[i] >= ranges[i+1] for i in (0, 2, 4)):
                raise ValueError("Invalid camera limits")
            if any(snapshot[key]["log"] and ranges[2*i] <= 0 for i, key in enumerate(("x_axis", "y_axis", "z_axis"))):
                raise ValueError("Log camera limits must be positive")
            x, y, z, w = q
            right = np.array([1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)])
            view = np.array([2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)])
            elev, azim = np.arcsin(np.clip(view[2], -1, 1)), np.arctan2(view[1], view[0])
            u = np.array([-np.sin(azim), np.cos(azim), 0])
            v = np.cross(view, u)
            roll = np.arctan2(-right @ v, right @ u)
            ax.view_init(*np.degrees([elev, azim, roll]))
            limits = ranges[:4]
            ax.set_zlim(_spatial_coordinate(ranges[4:], snapshot["z_axis"]))
        z_axis = snapshot["z_axis"]
        ax.set_zscale("linear")
        ax.set_zlabel(axis_label(z_axis), fontproperties=font)
        ax.grid(any(snapshot[k]["grid"] for k in ("x_axis", "y_axis", "z_axis")))
    axes = [(ax.xaxis, snapshot["x_axis"]), (ax.yaxis, snapshot["y_axis"])]
    if three: axes.append((ax.zaxis, snapshot["z_axis"]))
    for axis, config in axes:
        setter = ax.set_xscale if axis is ax.xaxis else ax.set_yscale if axis is ax.yaxis else ax.set_zscale
        if not three and "spec" in config:
            lo, hi = limits[:2] if axis is ax.xaxis else limits[2:]
            code = config["spec"]["scale"]
            if code in (1,2,3) and lo <= 0: raise ValueError("Log ranges must be positive")
            if code == 4 and lo <= 0 <= hi: raise ValueError("Reciprocal range crosses zero")
            forward, inverse = _scale_functions(config)
            setter("function", functions=(forward, inverse))
        else: setter("log" if config["log"] and not three else "linear")
        if axis is not getattr(ax, "zaxis", None) and config["log"] and limits[0 if axis is ax.xaxis else 2] <= 0:
            raise ValueError("Log ranges must be positive")
        for major in (True, False):
            ticks = [t for t in config["ticks"] if t["major"] == major]
            setter = axis.set_major_locator if major else axis.set_minor_locator
            formatter = axis.set_major_formatter if major else axis.set_minor_formatter
            positions = [t["value"] for t in ticks]
            setter(FixedLocator(_spatial_coordinate(positions, config) if three else positions))
            formatter(FixedFormatter([t["label"] for t in ticks]))
        if not three: axis.grid(config["grid"])
        axis.label.set_fontproperties(font)
        if three or snapshot.get("axis_geometry") is None:
            for tick in axis.get_ticklabels(minor=False) + axis.get_ticklabels(minor=True):
                tick.set_fontproperties(font)
    ax.set_xlabel(axis_label(snapshot["x_axis"]), fontproperties=font)
    ax.set_ylabel(axis_label(snapshot["y_axis"]), fontproperties=font)
    markers = ("", "o", "s", "D", "x", "+", "*")
    for series in snapshot["series"]:
        x, y = np.array(series["x"], dtype=float), np.array(series["y"], dtype=float)
        if x.ndim != 1 or y.shape != x.shape:
            raise ValueError("Series must have equal length one-dimensional X/Y data")
        kind = series["kind"]
        if kind in range(9, 22):
            chart = series.get("chart")
            if chart is None:
                raise ValueError("Chart requires the shared typed geometry")
            style = series["style"]
            for path in chart["paths"]:
                points = np.asarray(path["points"], dtype=float)
                if points.ndim != 2 or points.shape[1] != 2 or not np.all(np.isfinite(points)):
                    raise ValueError("Invalid chart geometry")
                fill = path["filled"]
                alpha = mpl.colors.to_rgba(style["color"])[3] * (series.get("fill_alpha", .35) if kind in (15, 16, 18) and fill else 1)
                if fill:
                    ax.add_patch(Polygon(points, facecolor=style["color"],
                                         edgecolor="none" if kind in (16, 18) else style["color"],
                                         linewidth=style["line_pt"], alpha=alpha, clip_on=True))
                else:
                    ax.plot(points[:, 0], points[:, 1], color=style["color"], linewidth=style["line_pt"],
                            linestyle=_LINE_STYLES[style.get("line_style", 0)], clip_on=True)
            continue
        if kind in (4, 5, 6, 7):
            draw_spatial(fig, ax, snapshot, series, x, y, font, three)
            continue
        if three:
            raise ValueError("Separate 2D and 3D series")
        valid = np.isfinite(x) & np.isfinite(y)
        crossing = np.zeros(max(0, x.size-1), dtype=bool)
        for values, key in ((x, "x_axis"), (y, "y_axis")):
            axis_spec = snapshot[key].get("spec", {})
            scale = axis_spec.get("scale", 1 if snapshot[key]["log"] else 0)
            if scale in (1,2,3): valid &= values > 0
            if scale == 4: valid &= values != 0
            if scale == 5: valid &= values != axis_spec.get("offset", 0)
            if scale in (6,7): valid &= (values > 0) & (values < 1)
            for a,b in axis_spec.get("breaks", []):
                valid &= (values <= a) | (values >= b)
                crossing |= (np.minimum(values[:-1],values[1:]) <= a) & (np.maximum(values[:-1],values[1:]) >= b)
        x, y = np.where(valid, x, np.nan), np.where(valid, y, np.nan)
        for values,key,horizontal in ((x,"x_axis",True),(y,"y_axis",False)):
            config = snapshot[key].get("spec", {})
            if config.get("visible", True) and config.get("rugVisible"):
                from matplotlib.transforms import blended_transform_factory
                length = config.get("rugLengthPt", 4) / ((height if horizontal else width)*72/25.4)
                transform = blended_transform_factory(ax.transData,fig.transFigure) if horizontal else blended_transform_factory(fig.transFigure,ax.transData)
                frame = ax.get_position()
                edge = frame.y0 if horizontal else frame.x0
                color = config.get("lineColor", (0,0,0,-1))
                for value in values[np.isfinite(values)]:
                    line = Line2D([value,value] if horizontal else [edge,edge+length], [edge,edge+length] if horizontal else [value,value],
                                  transform=transform,color=series["style"]["color"] if color[3]<0 else color,linewidth=config.get("lineWidthPt",1),zorder=3)
                    line.set_gid("sst-rug");ax.add_artist(line)
        if series.get("masked_rows"):
            indices = np.asarray(series["masked_rows"])
            if indices.ndim != 1 or indices.dtype.kind not in "iu" or np.any(indices < 0) or np.any(indices >= x.size):
                raise ValueError("Invalid worksheet mask row")
            ax.scatter(x[indices], y[indices], color=series["style"].get("masked_color", (1, 0, 0, 1)), marker="x", s=36,
                       linewidths=1, label="_nolegend_", zorder=4)
        style, kind = series["style"], series["kind"]
        if kind == 8:
            gaps = np.abs(np.diff(x))
            gaps = gaps[np.isfinite(gaps) & (gaps > 0)]
            bar_width = .8 * float(np.min(gaps)) if gaps.size else .8
            error = _errors(series, "y_error", "y_error_plus", y, snapshot["y_axis"])
            x_error = _errors(series, "x_error", "x_error_plus", x, snapshot["x_axis"])
            ax.bar(x, y, width=bar_width, color=style["color"], edgecolor=style["outline"],
                   linewidth=style["line_pt"], label=series["label"] if style["legend"] else "_nolegend_",
                   yerr=error, xerr=x_error, ecolor=style["color"], capsize=style["cap_pt"]/2)
            continue
        marker = markers[style["marker"]]
        if kind in (1, 2) and not marker and style.get("marker_auto", True): marker = "o"
        args = dict(color=style["color"], linewidth=style["line_pt"],
                    solid_capstyle="butt", dash_capstyle="butt",
                    marker=marker if kind != 3 else "", markersize=style["marker_pt"],
                    markerfacecolor=style["fill"], markeredgecolor=style["outline"],
                    linestyle=_LINE_STYLES[style.get("line_style", 0)] if kind in (0, 2) else "none",
                    label=series["label"] if style["legend"] else "_nolegend_", clip_on=True)
        if series["y_error"] or series.get("x_error"):
            error = _errors(series, "y_error", "y_error_plus", y, snapshot["y_axis"])
            x_error = _errors(series, "x_error", "x_error_plus", x, snapshot["x_axis"])
            ax.errorbar(x, y, yerr=error, xerr=x_error, capsize=style["cap_pt"]/2, **args)
        elif kind == 3:
            raise ValueError("ErrorBars requires yErr")
        else:
            if np.any(crossing) and kind in (0,2):
                positions = np.flatnonzero(crossing)+1
                ax.plot(np.insert(x,positions,np.nan),np.insert(y,positions,np.nan),**args)
            else: ax.plot(x, y, **args)
    # Set AFTER ticks/series; disable autoscale, including on later draw/save.
    ax.set_xlim(_spatial_coordinate(limits[:2], snapshot["x_axis"]) if three else limits[:2])
    ax.set_ylim(_spatial_coordinate(limits[2:], snapshot["y_axis"]) if three else limits[2:])
    ax.set_autoscale_on(False)
    if not three:
        if snapshot["x_axis"].get("spec", {}).get("reverse"): ax.invert_xaxis()
        if snapshot["y_axis"].get("spec", {}).get("reverse"): ax.invert_yaxis()
        _draw_axis_geometry(fig, ax, snapshot, font)
    if snapshot.get("equal_aspect") and not three: ax.set_aspect("equal", adjustable="box")
    legend = snapshot["legend"]
    if snapshot.get("legend_entries"):
        _draw_legend(fig, snapshot, font)
    elif legend["visible"] and ax.get_legend_handles_labels()[0]:
        relative = legend.get("relative_position")
        if relative is not None:
            ax.legend(prop=font, loc="upper left", bbox_to_anchor=(relative[0], 1-relative[1]), borderaxespad=0)
        else:
            ax.legend(prop=font, loc="upper right", **({"bbox_to_anchor": (1, 1.28)} if legend["outside"] else {}))
    for layer in snapshot.get("layers", []):
        build_figure(layer, dpi, _figure=fig)
    return fig


def _raster_image(fig, pixels, dpi, background="white", transparent=False):
    from PIL import Image
    fig.set_size_inches([(v + 1e-7)/dpi for v in pixels])
    fig.patch.set_facecolor("none" if transparent else background)
    if transparent:
        for axis in fig.axes: axis.patch.set_facecolor("none")
    fig.canvas.draw()
    rendered = Image.fromarray(np.asarray(fig.canvas.buffer_rgba()))
    return rendered if transparent else rendered.convert("RGB")


def clipboard_dib(snapshot, dpi=300, background="white"):
    """Windows CF_DIB bytes from the same publication canvas as file export."""
    from io import BytesIO
    pixels = [math.floor(v*dpi/25.4 + 0.5) for v in (snapshot["width_mm"], snapshot["height_mm"])]
    if not math.isfinite(dpi) or not 0 < dpi <= 9600 or min(pixels) < 1 or max(pixels) > 65500 or math.prod(pixels) > 100000000:
        raise ValueError("Invalid clipboard image dimensions or DPI")
    with _export_lock:
        fig = build_figure(snapshot, dpi)
        try:
            image = _raster_image(fig, pixels, dpi, background)
            stream = BytesIO(); image.save(stream, format="BMP", dpi=(dpi, dpi))
            return stream.getvalue()[14:]
        finally: fig.clear()


def export_graph(snapshot, destination, format, dpi=300, background=None, *, options=None):
    """Return the rendered limits, useful to verify the embedded C++ boundary."""
    from PIL import Image, features
    options = {} if options is None else options
    if not isinstance(options, dict) or set(options) - {"quality", "transparent"}:
        raise ValueError("Encoder options must contain only quality and transparent")
    if not isinstance(options.get("transparent", False), bool):
        raise ValueError("Transparent must be a boolean")
    quality = options.get("quality", 95)
    if isinstance(quality, bool) or not isinstance(quality, int) or not 1 <= quality <= 100:
        raise ValueError("Image quality must be an integer from 1 to 100")
    if isinstance(dpi, bool) or not math.isfinite(dpi) or not 0 < dpi <= 9600:
        raise ValueError("DPI must be finite, positive and at most 9600")
    format = format.lower()
    if format == "jpg": format = "jpeg"
    if format == "tif": format = "tiff"
    raster = format in ("png", "jpeg", "tiff", "bmp", "webp")
    if not raster and format not in ("svg", "pdf", "eps"):
        raise ValueError("Supported export formats: SVG, PDF, PNG, JPEG, EPS, TIFF, BMP, WebP")
    if format == "webp" and not features.check("webp"):
        raise ValueError("This Pillow installation does not support WebP")
    pixels = [math.floor(v*dpi/25.4 + 0.5) for v in (snapshot["width_mm"], snapshot["height_mm"])]
    if min(pixels) < 1 or max(pixels) > 65500 or math.prod(pixels) > 100000000:
        raise ValueError("Graph export must contain 1 to 100 million pixels, at most 65500 per side")
    transparent = bool(options.get("transparent", False)) and format in ("png", "tiff")
    if format == "jpeg":
        if background is None or not mpl.colors.is_color_like(background):
            raise ValueError("JPEG requires an explicit opaque background")
        if mpl.colors.to_rgba(background)[3] != 1: raise ValueError("JPEG background must be opaque")
    destination = Path(destination)
    # Context isolates publication settings from any earlier embedded script.
    with _export_lock, mpl.rc_context({"svg.fonttype": "path", "pdf.fonttype": 42, "text.usetex": False,
                         "savefig.bbox": None, "path.simplify": False}):
        fig = build_figure(snapshot, dpi)
        if format == "eps":
            # PostScript has no alpha; composite colors against the chosen opaque page.
            page = np.array(mpl.colors.to_rgb(background or "white"))
            for line in fig.findobj(Line2D):
                alpha = line.get_alpha()
                for getter, setter in ((line.get_color, line.set_color),
                                       (line.get_markerfacecolor, line.set_markerfacecolor),
                                       (line.get_markeredgecolor, line.set_markeredgecolor)):
                    color = getter()
                    if mpl.colors.is_color_like(color):
                        rgba = mpl.colors.to_rgba(color, alpha)
                        if rgba[3] < 1:
                            setter(rgba[3]*np.array(rgba[:3])+(1-rgba[3])*page)
                line.set_alpha(None)
            for axis in fig.axes:
                for artist in axis.patches:
                    alpha = artist.get_alpha()
                    if alpha is not None and alpha < 1:
                        artist.set_facecolor(alpha*np.array(artist.get_facecolor()[:3])+(1-alpha)*page)
                        artist.set_alpha(1)
        if raster:
            # Agg truncates fractional pixels. Round the requested physical size.
            fig.set_size_inches([(v + 1e-7)/dpi for v in pixels])
        temporary = None
        try:
            with tempfile.NamedTemporaryFile(prefix=f".{destination.name}.", suffix=f".{format}",
                                             dir=destination.parent, delete=False) as stream:
                temporary = Path(stream.name)
                if raster:
                    # Every raster encoder consumes the same Agg pixels, including legends/insets/colorbars.
                    rendered = _raster_image(fig, pixels, dpi, background or "white", transparent)
                    encoding = {"dpi": (dpi, dpi)}
                    if format == "tiff": encoding["compression"] = "tiff_lzw"
                    if format in ("jpeg", "webp"): encoding["quality"] = quality
                    if format == "webp":
                        exif = Image.Exif()
                        exif[282] = dpi; exif[283] = dpi; exif[296] = 2
                        encoding["exif"] = exif
                    rendered.save(stream, format=format.upper(), **encoding)
                else:
                    fig.savefig(stream, format=format, dpi=dpi, bbox_inches=None)
                stream.flush(); os.fsync(stream.fileno())
            os.replace(temporary, destination)
            limits = tuple(snapshot["ranges"]) if fig.axes[0].name == "3d" else (*fig.axes[0].get_xlim(), *fig.axes[0].get_ylim())
        finally:
            if temporary is not None: temporary.unlink(missing_ok=True)
            fig.clear()
    return limits


def export_plots(exports, cancelled=lambda: False):
    """Render first, then commit; a failed batch restores earlier destinations."""
    from .files import commit_files
    destinations = [Path(item["destination"]) for item in exports]
    if not exports or len({p.resolve() for p in destinations}) != len(destinations):
        raise ValueError("Select distinct graph destinations")
    staged = []
    try:
        with _export_lock:
            for item, path in zip(exports, destinations):
                if cancelled():
                    raise RuntimeError("Export cancelled")
                fd, name = tempfile.mkstemp(prefix=".sst-plot-", dir=path.parent)
                os.close(fd)
                staged.append(Path(name))
                export_graph(item["snapshot"], name, item["format"], item["dpi"], item.get("background"), options=item.get("options"))
            commit_files(list(zip(staged, destinations)), cancelled)
    finally:
        for temporary in staged:
            temporary.unlink(missing_ok=True)
