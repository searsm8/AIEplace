#!/usr/bin/env python3
"""place_map.py: the hierarchy-coloured die view of a routed bin_density_CU (#48 congestion).

    place_map.py reduce <place.csv> <out.csv>          (stdlib only: runs on the build server)
        place_dump.tcl's cells -> x, y, primitive type, structure (hier_groups.py's groups, by instance path)
    place_map.py plot <reduced.csv> <windows_grid.csv> <out.png> [title]   (matplotlib + numpy: run locally)
        one dot per cell, coloured by structure, URAMs as squares; the congestion windows (window_tiles.tcl's
        corner-tile grid points, mapped to RPM through calib.csv beside them) as rectangles: black = level 7,
        orange = 5-6, dashed = placer, solid = router. Meow."""
import csv
import re
import sys

GROUPS = [
    ("producers",        r"/produce(_\d+)?_U0/"),
    ("units",            r"/deposit_unit\w*_U\d+/"),
    ("bank FIFOs",       r"/bank_FIFO(_\d+)+_U/"),
    ("drain_banks",      r"/drain_banks_U0/"),
    ("reader",           r"/deal_slots_U0/"),
    ("m_axi + control",  r"/(gmem\d+_m_axi_U|control_s_axi_U)/"),
    ("rest",             r"."),
]


def reduce(src, dst):
    with open(src) as fin, open(dst, "w", newline="") as fout:
        out = csv.writer(fout)
        out.writerow(["x", "y", "type", "group"])
        for row in csv.DictReader(fin):
            group = next(g for g, p in GROUPS if re.search(p, row["cell"]))
            kind = "URAM" if row["type"] == "BLOCKRAM" and "_URAM" in row["cell"] else row["type"]
            out.writerow([row["x"], row["y"], kind, group])


def plot(src, windows, dst, title):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib.patches import Rectangle
    colours = {"producers": "#d62728", "units": "#e377c2", "bank FIFOs": "#1f77b4", "drain_banks": "#2ca02c", "reader": "#9467bd",
               "m_axi + control": "#8c564b", "rest": "#7f7f7f"}
    pts = {g: ([], []) for g, _ in GROUPS}
    uram = ([], [])
    for row in csv.DictReader(open(src)):
        x, y = int(row["x"]), int(row["y"])
        if row["type"] == "URAM":
            uram[0].append(x); uram[1].append(y)
        pts[row["group"]][0].append(x); pts[row["group"]][1].append(y)
    fig, ax = plt.subplots(figsize=(11, 11))
    for g, (xs, ys) in pts.items():
        if xs:
            ax.scatter(xs, ys, s=0.3, c=colours[g], label=f"{g} ({len(xs):,})", rasterized=True)
    if uram[0]:
        ax.scatter(uram[0], uram[1], s=14, marker="s", facecolors="none", edgecolors="black", linewidths=0.6,
                   label=f"URAM ({len(uram[0])})")
    # Windows come as tile GRID_POINTs; calib.csv (beside windows.csv) pairs sampled cells' grid points with their
    # site RPM, and np.interp maps one to the other per axis (both are monotonic in position). Meow.
    import numpy as np
    calib = list(csv.DictReader(open(windows.replace("windows_grid.csv", "calib.csv"))))
    def axis(g, r):
        pairs = sorted({(int(c[g]), int(c[r])) for c in calib})
        return [p[0] for p in pairs], [p[1] for p in pairs]
    gx, rx = axis("grid_x", "rpm_x")
    gy, ry = axis("grid_y", "rpm_y")
    for w in csv.DictReader(open(windows)):
        x0, x1 = (float(np.interp(int(w[k]), gx, rx)) for k in ("gx0", "gx1"))
        y0, y1 = (float(np.interp(int(w[k]), gy, ry)) for k in ("gy0", "gy1"))
        lvl = int(w["level"])
        ax.add_patch(Rectangle((min(x0, x1), min(y0, y1)), abs(x1 - x0), abs(y1 - y0), fill=False,
                               edgecolor="orange" if lvl < 7 else "black", linewidth=1.0 + (lvl - 5),
                               linestyle="--" if w["label"].startswith("placer") else "-"))
    ax.set_title(title)
    ax.set_xlabel("site RPM x"); ax.set_ylabel("site RPM y")
    ax.legend(markerscale=12, loc="upper right", fontsize=8)
    fig.savefig(dst, dpi=110, bbox_inches="tight")


if __name__ == "__main__":
    if sys.argv[1] == "reduce":
        reduce(sys.argv[2], sys.argv[3])
    else:
        plot(sys.argv[2], sys.argv[3], sys.argv[4], sys.argv[5] if len(sys.argv) > 5 else "")
