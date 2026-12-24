#!/usr/bin/env python3
"""wa_fixed_quality.py -- #45: the accuracy and placement-quality side of a fixed-point WA gradient
(wa_fixed.cpp), against the device-arithmetic float golden. REPORT_45_wa_fixed_quality_20261110.md.

    wa_fixed_quality.py widths  [--every N] [--jobs J] [--threads T] suite/name ...
    wa_fixed_quality.py quality [--configs a,b] [--noise K] [--jobs J] [--threads T] suite/name ...
    wa_fixed_quality.py summary <work_dir>
    wa_fixed_quality.py dse <name>=<DSE dir> ...     quality table from dse.py sweeps (one per config,
                                                     each sweeping init_gamma); the first is the reference

Every run is the D6 config (d6_config.py) at grid 1024 (Mark: one hardware grid for every design;
the row cap can still lower it, final.txt says what ran) with the device-arithmetic switches of
sum_order_drift.py's "pl+Bprime+fixed+mul+sep+axis" (the golden C1's CU is checked against).

  widths   one float run per design in wa_arith = "compare": every N iterations the float gradient, a
           double reference and the fixed model at each of WIDTH_SETS, on the same positions
           (wa_fixed_compare.csv, wa_fixed_headroom.csv).
  quality  per design and per config (float and the fixed CONFIGS), the base run plus K init_gamma
           perturbations x(1 + k 1.2e-7), k = +-1.., about 1 ULP of 4.0 each: iterations, final masked
           and exact HPWL, overflow, and the written DEF for legal-vs-legal (lgdp.py).
  summary  the tables, from a work dir.

Work dirs: <repo>/results/wa_fixed_quality/<mode>/ (gitignored). This is a measurement, not a test. Meow.
"""
import argparse
import concurrent.futures as futures
import csv
import os
import re
import statistics
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]
PLACE = HERE.parent / "build" / "sw_flat_place"
WORK = REPO / "results" / "wa_fixed_quality"
sys.path.insert(0, str(HERE))
import d6_config  # noqa: E402
from sum_order_drift import VARIANTS  # noqa: E402

GRID = 1024
GOLDEN = VARIANTS["pl+Bprime+fixed+mul+sep+axis"]
ULP_REL = 1.2e-7   # one float ULP of 4.0 (the default init_gamma) is 2^-21 / 4 = 1.19e-7 relative

# Width sets the widths mode measures (wa_fixed.cpp WaWidths keys). "e26" is all 26-bit value words. Meow.
def ws(name, **keys):
    return ",".join([f"name={name}"] + [f"{k}={v}" for k, v in keys.items()])
E26 = dict(exp_frac=26, sum_frac=26, mul_frac=26, recip_bits=26)
WIDTH_SETS = [
    ws("e20", exp_frac=20, sum_frac=20, mul_frac=20, recip_bits=20),
    ws("e22", exp_frac=22, sum_frac=22, mul_frac=22, recip_bits=22),
    ws("e24", exp_frac=24, sum_frac=24, mul_frac=24, recip_bits=24),
    ws("e26", **E26),
    ws("e28", exp_frac=28, sum_frac=28, mul_frac=28, recip_bits=28),
    ws("e32", exp_frac=32, sum_frac=32, mul_frac=32, recip_bits=32, idx_frac=24, gamma_bits=32, pos_bits=32),
    # the a*x product on a DSP58 (27 x 24 signed): Meow.
    ws("e24_ax24", exp_frac=24, sum_frac=24, mul_frac=24, recip_bits=24, ax_a_bits=24),      # a cut to the 24-bit port
    ws("e26_ax24", **E26, ax_a_bits=24),                                                    # 26 truncated to 24
    ws("e26_ax27x24", **E26, ax_a_bits=27, ax_x_bits=24),                                   # a on the 27 port, x cut to 24
    # (e26 itself is "26 split": the full product, two DSPs.) Meow.
    # the combiner's reciprocal: Meow.
    ws("e26_r24", **{**E26, "recip_bits": 24}),
    ws("e26_r20", **{**E26, "recip_bits": 20}),
    ws("e26_newton8", **E26, recip="newton", recip_table_bits=8),
    ws("e26_newton10", **E26, recip="newton", recip_table_bits=10),
    ws("e26_newton12", **E26, recip="newton", recip_table_bits=12),
    ws("e26_rfloat", **{**E26, "recip_bits": 24}, recip="float"),
    # the final multiplies, the sums and the exp words one at a time around e26: Meow.
    ws("e26_mul24", **{**E26, "mul_frac": 24}),
    ws("e26_mul22", **{**E26, "mul_frac": 22}),
    ws("e26_sum24", **{**E26, "sum_frac": 24}),
    ws("e26_exp24", **{**E26, "exp_frac": 24}),
    ws("e26_exp22", **{**E26, "exp_frac": 22}),
    # index, gamma scalar, position and offset words: Meow.
    ws("e26_idx12", **E26, idx_frac=12),
    ws("e26_idx20", **E26, idx_frac=20),
    ws("e26_g18", **E26, gamma_bits=18),
    ws("e26_pos24", **E26, pos_bits=24),
    ws("e26_pos30", **E26, pos_bits=30),
    ws("e26_off0", **E26, off_frac=0),
]

# Round 2, around the gamma frame: x and d wide in fabric (pos_bits 32), d saturated at the table's end
# into the 27-bit port (d_bits), a on the 27 port and t on the 24 port of one DSP58 for a*t, then each
# word narrowed in turn. Meow.
def g(name, bits, **keys):
    base = dict(exp_frac=bits, sum_frac=bits, mul_frac=bits, recip_bits=bits, ax_a_bits=27, ax_x_bits=24,
                pos_bits=32, d_bits=27, idx_frac=20, frame="gamma")
    return ws(name, **{**base, **keys})
WIDTH_SETS_2 = [
    ws("g26_dsp", **E26, ax_a_bits=27, ax_x_bits=24, frame="gamma"),   # round 1's, x at 27 bits
    g("g26_p32_i16", 26, idx_frac=16),
    g("g26_p32_i18", 26, idx_frac=18),
    g("g26_p32", 26),
    g("g24_p32", 24),
    g("g22_p32", 22),
    g("g20_p32", 20),
    g("g18_p32", 18),
    g("g24_p32_newton10", 24, recip="newton", recip_table_bits=10),
    g("g24_p32_newton12", 24, recip="newton", recip_table_bits=12),
    g("g24_p32_rfloat", 24, recip="float"),
    g("g24_p32_r20", 24, recip_bits=20),
    g("g24_p32_mul20", 24, mul_frac=20),
    g("g24_p32_mul22", 24, mul_frac=22),
    g("g24_p32_exp20", 24, exp_frac=20),
    g("g24_p32_sum20", 24, sum_frac=20),
    g("g24_p32_d24", 24, d_bits=24),
    g("g24_p32_g18", 24, gamma_bits=18),
    g("g24_p32_off0", 24, off_frac=0),
    g("g24_p28", 24, pos_bits=28),
    g("g24_p27", 24, pos_bits=27),
    g("g22_p32_newton10", 22, recip="newton", recip_table_bits=10),
]

# The width set this study recommends: what C1 implements and test/wa_fixed_check.sh holds. Meow.
RECOMMENDED = ("name=R24,frame=gamma,exp_frac=24,sum_frac=24,mul_frac=24,recip_bits=24,recip=newton,recip_table_bits=10,"
               "ax_a_bits=27,ax_x_bits=24,pos_bits=32,d_bits=27,idx_frac=20")
CHEAP = RECOMMENDED.replace("name=R24", "name=R22").replace("=24,", "=22,").replace("ax_x_bits=22", "ax_x_bits=24")
# R24 with each slot's gradient saturated in a 36-bit word: the CU's slot arrays then pack two words per URAM row
# (REPORT_45_cu_r24_20261112.md section 5). Not the registered R24 (an open question for Mark). Meow.
R24N36 = RECOMMENDED.replace("name=R24,", "name=R24n36,") + ",node_bits=36"
R24N32 = RECOMMENDED.replace("name=R24,", "name=R24n32,") + ",node_bits=32"   # the U55C's (PL_SLOT_BITS=32). Meow.

# The fixed configurations the quality mode runs beside float (chosen from the widths tables). Meow.
CONFIGS = {
    "float": {},
    "e24": {"wa_arith": "fixed", "wa_widths": "name=e24"},
    "e26": {"wa_arith": "fixed", "wa_widths": "name=e26," + ",".join(f"{k}={v}" for k, v in E26.items())},
}


def config_text(design, results_dir, extra, gamma_scale=1.0, max_iterations=None, grid=GRID):
    """The D6 config at grid 1024 plus GOLDEN, extra [sw_flat] keys, and init_gamma scaled."""
    tmp = Path(results_dir) / "d6.toml"
    tmp.parent.mkdir(parents=True, exist_ok=True)
    sys.argv = ["d6_config.py", design, str(results_dir), str(tmp)]
    d6_config.main()
    text = tmp.read_text()
    if grid:
        text = d6_config.set_key(text, "params", "bins_per_row", grid)
    if max_iterations:
        text = d6_config.set_key(text, "params", "convergence_max_iterations", max_iterations)
    if gamma_scale != 1.0:
        value = float(re.search(r"^init_gamma\s*=\s*([0-9.eE+-]+)", text, re.M).group(1))
        text = re.sub(r"^init_gamma\s*=.*$", f"init_gamma = {value * gamma_scale!r}", text, count=1, flags=re.M)
    lines = []
    for key, value in {**GOLDEN, **extra}.items():
        if isinstance(value, list):
            lines.append(f"{key} = [" + ", ".join(f'"{v}"' for v in value) + "]")
        elif isinstance(value, int):
            lines.append(f"{key} = {value}")
        else:
            lines.append(f'{key} = "{value}"')
    return text + "\n[sw_flat]\n" + "\n".join(lines) + "\n"


def run(design, out_dir, text, threads):
    out_dir = Path(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "config.toml").write_text(text)
    env = dict(os.environ, OMP_NUM_THREADS=str(threads))
    with open(out_dir / "stdout.txt", "w") as log:
        code = subprocess.run([str(PLACE), str(out_dir / "config.toml"), str(out_dir)], stdout=log, stderr=log, env=env).returncode
    return design, out_dir.name, code


def final(out_dir):
    path = Path(out_dir) / "final.txt"
    if not path.exists():
        return None
    values = {}
    for line in path.read_text().splitlines():
        parts = line.split()
        if len(parts) >= 2:
            values[parts[0]] = parts[1]
    return values


def widths_mode(args):
    jobs = []
    with futures.ThreadPoolExecutor(args.jobs) as pool:
        for design in args.designs:
            out = WORK / "widths" / design.replace("/", "_")
            sets = WIDTH_SETS_2 if args.sets == 2 else WIDTH_SETS
            out = WORK / ("widths" if args.sets == 1 else f"widths{args.sets}") / design.replace("/", "_")
            text = config_text(design, out, {"wa_arith": "compare", "wa_compare": sets, "wa_compare_every": args.every},
                               max_iterations=args.max_iterations)
            jobs.append(pool.submit(run, design, out, text, args.threads))
        for job in futures.as_completed(jobs):
            design, _, code = job.result()
            print(f"{design}: exit {code}", flush=True)


def quality_mode(args):
    names = args.configs.split(",")
    perturb = [k for i in range(1, args.noise // 2 + 2) for k in (-i, i)][:args.noise]
    jobs = []
    with futures.ThreadPoolExecutor(args.jobs) as pool:
        for design in args.designs:
            for name in names:
                for k in [0] + perturb:
                    out = WORK / "quality" / design.replace("/", "_") / f"{name}_k{k:+d}"
                    if (out / "final.txt").exists():
                        continue
                    text = config_text(design, out, CONFIGS[name], gamma_scale=1 + k * ULP_REL)
                    jobs.append(pool.submit(run, design, out, text, args.threads))
        for job in futures.as_completed(jobs):
            design, label, code = job.result()
            print(f"{design} {label}: exit {code}", flush=True)
            # Keep the DEF (lgdp needs it); drop nothing else: the runs write no position dumps. Meow.


def summary_mode(args):
    root = Path(args.work_dir)
    for widths in sorted(root.glob("widths*")) if not root.name.startswith("widths") else [root]:
        summarize_widths(widths)
    if (root / "quality").exists() or root.name == "quality":
        summarize_quality(root if root.name == "quality" else root / "quality")


def summarize_widths(root):
    for design_dir in sorted(p for p in root.iterdir() if (p / "wa_fixed_compare.csv").exists()):
        rows = list(csv.DictReader(open(design_dir / "wa_fixed_compare.csv")))
        iterations = sorted({int(r["iteration"]) for r in rows})
        cut = max(1, len(iterations) // 4)
        early, late = set(iterations[:cut]), set(iterations[-cut:])
        print(f"\n### {design_dir.name}: {len(iterations)} samples, iterations {iterations[0]}..{iterations[-1]}")
        print("| arith | P | early rel_rms med | early max_err | late rel_rms med | late max_err | x float (late med) |")
        print("|---|---|---|---|---|---|---|")
        by_arith = {}
        for r in rows:
            by_arith.setdefault(r["arith"], []).append(r)
        def stats(rs, phase):
            sel = [r for r in rs if int(r["iteration"]) in phase]
            rel = [max(float(r["rel_rms_x"]), float(r["rel_rms_y"])) for r in sel]
            mx = [max(float(r["max_err_x"]), float(r["max_err_y"])) for r in sel]
            return statistics.median(rel), max(mx)
        float_late = stats(by_arith["float"], late)[0]
        for arith, rs in by_arith.items():
            e_rel, e_max = stats(rs, early)
            l_rel, l_max = stats(rs, late)
            print(f"| {arith} | {rs[0]['pos_frac']} | {e_rel:.2e} | {e_max:.2e} | {l_rel:.2e} | {l_max:.2e} | {l_rel / float_late:.2f} |")


def summarize_quality(root):
    print("| design | config | runs | iterations | final masked HPWL (base) | band vs float base | exact HPWL | overflow |")
    print("|---|---|---|---|---|---|---|---|")
    for design_dir in sorted(p for p in root.iterdir() if p.is_dir()):
        results = {}
        for run_dir in sorted(design_dir.iterdir()):
            f = final(run_dir)
            if f:
                name, k = run_dir.name.rsplit("_k", 1)
                results.setdefault(name, {})[int(k)] = f
        if "float" not in results or 0 not in results["float"]:
            continue
        ref = float(results["float"][0]["final_hpwl"])
        for name, runs in results.items():
            hpwl = [float(r["final_hpwl"]) / ref - 1 for r in runs.values()]
            its = [int(r["iterations"]) for r in runs.values()]
            base = runs.get(0)
            print(f"| {design_dir.name} | {name} | {len(runs)} | {min(its)}..{max(its)} | "
                  f"{float(base['final_hpwl']) if base else float('nan'):.6e} | {100 * min(hpwl):+.3f}..{100 * max(hpwl):+.3f}% | "
                  f"{float(base['final_hpwl_exact']) if base else float('nan'):.6e} | {base['final_overflow'] if base else '-'} |")


def dse_mode(args):
    """Per design and config: GP (masked, best) and post-DP HPWL over the init_gamma runs, as % of the
    reference config's base run (init_gamma = 4), and the DP ratio vs XPlace. Meow."""
    tables = {}
    for spec in args.designs:
        name, path = spec.split("=", 1)
        rows = list(csv.DictReader(open(Path(path) / "dse_results.csv")))
        tables[name] = rows
    ref_name = next(iter(tables))
    def num(row, key):
        try:
            return float(row[key])
        except (KeyError, ValueError, TypeError):
            return None
    print("| design | config | runs | iterations | GP HPWL band vs ref base | post-DP band vs ref base | DP ratio vs XPlace (median, range) | exact overflow (median) | stops |")
    print("|---|---|---|---|---|---|---|---|---|")
    designs = sorted({(r["Suite"], r["Design"]) for r in tables[ref_name]})
    for suite, design in designs:
        ref_rows = [r for r in tables[ref_name] if (r["Suite"], r["Design"]) == (suite, design)]
        base = next((r for r in ref_rows if abs(float(r.get("init_gamma", 4)) - 4.0) < 1e-12), ref_rows[0])
        gp0, dp0 = num(base, "Best GP HPWL"), num(base, "Our DP HPWL")
        for name, rows in tables.items():
            mine = [r for r in rows if (r["Suite"], r["Design"]) == (suite, design)]
            if not mine:
                continue
            gp = [100 * (num(r, "Best GP HPWL") / gp0 - 1) for r in mine if num(r, "Best GP HPWL")]
            dp = [100 * (num(r, "Our DP HPWL") / dp0 - 1) for r in mine if num(r, "Our DP HPWL") and dp0]
            ratio = sorted(num(r, "DP Ratio") for r in mine if num(r, "DP Ratio"))
            ovf = sorted(num(r, "Our Exact OVFW") for r in mine if num(r, "Our Exact OVFW") is not None)
            its = [int(r["Iters"]) for r in mine]
            stops = ",".join(sorted({r.get("Stop Reason", "?") for r in mine}))
            band = lambda v: f"{min(v):+.3f}..{max(v):+.3f}%" if v else "-"
            rat = f"{statistics.median(ratio):.4f} ({ratio[0]:.4f}..{ratio[-1]:.4f})" if ratio else "-"
            print(f"| {suite}/{design} | {name} | {len(mine)} | {min(its)}..{max(its)} | {band(gp)} | {band(dp)} | {rat} | "
                  f"{statistics.median(ovf):.4f} | {stops} |" if ovf else
                  f"| {suite}/{design} | {name} | {len(mine)} | {min(its)}..{max(its)} | {band(gp)} | {band(dp)} | {rat} | - | {stops} |")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("mode", choices=["widths", "quality", "summary", "dse"])
    ap.add_argument("designs", nargs="*")
    ap.add_argument("--every", type=int, default=25)
    ap.add_argument("--sets", type=int, default=1, help="widths: 1 = WIDTH_SETS, 2 = WIDTH_SETS_2")
    ap.add_argument("--max-iterations", type=int, default=None)
    ap.add_argument("--configs", default="float,e24,e26")
    ap.add_argument("--noise", type=int, default=4)
    ap.add_argument("--jobs", type=int, default=2)
    ap.add_argument("--threads", type=int, default=2)
    args = ap.parse_args()
    if args.mode == "summary":
        args.work_dir = args.designs[0] if args.designs else str(WORK)
        summary_mode(args)
    elif args.mode == "dse":
        dse_mode(args)
    elif args.mode == "widths":
        widths_mode(args)
    else:
        quality_mode(args)


if __name__ == "__main__":
    main()
