"""Cell density, total density map and electric field of bigblue4 from a sw_only position dump, for the storyboards.
A SOFTWARE run: the card's own cell positions were not saved. Meow.

usage: software_picture.py <sw_only run dir> <iteration> <out.npz>
"""
import json
import sys
from pathlib import Path

import numpy as np
from scipy.fft import dctn, idctn

BINS = 1024
MOVABLE_CELL, FIXED, FILLER = 0, 2, 4


def main():
    run_dir, iteration, out_path = Path(sys.argv[1]), int(sys.argv[2]), sys.argv[3]
    dump = run_dir / "coord_dump"
    manifest = json.loads((dump / "manifest.json").read_text())
    gen = manifest["generations"][0]
    record = np.dtype([(f.split()[1], "<" + f.split()[0] if f[0] == "f" else f.split()[0]) for f in manifest["static_record"]])
    nodes = np.fromfile(dump / f"nodes_gen{gen['id']}.bin", dtype=record)

    num_moving, frame = gen["frame_nodes"], gen["frame_iters"].index(iteration)
    raw = np.fromfile(dump / f"frames_gen{gen['id']}.bin", dtype="<u2", count=2 * num_moving, offset=frame * 4 * num_moving)
    raw = raw.reshape(-1, 2).astype(np.float64)
    quant, die = manifest["quant"], manifest["die"]
    x = quant["x0"] + raw[:, 0] * quant["w"] / quant["max"]
    y = quant["y0"] + raw[:, 1] * quant["h"] / quant["max"]
    moving = nodes[:num_moving]
    bin_w, bin_h = die["w"] / BINS, die["h"] / BINS

    def area_map(mask):
        col = ((x[mask] - die["x0"]) / bin_w).astype(int).clip(0, BINS - 1)
        row = ((y[mask] - die["y0"]) / bin_h).astype(int).clip(0, BINS - 1)
        area = moving["w"][mask] * moving["h"][mask]
        return np.bincount(col * BINS + row, area, BINS * BINS).reshape(BINS, BINS) / (bin_w * bin_h)

    fillers = moving["kind"] == FILLER
    cells = area_map(~fillers)

    fixed = np.zeros((BINS, BINS))
    for node in nodes[num_moving:]:
        c0, c1 = (np.array([node["x"], node["x"] + node["w"]]) - die["x0"]) / bin_w
        r0, r1 = (np.array([node["y"], node["y"] + node["h"]]) - die["y0"]) / bin_h
        fixed[max(int(round(c0)), 0):max(int(round(c1)), 0), max(int(round(r0)), 0):max(int(round(r1)), 0)] = 1.0

    rho = cells + area_map(fillers) + fixed
    freq = np.pi * np.arange(BINS) / BINS
    k_sq = freq[:, None] ** 2 + freq[None, :] ** 2
    k_sq[0, 0] = 1.0
    spectrum = dctn(rho - rho.mean(), norm="ortho") / k_sq
    spectrum[0, 0] = 0.0
    potential = idctn(spectrum, norm="ortho")
    field_x, field_y = (-g for g in np.gradient(potential))

    half = lambda m: m.reshape(BINS // 2, 2, BINS // 2, 2).mean(axis=(1, 3)).astype(np.float32)
    np.savez_compressed(out_path, cells=half(cells), fixed=half(fixed), rho=half(rho), field_x=half(field_x),
                        field_y=half(field_y), iteration=iteration)
    print("kinds", np.unique(nodes["kind"], return_counts=True), "| cells max %.2f, rho max %.2f" % (cells.max(), rho.max()))


main()
