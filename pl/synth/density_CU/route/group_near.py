#!/usr/bin/env python3
"""group_near.py <near.csv> [filter] [top_n]: group near-critical endpoints (classify_paths.tcl rows) by
(start, end) with instance numbers and bank indices folded, so one row stands for one structure. Prints
endpoint count, worst slack, median levels and route fraction. A substring filter keeps rows whose start or end
contains it (e.g. hpwl_gradient_CU). Meow."""
import csv, re, sys, statistics
from collections import defaultdict

def fold(cell):
    cell = re.sub(r"^top_i/ulp/[^/]+/inst/", "", cell)
    cell = re.sub(r"_fu_\d+", "", cell)
    cell = re.sub(r"_U\d*\b", "_U", cell)
    cell = re.sub(r"\d+", "#", cell)
    # keep the deepest 3 levels: enough to name the structure
    parts = cell.split("/")
    return "/".join(parts[-3:])

path = sys.argv[1]
flt = sys.argv[2] if len(sys.argv) > 2 else ""
top_n = int(sys.argv[3]) if len(sys.argv) > 3 else 40
groups = defaultdict(list)
rows = 0
for r in csv.DictReader(open(path)):
    if flt and flt not in r["start"] and flt not in r["end"]:
        continue
    rows += 1
    groups[(fold(r["start"]), fold(r["end"]))].append((float(r["slack"]), int(r["levels"]), float(r["route_frac"])))
print(f"{rows} endpoints, {len(groups)} groups")
for (s, e), v in sorted(groups.items(), key=lambda kv: -len(kv[1]))[:top_n]:
    print(f"{len(v):6d} {min(x[0] for x in v):+.3f} lv{statistics.median(x[1] for x in v):.0f} "
          f"rt{statistics.median(x[2] for x in v):.2f}  {s}  ->  {e}")
