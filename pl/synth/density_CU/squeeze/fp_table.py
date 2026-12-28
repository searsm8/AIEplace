#!/usr/bin/env python3
"""fp_table.py <fp_*.txt>: footprint.tcl's output folded to one table per site kind, with the clock regions as a grid
(X across, Y down from the top), each cell `kernel-used / available`. Columns that are not one of the kernels (HD
partition pins, interconnect) are summed into `other`. Meow."""
import sys
from collections import defaultdict

KERNELS = ("density_CU_top_1", "update_CU_1", "placer_pl_1", "hpwl_gradient_pl_1", "efield_CU_top_1",
           "efield_aie_CU_top_1", "hpwl_gradient_aie_CU_top_1")
SHORT = {"density_CU_top_1": "den", "update_CU_1": "upd", "placer_pl_1": "upd", "hpwl_gradient_pl_1": "grd", "efield_CU_top_1": "efd",
         "efield_aie_CU_top_1": "fmv", "hpwl_gradient_aie_CU_top_1": "wam", "other": "oth"}

lines = open(sys.argv[1]).read().splitlines()
names = lines[1].split()[4:]
avail = {}
used = defaultdict(lambda: defaultdict(int))
for line in lines[2:]:
    f = line.split()
    region, kind, have = f[0], f[1], int(f[2])
    avail[region, kind] = have
    for name, n in zip(names, map(int, f[3:])):
        used[region, kind][name if name in KERNELS else "other"] += n
present = [k for k in KERNELS + ("other",) if any(used[key][k] for key in used)]
xs = sorted({int(r[1:].split("Y")[0]) for r, _ in avail})
ys = sorted({int(r.split("Y")[1]) for r, _ in avail}, reverse=True)
print(sys.argv[1], " kernels:", ", ".join(f"{SHORT[k]}={k}" for k in present))
for kind in ("SLICE", "DSP", "RAMB36", "URAM"):
    print(f"\n== {kind}: per region, avail, then used per kernel")
    for y in ys:
        cells = []
        for x in xs:
            key = (f"X{x}Y{y}", kind)
            if key not in avail:
                cells.append(f"X{x}Y{y} -".ljust(34)); continue
            use = " ".join(f"{SHORT[k]}{used[key][k]}" for k in present if used[key][k])
            cells.append(f"X{x}Y{y} {avail[key]}: {use}".ljust(34))
        print(" | ".join(cells))
    print("totals:", {SHORT[k]: sum(used[key][k] for key in used if key[1] == kind) for k in present},
          "avail", sum(v for (r, kd), v in avail.items() if kd == kind))
