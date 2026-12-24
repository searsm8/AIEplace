"""Stage 1: three storyboard concepts for the iteration animation, key frames to scale from iteration_timing.json. Meow.

usage: storyboards.py <software_picture.npz> <out dir>
"""
import json
import sys
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.font_manager as fm
import matplotlib.pyplot as plt
import numpy as np
from matplotlib.patches import Circle, FancyArrowPatch, FancyBboxPatch, Polygon, Rectangle, Wedge
from PIL import Image, ImageDraw, ImageFont

LATO = "/usr/share/fonts/truetype/lato/Lato-%s.ttf"
for weight in ("Regular", "Bold"):
    fm.fontManager.addfont(LATO % weight)
plt.rcParams.update({"font.family": "Lato", "hatch.linewidth": 2.0})

W, H = 1920, 1080
INK, MUTED, RULE, PALE = "#191919", "#5c5c5c", "#c9c9c9", "#f1f1f1"
# One colour per kernel; every pair passes the dataviz colour-blind checks. Labels carry the identity as well. Meow.
KERNEL_COLOR = {"update": "#2370cd", "gradient": "#f2a600", "density": "#00b894", "field": "#a02c6b", "host": "#7a7a7a"}
KERNEL_NAME = {"update": "Update kernel", "gradient": "Gradient kernel + AIE", "density": "Density kernel",
               "field": "Field kernel + AIE", "host": "Host CPU"}
ON_COLOR = {"update": "white", "gradient": INK, "density": INK, "field": "white", "host": "white"}


def tint(color, strength=0.22):
    rgb = np.array(matplotlib.colors.to_rgb(color))
    return tuple(1 - strength * (1 - rgb))


def load_schedule(path):
    """Phases as (kernel, label, start, end), in the order of placer_pl_loop.cpp. Meow."""
    data = json.loads(path.read_text())
    ms = data["kernel_ms"]
    phases, now = [], 0.0

    def add(kernel, label, duration, start):
        phases.append(dict(kernel=kernel, label=label, start=start, end=start + duration))
        return start + duration

    now = add("update", "STEP", ms["step"], now)
    deposit_end = add("density", "deposit", ms["deposit"], now)
    field_end = add("field", "field", ms["field"], deposit_end)
    now = add("gradient", "gradient x + y", ms["gradient"], now)
    data["idle"] = (field_end, now)
    now = add("density", "gather x", ms["gather_x"], now)
    now = add("density", "gather y", ms["gather_y"], now)
    now = add("update", "COMBINE x + y", ms["combine"], now)
    now = add("host", "schedule", data["host_schedule_ms"], now)
    data["phases"], data["attributed_end"], data["total"] = phases, now, data["iteration_wall_ms"]
    return data


def new_frame(data):
    fig = plt.figure(figsize=(W / 100, H / 100), dpi=100, facecolor="white")
    ax = fig.add_axes([0, 0, 1, 1])
    ax.set(xlim=(0, W), ylim=(H, 0))
    ax.axis("off")
    slow = data["loop_seconds"] * 1000 / data["total"]
    ax.text(60, 1046, f"AIEplace on the AMD VCK5000  ·  first full run, {data['date']}  ·  {data['design']}  ·  grid {data['grid']}"
            f"  ·  {data['clock_mhz']} MHz", size=17, color=MUTED, va="center")
    ax.text(W - 60, 1046, f"{slow:.0f}× slower than real", size=17, color=MUTED, va="center", ha="right", weight="bold")
    return fig, ax


def to_image(fig):
    fig.canvas.draw()
    image = Image.fromarray(np.asarray(fig.canvas.buffer_rgba())).convert("RGB")
    plt.close(fig)
    return image


def running(data, t):
    return [p for p in data["phases"] if p["start"] <= t < p["end"]]


def hatch_rect(ax, x, y, w, h):
    ax.add_patch(Rectangle((x, y), w, h, fc="white", ec=RULE, hatch="//", lw=1.5))


# ---------------------------------------------------------------- concept A: timeline

CAPTION_A = [(13.0, "STEP moves every cell"),
             (31.24, "Wirelength and density run side by side"),
             (47.36, "The density side waits 16 ms for the gradient"),
             (74.87, "Gather reads the density force on each cell"),
             (93.51, "COMBINE merges the two forces"),
             (97.09, "The host sets up the next iteration"),
             (1e9, "Three phases run alone: 59 of the 97 ms")]


def draw_timeline(data, t):
    fig, ax = new_frame(data)
    x0, x1, top, lane_h, bar_h = 420, 1850, 300, 128, 84
    px = lambda ms: x0 + ms / data["total"] * (x1 - x0)
    done = t >= data["total"]
    ax.text(60, 92, "One placement iteration", size=38, weight="bold", color=INK, va="center")
    ax.text(60, 165, next(c for end, c in CAPTION_A if t < end), size=30, color=INK, va="center")
    ax.text(W - 70, 118, f"{t:.1f} ms", size=60, weight="bold", color=INK, va="center", ha="right")

    lanes = ["update", "gradient", "density", "field", "host"]
    lane_y = {k: top + i * lane_h for i, k in enumerate(lanes)}
    for tick in range(0, 100, 20):
        ax.plot([px(tick)] * 2, [top - 30, top + 5 * lane_h - 20], color=PALE, lw=2, zorder=0)
        ax.text(px(tick), top + 5 * lane_h + 8, f"{tick} ms", size=18, color=MUTED, ha="center", va="center")
    for kernel in lanes:
        ax.text(x0 - 30, lane_y[kernel] + bar_h / 2, KERNEL_NAME[kernel], size=23, ha="right", va="center", color=INK,
                weight="bold" if any(p["kernel"] == kernel for p in running(data, t)) else "regular")

    idle0, idle1 = data["idle"]
    if t > idle0:
        end = min(t, idle1)
        hatch_rect(ax, px(idle0), lane_y["density"], px(end) - px(idle0), bar_h)
        if t >= idle1:
            ax.text(px((idle0 + idle1) / 2), lane_y["density"] + bar_h / 2, "idle 16 ms", size=21, weight="bold", ha="center",
                    va="center", color=INK, bbox=dict(fc="white", ec="none", pad=5))
    for p in data["phases"]:
        y, color = lane_y[p["kernel"]], KERNEL_COLOR[p["kernel"]]
        left, right = px(p["start"]), px(p["end"])
        ax.add_patch(Rectangle((left + 1, y), right - left - 2, bar_h, fc=tint(color, 0.16), ec="none"))
        if t > p["start"]:
            ax.add_patch(Rectangle((left + 1, y), px(min(t, p["end"])) - left - 2, bar_h, fc=color, ec="none"))
        ms = p["end"] - p["start"]
        if right - left > 150:
            ink = ON_COLOR[p["kernel"]] if t >= p["end"] else INK
            if p["start"] < t < p["end"] and ON_COLOR[p["kernel"]] == "white":
                ink = "white" if px(t) - left > 170 else INK
            ax.text(left + 14, y + 27, p["label"], size=20, weight="bold", color=ink, va="center")
            ax.text(left + 14, y + 60, f"{ms:.1f} ms", size=19, color=ink, va="center")
        elif p["kernel"] == "host":
            ax.text(left - 14, y + bar_h / 2, f"schedule {ms:.1f} ms  + 0.3 ms launch overhead", size=20, color=INK, ha="right", va="center")
        else:
            ax.text(right + 14, y + bar_h / 2, f"{p['label']} {ms:.1f} ms", size=20, color=INK, va="center", weight="bold")
    left = px(data["attributed_end"])
    ax.add_patch(Rectangle((left, lane_y["host"]), px(data["total"]) - left, bar_h, fc=INK if done else RULE, ec="none"))
    if not done:
        ax.plot([px(t)] * 2, [top - 36, top + 5 * lane_h - 20], color=INK, lw=4, zorder=5)
        ax.add_patch(Polygon([(px(t) - 15, top - 54), (px(t) + 15, top - 54), (px(t), top - 30)], fc=INK, zorder=5))
    else:
        for a, b in ((0, 12.991), (47.358, 93.516)):
            ax.plot([px(a) + 3, px(b) - 3], [top - 34] * 2, color=INK, lw=6, solid_capstyle="butt")
            ax.text(px((a + b) / 2), top - 58, "one kernel at a time", size=19, color=INK, ha="center", va="center") if b - a > 20 else None
    return to_image(fig)


# ---------------------------------------------------------------- concept B: chip map

CAPTION_B = {"STEP": "STEP: move every cell", "gradient x + y": "Gradient: wirelength force", "deposit": "Deposit: build the density map",
             "field": "Field: solve for the electric field", "gather x": "Gather x: density force per cell",
             "gather y": "Gather y: density force per cell", "COMBINE x + y": "COMBINE: merge the forces",
             "schedule": "Host: schedule for the next iteration"}
TRAFFIC = {"STEP": ("forces", "positions"), "gradient x + y": ("positions", "wirelength force"), "deposit": ("positions", "density map"),
           "field": ("density map", "field"), "gather x": ("field", "density force"), "gather y": ("field", "density force"),
           "COMBINE x + y": ("both forces", "total force")}


def draw_chip(data, t):
    fig, ax = new_frame(data)
    active = running(data, t)
    by_kernel = {p["kernel"]: p for p in active}
    ax.text(60, 70, "  +  ".join(CAPTION_B[p["label"]] for p in active), size=31, weight="bold", color=INK, va="center")
    ax.text(W - 60, 70, f"{t:.1f} ms", size=46, weight="bold", color=INK, va="center", ha="right")

    def box(x, y, w, h, fc, ec, lw=2):
        ax.add_patch(FancyBboxPatch((x, y), w, h, boxstyle="round,pad=0,rounding_size=12", fc=fc, ec=ec, lw=lw))

    def flow(xa, xb, y, color, label, on):
        ax.add_patch(FancyArrowPatch((xa, y), (xb, y), arrowstyle="-|>", mutation_scale=34 if on else 20, lw=9 if on else 2.5,
                                     color=color if on else RULE, shrinkA=0, shrinkB=0))
        if on and label:
            ax.text((xa + xb) / 2, y - 24, label, size=19, color=INK, ha="center", va="center")

    chip_top, chip_h = 130, 670
    host_on = "host" in by_kernel
    box(60, chip_top + 215, 190, 240, KERNEL_COLOR["host"] if host_on else PALE, RULE)
    ax.text(155, chip_top + 335, "Host\nCPU", size=26, weight="bold", color="white" if host_on else MUTED, ha="center", va="center")
    flow(255, 335, chip_top + 335, KERNEL_COLOR["host"], "", host_on)
    box(340, chip_top, 210, chip_h, "#e6e6e6" if active and not host_on else PALE, RULE)
    ax.text(445, chip_top + chip_h / 2, "DDR\nmemory", size=28, weight="bold", color=INK, ha="center", va="center")
    ax.add_patch(Rectangle((800, chip_top - 14), 1070, chip_h + 28, fc="none", ec=RULE, lw=2, ls=(0, (6, 5))))
    ax.text(1050, chip_top + chip_h + 34, "programmable logic", size=19, color=MUTED, ha="center", va="center")
    ax.text(1700, chip_top + chip_h + 34, "AI Engines", size=19, color=MUTED, ha="center", va="center")

    row_h, idle0, idle1 = 158, *data["idle"]
    for i, kernel in enumerate(["update", "gradient", "density", "field"]):
        y, color, phase = chip_top + i * (row_h + 12.5), KERNEL_COLOR[kernel], by_kernel.get(kernel)
        on = phase is not None
        idle = kernel == "density" and idle0 <= t < idle1
        box(830, y, 440, row_h, color if on else "white", color if on else RULE, 3)
        if idle:
            ax.add_patch(Rectangle((838, y + 8), 424, row_h - 16, fc="white", ec=RULE, hatch="//", lw=0))
        ink = ON_COLOR[kernel] if on else MUTED
        name = KERNEL_NAME[kernel].replace(" + AIE", "")
        pad = dict(fc="white", ec="none", pad=5) if idle else None
        ax.text(1050, y + 54, name, size=25, weight="bold", color=ink, ha="center", va="center", bbox=pad)
        status = f"{t - phase['start']:.1f} of {phase['end'] - phase['start']:.1f} ms" if on else "waiting for the gradient" if idle else ""
        ax.text(1050, y + 106, status, size=21, color=ink if on else INK, ha="center", va="center", bbox=pad if status else None)
        labels = TRAFFIC[phase["label"]] if on else ("", "")
        flow(555, 825, y + 58, color, labels[0], on)
        flow(825, 555, y + 124, color, labels[1], on)
        if kernel in ("gradient", "field"):
            box(1540, y, 310, row_h, color if on else "white", color if on else RULE, 3)
            ax.text(1695, y + row_h / 2, "wirelength\ngraph" if kernel == "gradient" else "FFT\ngraph", size=25, weight="bold",
                    color=ink, ha="center", va="center")
            flow(1275, 1535, y + 58, color, "", on)
            flow(1535, 1275, y + 124, color, "", on)

    x0, x1, bar_y = 60, 1860, 882
    px = lambda ms: x0 + ms / data["total"] * (x1 - x0)
    for p in data["phases"]:
        parallel = p["label"] in ("gradient x + y", "deposit", "field")
        y, h = (bar_y + (0 if p["kernel"] == "gradient" else 54), 50) if parallel else (bar_y, 104)
        color, on = KERNEL_COLOR[p["kernel"]], p["start"] <= t < p["end"]
        ax.add_patch(Rectangle((px(p["start"]) + 1, y), px(p["end"]) - px(p["start"]) - 2, h, fc=color if t >= p["start"] else tint(color)))
        if px(p["end"]) - px(p["start"]) > 100:
            ax.text((px(p["start"]) + px(p["end"])) / 2, y + h / 2, p["label"].replace(" x + y", ""), size=20, ha="center", va="center",
                    weight="bold", color=ON_COLOR[p["kernel"]] if t >= p["start"] else INK)
    hatch_rect(ax, px(idle0) + 1, bar_y + 54, px(idle1) - px(idle0) - 2, 50)
    ax.text(px((idle0 + idle1) / 2), bar_y + 79, "idle 16 ms", size=19, ha="center", va="center", color=INK, bbox=dict(fc="white", ec="none", pad=3))
    ax.plot([px(t)] * 2, [bar_y - 14, bar_y + 116], color=INK, lw=5)
    return to_image(fig)


# ---------------------------------------------------------------- concept C: dial with the data in the middle

CAPTION_C = {"STEP": ("STEP", "move every cell"), "gradient x + y": ("Gradient", "pull connected cells together"),
             "deposit": ("Deposit", "how full is each bin?"), "field": ("Field", "which way is less crowded?"),
             "gather x": ("Gather x", "push each cell apart"), "gather y": ("Gather y", "push each cell apart"),
             "COMBINE x + y": ("COMBINE", "add pull and push"), "schedule": ("Host", "set up the next iteration")}


def draw_dial(data, t, picture):
    fig, ax = new_frame(data)
    cx, cy, r_mid = 590, 520, 330
    active = running(data, t)
    labels = [p["label"] for p in active]
    angle = lambda ms: -90 + 360 * ms / data["total"]
    box = [cx - r_mid, cx + r_mid, cy + r_mid, cy - r_mid]

    log_cells = np.log1p(20 * picture["cells"]).T
    cells = 1 - 0.75 * log_cells / log_cells.max()
    cells = np.minimum(cells, 1 - 0.16 * picture["fixed"].T)
    density = np.log1p(3 * picture["rho"]).T
    magnitude = np.hypot(picture["field_x"], picture["field_y"])

    def show(image, clip, **style):
        ax.imshow(image, extent=box, origin="lower", aspect="auto", zorder=1, **style).set_clip_path(clip)

    whole = Circle((cx, cy), r_mid, transform=ax.transData)
    left_half = Wedge((cx, cy), r_mid, 90, 270, transform=ax.transData)
    right_half = Wedge((cx, cy), r_mid, -90, 90, transform=ax.transData)
    grey = dict(cmap="gray", vmin=0, vmax=1)
    density_map = matplotlib.colors.LinearSegmentedColormap.from_list("density", ["white", KERNEL_COLOR["density"], "#00382d"])

    def arrows(clip, color, half=None):
        step = 32
        rows, cols = np.mgrid[step // 2:512:step, step // 2:512:step]
        fx, fy, mag = (picture[k][cols, rows] if k else magnitude[cols, rows] for k in ("field_x", "field_y", None))
        length = 26 * np.sqrt(mag / magnitude.max())
        x, y = cx - r_mid + cols / 512 * 2 * r_mid, cy + r_mid - rows / 512 * 2 * r_mid
        keep = np.hypot(x - cx, y - cy) < r_mid - 25
        if half == "right":
            keep &= x > cx + 12
        for xi, yi, dx, dy in zip(x[keep], y[keep], (fx / mag * length)[keep], (fy / mag * length)[keep]):
            ax.add_patch(FancyArrowPatch((xi - dx, yi + dy), (xi + dx, yi - dy), arrowstyle="-|>", mutation_scale=13, lw=2.4, color=color, zorder=3))

    ax.set_autoscale_on(False)
    if "gradient x + y" in labels:
        show(cells, left_half, **grey)
        ax.text(cx - 165, cy - 60, "net pull arrows:\nneeds a sw_flat dump", size=17, ha="center", va="center", color=INK, zorder=4,
                bbox=dict(fc="white", ec=KERNEL_COLOR["gradient"], lw=3, pad=8))
        if "deposit" in labels:
            show(density, right_half, cmap=density_map)
        elif "field" in labels:
            show(cells, right_half, **grey)
            arrows(right_half, KERNEL_COLOR["field"], "right")
        else:
            ax.add_patch(Wedge((cx, cy), r_mid, -90, 90, fc="white", ec=RULE, hatch="//", lw=0, zorder=1))
            ax.text(cx + 165, cy, "waiting", size=26, weight="bold", ha="center", va="center", zorder=4, bbox=dict(fc="white", ec="none", pad=8))
        ax.plot([cx, cx], [cy - r_mid, cy + r_mid], color="white", lw=8, zorder=4)
    else:
        show(cells, whole, **grey)
        if labels and labels[0].startswith("gather"):
            arrows(whole, "#007a62")
    ax.add_patch(Circle((cx, cy), r_mid, fc="none", ec=RULE, lw=2, zorder=5))

    def arc(p0, p1, r, width, **style):
        ax.add_patch(Wedge((cx, cy), r, angle(p0) + 0.35, angle(p1) - 0.35, width=width, **style))

    for p in data["phases"]:
        inner = p["label"] in ("deposit", "field")
        r, width = (396, 52) if inner else (456, 54)
        color = KERNEL_COLOR[p["kernel"]]
        arc(p["start"], p["end"], r, width, fc=tint(color), ec="none")
        if t > p["start"]:
            arc(p["start"], min(t, p["end"]), r, width, fc=color, ec="none")
    arc(*data["idle"], 396, 52, fc="white", ec=RULE, hatch="//", lw=1)
    arc(data["attributed_end"], data["total"] + 0.15, 456, 54, fc=RULE, ec="none")
    hand = np.radians(angle(t))
    ax.plot([cx + 336 * np.cos(hand), cx + 470 * np.cos(hand)], [cy + 336 * np.sin(hand), cy + 470 * np.sin(hand)], color=INK, lw=6, zorder=6)

    tx = 1130
    ax.text(tx, 105, f"{t:.1f} ms", size=60, weight="bold", color=INK, va="center")
    ax.text(tx, 175, f"of a {data['total']:.1f} ms iteration", size=25, color=MUTED, va="center")
    y = 290
    for p in active:
        name, what = CAPTION_C[p["label"]]
        ms = p["end"] - p["start"]
        ax.add_patch(Rectangle((tx, y - 38), 16, 142, fc=KERNEL_COLOR[p["kernel"]]))
        ax.text(tx + 40, y, name, size=38, weight="bold", color=INK, va="center")
        ax.text(tx + 40, y + 48, what, size=25, color=INK, va="center")
        ax.text(tx + 40, y + 88, f"{ms:.1f} ms, {100 * ms / data['total']:.0f}% of the iteration", size=22, color=MUTED, va="center")
        y += 190
    if data["idle"][0] <= t < data["idle"][1]:
        ax.add_patch(Rectangle((tx, y - 38), 16, 142, fc="white", ec=MUTED, hatch="//", lw=1))
        ax.text(tx + 40, y, "Density side idle", size=38, weight="bold", color=INK, va="center")
        ax.text(tx + 40, y + 48, "16 ms waiting for the gradient", size=25, color=INK, va="center")

    x = tx
    for kernel, name in (("update", "update"), ("gradient", "gradient"), ("density", "density"), ("field", "field"), ("host", "host")):
        ax.add_patch(Rectangle((x, 846), 26, 26, fc=KERNEL_COLOR[kernel]))
        ax.text(x + 36, 860, name, size=20, color=INK, va="center")
        x += 62 + 12.5 * len(name)
    ax.text(tx, 925, "Times: card.  Picture: software run (sw_only, iteration "
            f"{int(picture['iteration'])}),\nbecause the card's cell positions were not saved.", size=19, color=MUTED, va="center", linespacing=1.4)
    return to_image(fig)


# ---------------------------------------------------------------- sheets

def sheet(title, frames, columns, path, scale=0.62):
    w, h, gap, head = int(W * scale), int(H * scale), 28, 84
    rows = -(-len(frames) // columns)
    page = Image.new("RGB", (columns * (w + gap) + gap, head + rows * (h + gap)), "#d6d6d6")
    ImageDraw.Draw(page).text((gap, 20), title, fill=INK, font=ImageFont.truetype(LATO % "Bold", 38))
    for i, frame in enumerate(frames):
        page.paste(frame.resize((w, h), Image.LANCZOS), (gap + i % columns * (w + gap), head + i // columns * (h + gap)))
    page.save(path)


def main():
    picture, out_dir = np.load(sys.argv[1]), Path(sys.argv[2])
    data = load_schedule(Path(__file__).with_name("iteration_timing.json"))
    concepts = {"a_timeline": ("DRAFT A: timeline", 2, [draw_timeline(data, t) for t in (22, 40, 68, data["total"])]),
                "b_chip_map": ("DRAFT B: chip map", 2, [draw_chip(data, t) for t in (6, 22, 40, 84)]),
                "c_dial": ("DRAFT C: dial, with the data in the middle", 2, [draw_dial(data, t, picture) for t in (6, 22, 40, 60)])}
    for name, (title, columns, frames) in concepts.items():
        sheet(title, frames, columns, out_dir / f"draft_{name}_20261224.png")
        for i, frame in enumerate(frames):
            frame.save(out_dir / f"draft_{name}_frame{i + 1}.png")


main()
