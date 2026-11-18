#!/usr/bin/env python3
"""die_view.py: the full top's routed die, by CU (#45 full top), from die_dump.tcl's output.

    die_view.py reduce <die_dir>              (stdlib only: runs on the build server)
        place.csv -> place_reduced.csv (x, y, type, cu); paths.csv -> paths_reduced.csv (+ start/end CU)
    die_view.py plot <die_dir> <out.png> [title]   (matplotlib + numpy: run locally)
        (a) one dot per primitive coloured by CU, density URAM banks as squares; (b) primitives per die cell, the
        crowding the router sees; (c) the worst failing paths as segments coloured by slack. Congestion windows on
        every panel: black = level 7, orange = 5-6, dashed = placer, solid = router. Meow."""
import csv
import re
import sys

CUS = [
    ("rho banks",        r"/rho_URAM|/p_ZZ3topE8rho_URAM"),
    ("hpwl_gradient",    r"/grp_hpwl_gradient_CU"),
    ("deposit",          r"/grp_bin_density"),
    ("gather",           r"/grp_gather_region_slots"),
    ("slow + field load", r"/grp_(slow_forces|load_field)"),
    ("step",             r"/grp_step_pass"),
    ("combine",          r"/grp_combine_pass"),
    ("m_axi + control",  r"/(gmem\d+_m_axi_U|control_s_axi_U)"),
    ("rest",             r"."),
]
COLOURS = {"rho banks": "#000000", "hpwl_gradient": "#1f77b4", "deposit": "#d62728", "gather": "#2ca02c",
           "slow + field load": "#bcbd22", "step": "#9467bd", "combine": "#ff7f0e", "m_axi + control": "#8c564b",
           "rest": "#7f7f7f"}


def cu_of(cell):
    return next(name for name, pattern in CUS if re.search(pattern, cell))


def reduce(die):
    with open(f"{die}/place.csv") as fin, open(f"{die}/place_reduced.csv", "w", newline="") as fout:
        out = csv.writer(fout)
        out.writerow(["x", "y", "type", "cu"])
        for row in csv.DictReader(fin):
            out.writerow([row["x"], row["y"], row["type"], cu_of(row["cell"])])
    with open(f"{die}/paths.csv") as fin, open(f"{die}/paths_reduced.csv", "w", newline="") as fout:
        out = csv.writer(fout)
        out.writerow(["slack", "levels", "datapath_delay", "route_delay", "sx", "sy", "ex", "ey", "start_cu", "end_cu"])
        for row in csv.DictReader(fin):
            out.writerow([row[k] for k in ("slack", "levels", "datapath_delay", "route_delay", "sx", "sy", "ex", "ey")]
                         + [cu_of(row["start"]), cu_of(row["end"])])


def windows_in_rpm(die):
    """Congestion windows mapped from tile GRID_POINTs to RPM by a least-squares fit on the calibration sample."""
    import numpy as np
    calib = np.genfromtxt(f"{die}/calib.csv", delimiter=",", names=True)
    fit_x = np.polyfit(calib["grid_x"], calib["rpm_x"], 1)
    fit_y = np.polyfit(calib["grid_y"], calib["rpm_y"], 1)
    windows = []
    for row in csv.DictReader(open(f"{die}/windows.csv")):
        xs = np.polyval(fit_x, [float(row["gx0"]), float(row["gx1"])])
        ys = np.polyval(fit_y, [float(row["gy0"]), float(row["gy1"])])
        windows.append((row["label"], int(row["level"]), min(xs), min(ys), abs(xs[1] - xs[0]), abs(ys[1] - ys[0])))
    return windows


def plot(die, dst, title):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    import numpy as np
    from matplotlib.collections import LineCollection
    from matplotlib.patches import Rectangle

    cells = list(csv.DictReader(open(f"{die}/place_reduced.csv")))
    xs = np.array([float(c["x"]) for c in cells]); ys = np.array([float(c["y"]) for c in cells])
    cu = np.array([c["cu"] for c in cells]); kind = np.array([c["type"] for c in cells])
    paths = list(csv.DictReader(open(f"{die}/paths_reduced.csv")))
    windows = windows_in_rpm(die)
    x_lim = (xs.min() - 20, xs.max() + 20); y_lim = (ys.min() - 20, ys.max() + 20)

    fig, axes = plt.subplots(1, 3, figsize=(30, 11))

    def draw_windows(ax):
        for label, level, x0, y0, w, h in windows:
            colour = "black" if level >= 7 else "darkorange"
            style = "--" if label.startswith("placer") else "-"
            ax.add_patch(Rectangle((x0, y0), w, h, fill=False, ec=colour, ls=style, lw=1.6))
        ax.set_xlim(*x_lim); ax.set_ylim(*y_lim); ax.set_aspect("auto")
        ax.set_xlabel("RPM_X"); ax.set_ylabel("RPM_Y")

    ax = axes[0]
    for name, _ in CUS:
        pick = (cu == name) & (kind != "BLOCKRAM")
        if name == "rho banks":
            continue
        ax.scatter(xs[pick], ys[pick], s=0.15, c=COLOURS[name], label=f"{name} ({pick.sum():,})", rasterized=True)
    rams = kind == "BLOCKRAM"
    ax.scatter(xs[rams & (cu != "rho banks")], ys[rams & (cu != "rho banks")], s=6, marker="s", c="#17becf",
               label="other BRAM/URAM")
    ax.scatter(xs[cu == "rho banks"], ys[cu == "rho banks"], s=14, marker="s", c="black", label="rho URAM banks (Pblocks)")
    draw_windows(ax)
    from matplotlib.lines import Line2D
    handles = [Line2D([], [], ls="", marker="o", ms=7, c=COLOURS[name], label=f"{name} ({(cu == name).sum():,})")
               for name, _ in CUS if name != "rho banks"]
    handles += [Line2D([], [], ls="", marker="s", ms=7, c="#17becf", label="other BRAM/URAM"),
                Line2D([], [], ls="", marker="s", ms=7, c="black", label="rho URAM banks (Pblocks)")]
    ax.legend(handles=handles, loc="upper right", fontsize=9, framealpha=0.9)
    ax.set_title("(a) kernel primitives by CU")

    ax = axes[1]
    heat, xe, ye = np.histogram2d(xs, ys, bins=[120, 90], range=[x_lim, y_lim])
    im = ax.imshow(heat.T, origin="lower", extent=[*x_lim, *y_lim], aspect="auto", cmap="magma")
    fig.colorbar(im, ax=ax, fraction=0.04, label="kernel primitives per cell")
    draw_windows(ax)
    ax.set_title("(b) crowding: kernel primitives per die cell")

    ax = axes[2]
    ax.scatter(xs[::20], ys[::20], s=0.1, c="#cccccc", rasterized=True)
    slack = np.array([float(p["slack"]) for p in paths])
    segments = [((float(p["sx"]), float(p["sy"])), (float(p["ex"]), float(p["ey"]))) for p in paths]
    lines = LineCollection(segments, cmap="plasma", linewidths=0.6)
    lines.set_array(slack)
    ax.add_collection(lines)
    fig.colorbar(lines, ax=ax, fraction=0.04, label="slack (ns)")
    draw_windows(ax)
    ax.set_title(f"(c) worst {len(paths):,} failing paths, start to end")

    fig.suptitle(title, fontsize=15)
    fig.tight_layout()
    fig.savefig(dst, dpi=110)


if __name__ == "__main__":
    if sys.argv[1] == "reduce":
        reduce(sys.argv[2])
    else:
        plot(sys.argv[2], sys.argv[3], sys.argv[4] if len(sys.argv) > 4 else "")
