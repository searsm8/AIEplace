"""Where the time goes in one placement iteration on the card: a timeline figure (PNG, PDF) and a chip-map animation (GIF, MP4).
Every number comes from iteration_timing.json: after the next speedup, edit that file and run this again. Meow.

needs: matplotlib, Pillow, imageio-ffmpeg (pip, brings its own ffmpeg)
usage: iteration_figures.py <out dir> [--stills]     --stills: one PNG per animation phase instead of the animation
"""
import json
import subprocess
import sys
from multiprocessing import Pool
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.font_manager as fm
import matplotlib.pyplot as plt
import imageio_ffmpeg
import numpy as np
from matplotlib.patches import Circle, FancyArrowPatch, FancyBboxPatch, Polygon, Rectangle
from PIL import Image

for weight in ("Regular", "Bold"):
    fm.fontManager.addfont(f"/usr/share/fonts/truetype/lato/Lato-{weight}.ttf")
plt.rcParams.update({"font.family": "Lato", "hatch.linewidth": 2.0, "pdf.fonttype": 42})

W, H = 1920, 1080
FPS = 20
INK, MUTED, RULE, PALE = "#191919", "#5c5c5c", "#c9c9c9", "#f1f1f1"
# One colour per kernel; every pair passes the dataviz colour-blind checks. Labels carry the identity as well. Meow.
KERNEL_COLOR = {"update": "#2370cd", "gradient": "#f2a600", "density": "#00b894", "field": "#a02c6b", "host": "#7a7a7a"}
KERNEL_NAME = {"update": "Update kernel", "gradient": "Gradient kernel", "density": "Density kernel", "field": "Field kernel", "host": "Host CPU"}
ON_COLOR = {"update": "white", "gradient": INK, "density": INK, "field": "white", "host": "white"}

# label: (headline, data read from DDR, data written to DDR). Meow.
PHASE_TEXT = {"STEP": ("STEP: move every cell", "forces", "positions"),
              "gradient": ("Gradient: wirelength force", "positions", "wirelength force"),
              "deposit": ("Deposit: density map", "positions", "density map"),
              "field": ("Field: solve from the density", "density map", "field"),
              "gather x": ("Gather x: density force on each cell", "field x", "density force"),
              "gather y": ("Gather y: density force on each cell", "field y", "density force"),
              "COMBINE": ("COMBINE: merge the two forces", "both forces", "total force"),
              "schedule": ("Host: set up the next iteration", "", "")}


def tint(color, strength=0.22):
    return tuple(1 - strength * (1 - np.array(matplotlib.colors.to_rgb(color))))


def load_schedule():
    """The phases with start and end, in the order of placer_pl_loop.cpp. Meow."""
    data = json.loads(Path(__file__).with_name("iteration_timing.json").read_text())
    ms, phases = data["kernel_ms"], []

    def add(kernel, label, duration, start):
        phases.append(dict(kernel=kernel, label=label, start=start, end=start + duration))
        return start + duration

    step_end = add("update", "STEP", ms["step"], 0.0)
    gradient_end = add("gradient", "gradient", ms["gradient"], step_end)
    deposit_end = add("density", "deposit", ms["deposit"], step_end)
    field_end = add("field", "field", ms["field"], deposit_end)
    # The gathers start only after the gradient ends: the host waits for it before the schedule. Meow.
    if field_end > gradient_end:
        sys.exit("deposit + field outlast the gradient: the idle block and the critical path need redrawing")
    gather_x_end = add("density", "gather x", ms["gather_x"], gradient_end)
    gather_y_end = add("density", "gather y", ms["gather_y"], gather_x_end)
    combine_end = add("update", "COMBINE", ms["combine"], gather_y_end)
    # The code runs the schedule partly before the gathers and partly after COMBINE; only the total was timed. Meow.
    schedule_end = add("host", "schedule", data["host_schedule_ms"], combine_end)
    data.update(phases=phases, idle=(field_end, gradient_end), step_end=step_end, combine_end=combine_end,
                attributed_end=schedule_end, total=data["iteration_wall_ms"])
    if not 0 <= data["total"] - schedule_end < 1.0:
        sys.exit(f"the phases end at {schedule_end:.2f} ms but the iteration took {data['total']:.2f} ms")
    return data


def new_canvas(data):
    fig = plt.figure(figsize=(W / 100, H / 100), dpi=100, facecolor="white")
    ax = fig.add_axes([0, 0, 1, 1])
    ax.set(xlim=(0, W), ylim=(H, 0))
    ax.axis("off")
    ax.text(60, 1046, f"AIEplace on the AMD VCK5000  ·  first full run, {data['date']}  ·  {data['design']}  ·  grid {data['grid']}"
            f"  ·  {data['clock_mhz']} MHz  ·  median of 28 iterations", size=17, color=MUTED, va="center")
    return fig, ax


def hatched(ax, x, y, w, h):
    ax.add_patch(Rectangle((x, y), w, h, fc="white", ec=RULE, hatch="//", lw=1.5))


# ---------------------------------------------------------------- the timeline figure

def draw_timeline(data):
    fig, ax = new_canvas(data)
    x0, x1, top, lane_h, bar_h = 400, 1850, 320, 126, 86
    px = lambda ms: x0 + ms / data["total"] * (x1 - x0)
    lanes = ["update", "gradient", "density", "field", "host"]
    lane_y = {kernel: top + i * lane_h for i, kernel in enumerate(lanes)}
    axis_y = top + len(lanes) * lane_h - 16
    idle0, idle1 = data["idle"]
    alone = data["step_end"] + data["combine_end"] - idle1

    ax.text(60, 82, f"One placement iteration takes {data['total']:.1f} ms", size=38, weight="bold", color=INK, va="center")
    ax.text(60, 146, f"For {alone:.0f} ms only one kernel runs. The density side waits {idle1 - idle0:.0f} ms for the gradient.",
            size=27, color=INK, va="center")

    for tick in [*range(0, int(data["total"]) - 5, 20), data["total"]]:
        ax.plot([px(tick)] * 2, [top - 20, axis_y], color="#e4e4e4", lw=2, zorder=0)
        ax.text(px(tick), axis_y + 24, f"{tick:g} ms" if tick == int(tick) else f"{tick:.1f} ms", size=19, color=MUTED, ha="center", va="center")
    for a, b, label in ((0, data["step_end"], "one kernel"), (data["step_end"], idle1, "in parallel"), (idle1, data["combine_end"], "one kernel at a time")):
        parallel = label == "in parallel"
        ax.plot([px(a) + 4, px(b) - 4], [top - 32] * 2, color=RULE if parallel else INK, lw=6, solid_capstyle="butt")
        ax.text(px((a + b) / 2), top - 60, f"{label}, {b - a:.1f} ms" if b - a > 20 else label, size=20, color=MUTED if parallel else INK, ha="center", va="center")

    for kernel in lanes:
        name = KERNEL_NAME[kernel] + (" + AIE" if kernel in ("gradient", "field") else "")
        ax.text(x0 - 28, lane_y[kernel] + bar_h / 2, name, size=23, ha="right", va="center", color=INK)
    hatched(ax, px(idle0) + 1, lane_y["density"], px(idle1) - px(idle0) - 2, bar_h)
    ax.text(px((idle0 + idle1) / 2), lane_y["density"] + bar_h / 2, f"idle {idle1 - idle0:.0f} ms", size=21, weight="bold", ha="center",
            va="center", color=INK, bbox=dict(fc="white", ec="none", pad=5))
    for p in data["phases"]:
        left, right, y, ms = px(p["start"]), px(p["end"]), lane_y[p["kernel"]], p["end"] - p["start"]
        ax.add_patch(Rectangle((left + 1, y), right - left - 2, bar_h, fc=KERNEL_COLOR[p["kernel"]], ec="none"))
        if p["kernel"] == "host":
            ax.text(left - 14, y + 27, f"schedule {ms:.1f} ms, launch overhead {data['total'] - p['end']:.1f} ms", size=20, weight="bold", color=INK, ha="right", va="center")
            ax.text(left - 14, y + 60, "spread over the iteration, drawn at the end", size=18, color=MUTED, ha="right", va="center")
        elif right - left < 150:
            ax.text(right + 14, y + 27, p["label"], size=20, color=INK, va="center", weight="bold")
            ax.text(right + 14, y + 60, f"{ms:.1f} ms", size=20, color=INK, va="center")
        else:
            name = p["label"] + (" x + y" if p["label"] in ("gradient", "COMBINE") else "")
            ax.text(left + 14, y + 27, name, size=20, weight="bold", color=ON_COLOR[p["kernel"]], va="center")
            ax.text(left + 14, y + 60, f"{ms:.1f} ms", size=20, color=ON_COLOR[p["kernel"]], va="center")
    ax.add_patch(Rectangle((px(data["attributed_end"]), lane_y["host"]), px(data["total"]) - px(data["attributed_end"]), bar_h, fc=INK, ec="none"))
    return fig


# ---------------------------------------------------------------- the chip-map animation

def draw_chip(data, t, clock_s):
    """The chip at `t` ms into the iteration; the dots on the arrows move with `clock_s` seconds of playback. Meow."""
    fig, ax = new_canvas(data)
    ax.text(W - 60, 1046, f"{data['loop_seconds'] * 1000 / data['total']:.0f}× slower than real", size=17, color=MUTED, va="center", ha="right", weight="bold")
    idle0, idle1 = data["idle"]
    finished = t >= data["total"]
    active = {p["kernel"]: p for p in data["phases"] if p["start"] <= t < p["end"]}
    idle = idle0 <= t < idle1
    if finished:
        headline = f"For {data['step_end'] + data['combine_end'] - idle1:.0f} of the {data['total']:.0f} ms only one kernel runs"
    else:
        headline = "   |   ".join(PHASE_TEXT[p["label"]][0] for p in active.values()) + ("   |   Density side waits" if idle else "")
    ax.text(60, 70, headline or PHASE_TEXT["schedule"][0], size=31, weight="bold", color=INK, va="center")
    ax.text(W - 60, 70, f"{t:.1f} ms", size=46, weight="bold", color=INK, va="center", ha="right")

    def box(x, y, w, h, fc, ec, lw=2):
        ax.add_patch(FancyBboxPatch((x, y), w, h, boxstyle="round,pad=0,rounding_size=12", fc=fc, ec=ec, lw=lw))

    def flow(xa, xb, y, color, label, on):
        ax.add_patch(FancyArrowPatch((xa, y), (xb, y), arrowstyle="-|>", mutation_scale=34 if on else 20, lw=9 if on else 2.5,
                                     color=color if on else RULE, shrinkA=0, shrinkB=0))
        if on:
            spacing, sign = 50, np.sign(xb - xa)
            for along in np.arange((clock_s * 100) % spacing + 6, abs(xb - xa) - 38, spacing):
                ax.add_patch(Circle((xa + sign * along, y), 3.6, fc="white", ec="none", zorder=4))
            ax.text((xa + xb) / 2, y - 24, label, size=19, color=INK, ha="center", va="center")

    chip_top, chip_h, row_h = 130, 670, 158
    host_on = "host" in active
    box(60, chip_top + 215, 190, 240, KERNEL_COLOR["host"] if host_on else PALE, RULE)
    ax.text(155, chip_top + 335, "Host\nCPU", size=26, weight="bold", color="white" if host_on else MUTED, ha="center", va="center")
    flow(255, 335, chip_top + 335, KERNEL_COLOR["host"], "", host_on)
    box(340, chip_top, 210, chip_h, "#e2e2e2" if active and not host_on else PALE, RULE)
    ax.text(445, chip_top + chip_h / 2, "DDR\nmemory", size=28, weight="bold", color=INK, ha="center", va="center")
    ax.add_patch(Rectangle((800, chip_top - 14), 1070, chip_h + 28, fc="none", ec=RULE, lw=2, ls=(0, (6, 5))))
    ax.text(1050, chip_top + chip_h + 34, "programmable logic", size=19, color=MUTED, ha="center", va="center")
    ax.text(1695, chip_top + chip_h + 34, "AI Engines", size=19, color=MUTED, ha="center", va="center")

    for i, kernel in enumerate(["update", "gradient", "density", "field"]):
        y, color, phase = chip_top + i * (row_h + 12.5), KERNEL_COLOR[kernel], active.get(kernel)
        on, waiting = phase is not None, idle and kernel == "density"
        box(830, y, 440, row_h, color if on else "white", color if on else RULE, 3)
        if waiting:
            ax.add_patch(Rectangle((838, y + 8), 424, row_h - 16, fc="white", ec=RULE, hatch="//", lw=0))
        ink = ON_COLOR[kernel] if on else MUTED
        status = f"{t - phase['start']:.1f} of {phase['end'] - phase['start']:.1f} ms" if on else "waiting for the gradient" if waiting else ""
        pad = dict(fc="white", ec="none", pad=5) if waiting else None
        ax.text(1050, y + (54 if status else row_h / 2), KERNEL_NAME[kernel], size=25, weight="bold", color=ink, ha="center", va="center", bbox=pad)
        if status:
            ax.text(1050, y + 106, status, size=21, color=ink if on else INK, ha="center", va="center", bbox=pad)
        _, reads, writes = PHASE_TEXT[phase["label"]] if on else ("", "", "")
        flow(555, 825, y + 58, color, reads, on)
        flow(825, 555, y + 124, color, writes, on)
        if kernel in ("gradient", "field"):
            box(1540, y, 310, row_h, color if on else "white", color if on else RULE, 3)
            ax.text(1695, y + row_h / 2, "wirelength\ngraph" if kernel == "gradient" else "FFT\ngraph", size=25, weight="bold", color=ink, ha="center", va="center")
            flow(1275, 1535, y + 58, color, "", on)
            flow(1535, 1275, y + 124, color, "", on)

    # The time bar fills up to t. Labels are drawn twice, clipped to the filled and the unfilled part, to stay readable. Meow.
    x0, x1, bar_y = 60, 1860, 874
    px = lambda ms: x0 + ms / data["total"] * (x1 - x0)
    for p in data["phases"]:
        parallel = p["label"] in ("gradient", "deposit", "field")
        y, h = (bar_y + (0 if p["kernel"] == "gradient" else 54), 50) if parallel else (bar_y, 104)
        left, right, now = px(p["start"]) + 1, px(p["end"]) - 1, min(max(px(t), px(p["start"]) + 1), px(p["end"]) - 1)
        size, label = (20, p["label"]) if right - left > 100 else (15, "host" if p["kernel"] == "host" else p["label"])
        for a, b, fill, ink in ((left, now, KERNEL_COLOR[p["kernel"]], ON_COLOR[p["kernel"]]), (now, right, tint(KERNEL_COLOR[p["kernel"]]), INK)):
            if b > a:
                patch = ax.add_patch(Rectangle((a, y), b - a, h, fc=fill, ec="none"))
                ax.text((left + right) / 2, y + h / 2, label, size=size, ha="center", va="center", weight="bold", color=ink, clip_on=True).set_clip_path(patch)
    hatched(ax, px(idle0) + 1, bar_y + 54, px(idle1) - px(idle0) - 2, 50)
    ax.text(px((idle0 + idle1) / 2), bar_y + 79, f"idle {idle1 - idle0:.0f} ms", size=19, ha="center", va="center", color=INK, bbox=dict(fc="white", ec="none", pad=3))
    ax.add_patch(Rectangle((px(data["attributed_end"]), bar_y), px(data["total"]) - px(data["attributed_end"]), 104, fc=INK if finished else RULE, ec="none"))
    ax.add_patch(Polygon([(px(t) - 13, bar_y - 26), (px(t) + 13, bar_y - 26), (px(t), bar_y - 4)], fc=INK, zorder=5))
    ax.text(x1, bar_y + 126, f"host {data['host_schedule_ms']:.1f} ms + launch overhead {data['total'] - data['attributed_end']:.1f} ms: spread over the iteration, drawn at the end",
            size=16, color=MUTED, ha="right", va="center")
    return fig


def chip_image(args):
    fig = draw_chip(*args)
    fig.canvas.draw()
    image = Image.fromarray(np.asarray(fig.canvas.buffer_rgba())).convert("RGB")
    plt.close(fig)
    return image


def write_mp4(images, hold_seconds, path):
    """H.264 from the full-colour frames, the last one held. yuv420p and faststart so PowerPoint and browsers play it. Meow."""
    command = [imageio_ffmpeg.get_ffmpeg_exe(), "-y", "-loglevel", "error", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", f"{W}x{H}", "-r", str(FPS),
               "-i", "-", "-vf", "scale=out_color_matrix=bt709:out_range=tv", "-c:v", "libx264", "-crf", "14", "-pix_fmt", "yuv420p", "-colorspace", "bt709",
               "-color_primaries", "bt709", "-color_trc", "bt709", "-color_range", "tv", "-movflags", "+faststart", str(path)]
    held = images[:-1] + [images[-1]] * (hold_seconds * FPS)
    with subprocess.Popen(command, stdin=subprocess.PIPE) as encoder:
        for image in held:
            encoder.stdin.write(image.tobytes())
    if encoder.returncode:
        sys.exit(f"ffmpeg failed with exit code {encoder.returncode}")


def main():
    out_dir, data = Path(sys.argv[1]), load_schedule()
    if "--stills" in sys.argv:
        times = [(p["start"] + p["end"]) / 2 for p in data["phases"] if p["label"] != "gradient"] + [sum(data["idle"]) / 2, data["total"]]
        for t in sorted(times):
            chip_image((data, t, 0.3)).save(out_dir / f"still_{t:05.1f}ms.png")
        return

    timeline = draw_timeline(data)
    stem = out_dir / "iteration_timeline_20261224"
    timeline.savefig(f"{stem}.png", dpi=200)
    timeline.savefig(f"{stem}.pdf")

    playing = data["loop_seconds"] * FPS
    frames = [(data, data["total"] * i / playing, i / FPS) for i in range(playing)] + [(data, data["total"], data["loop_seconds"])]
    with Pool(6) as pool:
        images = pool.map(chip_image, frames, chunksize=8)
    write_mp4(images, data["hold_seconds"], out_dir / "iteration_chip_map_20261224.mp4")
    # One palette for every frame, built from frames that hold all the colours, so nothing flickers. Meow.
    samples = [images[int(playing * f)] for f in (0.05, 0.2, 0.305, 0.4, 0.6, 0.98)]
    strip = Image.new("RGB", (W, H * len(samples)))
    for i, image in enumerate(samples):
        strip.paste(image, (0, i * H))
    palette = strip.quantize(255, method=Image.Quantize.MEDIANCUT)
    indexed = [image.quantize(palette=palette, dither=Image.Dither.NONE) for image in images]
    # Pillow matches white to an entry at (252, 252, 252); make that entry white again. Meow.
    background, colors = indexed[0].getpixel((0, 0)), indexed[0].getpalette()
    colors[3 * background:3 * background + 3] = [255, 255, 255]
    for image in indexed:
        image.putpalette(colors)
    durations = [1000 // FPS] * playing + [data["hold_seconds"] * 1000]
    indexed[0].save(out_dir / "iteration_chip_map_20261224.gif", save_all=True, append_images=indexed[1:], duration=durations, loop=0, optimize=False)


if __name__ == "__main__":
    main()
