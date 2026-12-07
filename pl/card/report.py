#!/usr/bin/env python3
"""report.py <design>=<hw dir>,<AIE reports dir>,<runs dir> ... -- resources, runtime and energy per field solve,
one column per design. `make report` passes the paths (the kit itself on the cluster, its fetched mirror elsewhere).

Resources: the routed kernel utilization (kernels only, platform excluded), DSP from the full-device report, AIE tiles
from the AIE compiler's mapping report. Runtime and energy: the newest run's [bench] line (host/sw_flat/test/
card_bench.hpp) and its power.txt samples (pl/card/run.sh), averaged over the loop and idle windows the [bench] line
names. Meow."""
import re
import statistics
import sys
from pathlib import Path


def read(path):
    return path.read_text(errors="replace") if path.is_file() else None


def resources(hw_dir, aie_reports):
    found = {}
    kernel_util = read(hw_dir / "reports/link/imp/impl_1_kernel_util_routed.rpt")
    if kernel_util:
        header = re.search(r"^\|\s*Name\s*\|(.*)\|\s*$", kernel_util, re.M).group(1).split("|")
        used = re.search(r"^\|\s*Used Resources\s*\|(.*)\|\s*$", kernel_util, re.M).group(1).split("|")
        for name, cell in zip(header, used):
            found[name.strip()] = cell.split("[")[0].strip()
    full_util = read(hw_dir / "reports/link/imp/impl_1_full_util_routed.rpt")
    if full_util:
        found["DSP"] = re.search(r"^\|\s*DSP Slices\s*\|\s*(\d+)", full_util, re.M).group(1)
    mapping = next(aie_reports.glob("*_mapping_analysis_report.txt"), None) if aie_reports.is_dir() else None
    if mapping:
        text = mapping.read_text(errors="replace")
        found["AIE cores"] = str(len(set(re.findall(r"CR\((\d+),(\d+)\)", text))))
        tiles = set(re.findall(r"(?:CR|MG)\((\d+),(\d+)\)", text))
        found["AIE tiles"] = str(len(tiles))
    return found


def bench(runs_dir):
    runs = sorted(p for p in runs_dir.glob("*/") if (p / "run.log").is_file()) if runs_dir.is_dir() else []
    if not runs:
        return None, "no runs"
    run = runs[-1]
    log = (run / "run.log").read_text(errors="replace")
    verdict = re.search(r"^(PASS|FAIL)\b", log, re.M)
    result = {"run": run.name, "verdict": verdict.group(1) if verdict else "no verdict"}
    line = re.search(r"\[bench\] launches (\d+), kernel ms median ([\d.]+) min ([\d.]+) max ([\d.]+), copy ms to card "
                     r"([\d.]+) from card ([\d.]+), loop epoch_ms (\d+) (\d+), idle epoch_ms (\d+) (\d+)", log)
    if not line:
        return result, "no [bench] line (run with LOOP_S > 0)"
    values = line.groups()
    result.update(launches=int(values[0]), median_ms=float(values[1]), min_ms=float(values[2]),
                  max_ms=float(values[3]), copy_to_ms=float(values[4]), copy_from_ms=float(values[5]))
    loop_window, idle_window = (int(values[6]), int(values[7])), (int(values[8]), int(values[9]))

    samples = []
    for row in (read(run / "power.txt") or "").splitlines():
        stamp, _, text = row.partition("|")
        if not stamp.isdigit():
            continue
        # The board's 12 V inputs (PCIe slot + two aux connectors), V x A: XRT 2.18's "Power" line on the VCK5000 is
        # whole watts only. Falls back to that line ("Max Power" is the limit, not a reading). Meow.
        rails = re.findall(r"\|12v\w*\s*\|\|\s*([\d.]+)\s*V\s*\|\|\s*([\d.]+)\s*A", text)
        bare = re.search(r"(?:^|;)\s*Power\s*:\s*([\d.]+)", text)
        if rails:
            samples.append((int(stamp), sum(float(volts) * float(amps) for volts, amps in rails)))
        elif bare:
            samples.append((int(stamp), float(bare.group(1))))
    if not samples:
        return result, f"no power samples parsed; see {run / 'power_examine.txt'}"

    def mean_in(window):
        inside = [watts for stamp, watts in samples if window[0] <= stamp <= window[1]]
        return (statistics.mean(inside), len(inside)) if inside else (None, 0)

    result["loop_w"], result["loop_samples"] = mean_in(loop_window)
    result["idle_w"], result["idle_samples"] = mean_in(idle_window)
    return result, None


def main():
    designs = []
    for arg in sys.argv[1:]:
        name, _, paths = arg.partition("=")
        hw_dir, aie_reports, runs_dir = (Path(p) for p in paths.split(","))
        found = resources(hw_dir, aie_reports)
        run, problem = bench(runs_dir)
        designs.append((name, found, run or {}, problem))

    rows = []
    for key in ["LUT", "REG", "LUTAsMem", "BRAM", "URAM", "DSP", "AIE cores", "AIE tiles"]:
        rows.append((key, [found.get(key, "-") for _, found, _, _ in designs]))

    def cell(run, fmt, *keys):
        values = [run.get(k) for k in keys]
        return fmt.format(*values) if all(v is not None for v in values) else "-"

    rows.append(("", ["" for _ in designs]))
    rows.append(("run", [run.get("run", "-") + " " + run.get("verdict", "") for _, _, run, _ in designs]))
    rows.append(("launches", [cell(run, "{}", "launches") for _, _, run, _ in designs]))
    rows.append(("kernel ms (median)", [cell(run, "{:.3f}", "median_ms") for _, _, run, _ in designs]))
    rows.append(("kernel ms (min..max)", [cell(run, "{:.3f}..{:.3f}", "min_ms", "max_ms") for _, _, run, _ in designs]))
    rows.append(("copy ms to / from card", [cell(run, "{:.3f} / {:.3f}", "copy_to_ms", "copy_from_ms")
                                            for _, _, run, _ in designs]))
    rows.append(("card W looping (samples)", [cell(run, "{:.2f} ({})", "loop_w", "loop_samples") for _, _, run, _ in designs]))
    rows.append(("card W idle (samples)", [cell(run, "{:.2f} ({})", "idle_w", "idle_samples") for _, _, run, _ in designs]))
    energy, dynamic = [], []
    for _, _, run, _ in designs:
        if run.get("loop_w") is not None and "median_ms" in run:
            energy.append(f"{run['loop_w'] * run['median_ms']:.2f}")
            dynamic.append(f"{(run['loop_w'] - run['idle_w']) * run['median_ms']:.2f}" if run.get("idle_w") else "-")
        else:
            energy.append("-")
            dynamic.append("-")
    rows.append(("mJ per solve (card total)", energy))
    rows.append(("mJ per solve (above idle)", dynamic))

    names = [name for name, _, _, _ in designs]
    width = [max(len(r[0]) for r in rows)] + [max(len(n), *(len(r[1][i]) for r in rows)) for i, n in enumerate(names)]
    print("  ".join(t.ljust(w) for t, w in zip([""] + names, width)))
    for label, cells in rows:
        print("  ".join(t.ljust(w) for t, w in zip([label] + cells, width)))
    print("\nkernel ms: start to done on the host clock, data already on the card. Energy: mean card power over the "
          "launch loop x median kernel ms; 'above idle' subtracts the idle window (xclbin loaded, nothing launched).")
    for name, _, _, problem in designs:
        if problem:
            print(f"[info] {name}: {problem}")


if __name__ == "__main__":
    main()
