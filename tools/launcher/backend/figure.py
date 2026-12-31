"""Draws a plot of the page with matplotlib, for a file to put in a report."""

import io
import textwrap
from threading import Lock

import numpy as np

from .layout import ApiError

MIME = {"png": "image/png", "pdf": "application/pdf"}
WIDTH, HEIGHT, PANEL = 6.4, 4.8, 2.4   # inches. PANEL is one of several on top of each other
DPI = 300
TITLE = 60                             # letters in a line of the title
COLORS = {"text-2": "0.4", "bad": "tab:red", **{f"s{i + 1}": f"C{i}" for i in range(8)}}
LINE = 1.5 / 1.75                      # the page's line widths are in px
DOT = 1.5                              # and its dots have a radius
CLOSE = 0.03                           # marks closer than this share of the axis get one label
LETTER = 0.012                         # about how wide a letter of such a label is, as a share of the axis
MAX_INSIDE = {True: 6, False: 4}       # a longer legend goes next to the plot. True is for a single panel
TILT = 40                              # degrees, of names that don't fit side by side
drawing = Lock()                       # matplotlib isn't made for threads


def numbers(values):
    return np.array(values, dtype=float)  # null becomes nan


def merged(marks, close):
    """[(marks, label)], where marks that are close to each other share a label."""
    groups = []
    for mark in marks:
        group = next((g for g in groups if close(g[0], mark)), None)
        if group:
            group.append(mark)
        else:
            groups.append([mark])
    return [(g, ", ".join(dict.fromkeys(m["label"] for m in g))) for g in groups]


def write(ax, text, at, offset, **style):
    from matplotlib.patheffects import withStroke
    ax.annotate(text, at, offset, textcoords="offset points", fontsize=8, color="0.25", annotation_clip=True,
                path_effects=[withStroke(linewidth=2.5, foreground="white")], **style)


def draw_series(ax, s):
    x, y, color = numbers(s["x"]), numbers(s["y"]), COLORS[s["color"]]
    if s["mark"] == "bars":
        return ax.bar(x[:-1], y, np.diff(x), align="edge", color=color, edgecolor="white", linewidth=0.5)
    if s["mark"] == "dots":
        return ax.plot(x, y, "o", color=color, markersize=DOT * s["size"], markeredgecolor="white", markeredgewidth=0.4 if s["size"] > 3 else 0)[0]
    dash = (0, [d / 1.75 for d in s["dash"]]) if s["dash"] else "-"
    return ax.plot(x, y, color=color, linewidth=LINE * s["width"], linestyle=dash, alpha=s["alpha"])[0]


def draw_shape(ax, s):
    """An ellipse, or a cross without a and b."""
    from matplotlib.patches import Ellipse
    x, y, color = s["x"], s["y"], COLORS[s["color"]]
    if s.get("a") is None:
        ax.plot(x, y, "+", color=color, markersize=10, markeredgewidth=1.5)
        return write(ax, s["label"], (x, y), (6, 6))
    a, b, angle = s["a"], s["b"], s["angle"]
    ax.add_patch(Ellipse((x, y), 2 * a, 2 * b, angle=np.degrees(angle), fill=False, edgecolor=color, linewidth=1.2))
    top = np.hypot(a * np.sin(angle), b * np.cos(angle))
    write(ax, s["label"], (x + (a * a - b * b) * np.sin(angle) * np.cos(angle) / (top or 1), y + top), (0, 2), ha="center")


def draw_points(ax, points, x_range, y_range):
    """Events on a plot that isn't over time."""
    (x0, x1), (y0, y1) = x_range, y_range
    points = [p for p in points if x0 <= p["x"] <= x1 and y0 <= p["y"] <= y1]
    for p in points:
        ax.plot(p["x"], p["y"], "o", color="0.25", markersize=4)
    for group, label in merged(points, lambda p, q: abs(p["x"] - q["x"]) < 5 * CLOSE * (x1 - x0) and abs(p["y"] - q["y"]) < CLOSE * (y1 - y0)):
        group.sort(key=lambda p: p["x"])
        inward = group[0]["x"] > x0 + 0.75 * (x1 - x0)  # else it would run out of the plot
        p = group[0 if inward else -1]
        write(ax, label, (p["x"], p["y"]), (-6 if inward else 6, 0), ha="right" if inward else "left", va="center")


def draw_uprights(axes, lines, x_range):
    """Dashed lines through all panels, named above the plot. Returns the height the names need in inches."""
    x0, x1 = x_range
    lines = [line for line in lines if x0 <= line["x"] <= x1]
    for ax in axes:
        for line in lines:
            ax.axvline(line["x"], color="0.4", linewidth=0.8, linestyle="--")
    if not lines:
        return 0
    groups = merged(lines, lambda p, q: abs(p["x"] - q["x"]) < CLOSE * (x1 - x0))
    ticks, names = [g[0]["x"] for g, _ in groups], [name for _, name in groups]
    widths = [LETTER * (len(name) + 2) * (x1 - x0) for name in names]
    flat = all(b - a > (v + w) / 2 for a, b, v, w in zip(ticks, ticks[1:], widths, widths[1:]))
    top = axes[0].secondary_xaxis("top")
    top.set_xticks(ticks, names, fontsize=8, color="0.25", **{} if flat else {"rotation": TILT, "ha": "left", "rotation_mode": "anchor"})
    top.tick_params(length=2, color="0.4", pad=2)
    return 0 if flat else max(map(len, names)) * LETTER * WIDTH * 0.85 * np.sin(np.radians(TILT))


def draw_panel(ax, p, equal, x_range, inside):
    """Returns whether the legend went next to the plot. inside is how many lines it may have in it."""
    handles = {}
    for b in p["bands"]:
        handles.setdefault(b["label"], ax.fill_between(numbers(b["x"]), numbers(b["low"]), numbers(b["high"]), color=COLORS[b["color"]], alpha=0.25, linewidth=0))
    for s in p["series"]:
        handles.setdefault(s["label"], draw_series(ax, s))
    for s in p["shapes"]:
        draw_shape(ax, s)
    if limit := p["limit"]:
        ax.axhline(limit["y"], color="tab:red", linewidth=1, linestyle="--")
        write(ax, limit["label"], (1, limit["y"]), (-4, 3), xycoords=ax.get_yaxis_transform(), ha="right")
    if p["bars"]:
        ax.yaxis.get_major_locator().set_params(integer=True)
    ax.grid(alpha=0.3)
    ax.set_axisbelow(True)
    ax.set_ylabel(p["label"])
    ax.set_ylim(p["range"], auto=equal)
    ax.ticklabel_format(axis="y", useOffset=False, style="plain" if p["plain"] else None)
    if equal:
        ax.set_aspect("equal", adjustable="datalim")
    draw_points(ax, p["points"], x_range, p["range"])
    handles.pop("", None)
    beside = p["legend"] and len(handles) > inside
    if p["legend"]:
        ax.legend(handles.values(), handles.keys(), fontsize="small", **{"loc": "upper left", "bbox_to_anchor": (1.01, 1)} if beside else {})
    return beside


def draw(plot):
    """The file's bytes. plot is what Chart.figure in web/chart.js makes."""
    import matplotlib  # takes a moment, so only once it is needed
    from matplotlib.figure import Figure
    panels, x = plot["panels"], plot["x"]
    # names come from the user, a $ in them is no formula. 42 keeps the text in a PDF editable
    with drawing, matplotlib.rc_context({"text.parse_math": False, "pdf.fonttype": 42}):
        fig = Figure((WIDTH, HEIGHT if len(panels) == 1 else 1 + PANEL * len(panels)), layout="constrained")
        axes = fig.subplots(len(panels), 1, sharex=True, squeeze=False)[:, 0]
        beside = [draw_panel(ax, p, plot["equal"], x["range"], MAX_INSIDE[len(panels) == 1]) for ax, p in zip(axes, panels)]
        names = draw_uprights(axes, plot["uprights"], x["range"])
        # room for what is around the plot, so it doesn't shrink
        fig.set_size_inches(WIDTH + 2 * any(beside), fig.get_figheight() + names)
        axes[0].set_title(textwrap.fill(plot["title"], TITLE))
        axes[-1].set_xlabel(x["label"])
        axes[-1].set_xlim(x["range"], auto=plot["equal"])
        axes[-1].ticklabel_format(axis="x", useOffset=False, style="plain" if x["plain"] else None)
        file = io.BytesIO()
        fig.savefig(file, format=plot["format"], dpi=DPI)
    return file.getvalue()


def post_figure(request):
    from .server import Raw  # server.py imports this module
    plot = request.body
    if plot.get("format") not in MIME:
        raise ApiError(f"format has to be one of {', '.join(MIME)}")
    if not plot.get("panels"):
        raise ApiError("There is nothing to save in this plot")
    return Raw(draw(plot), MIME[plot["format"]])


ROUTES = [("POST", "/api/figure", post_figure)]
