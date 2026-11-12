#!/usr/bin/env python3
"""vivado_table.py -- post_syn.tcl's reports (Vivado OOC synthesis of each variant's HLS IP), one row per
variant: LUT, FF, CARRY8, DSP, worst slack at 3.33 ns, per-stage LUT/DSP from the hierarchical report, and
how the DSP slices are configured (dsp_cells.tsv: slices that take a PCIN cascade, i.e. the 2nd+ slice of a
split multiply; pre-adder use; the C port in use, i.e. a post-add folded into the slice).

    vivado_table.py <dir with <variant>/util.rpt ...>     Meow.
"""
import csv
import os
import re
import sys

root = sys.argv[1]
def util(path, name):
    m = re.search(rf"^\|\s*{re.escape(name)}\s*\|\s*([\d.]+)", open(path).read(), re.M)
    return m.group(1) if m else "?"

def wns(path):
    text = open(path).read()
    m = re.search(r"WNS\(ns\).*\n.*\n\s*(-?[\d.]+|NA)", text)
    return m.group(1) if m else "?"

def stage_rows(path):
    rows = {}
    for line in open(path):
        cells = [c.strip() for c in line.split("|")[1:-1]]
        if len(cells) < 10:
            continue
        name = cells[0]
        for stage in ("hpwl_CU", "wa_sums", "wa_gradient", "stage_a_fixed", "stage_b_fixed", "stage_c_fixed"):
            if name.startswith(stage) and "Pipeline" not in name and stage not in rows:
                header = rows.setdefault("_hdr", None)
                rows[stage] = cells
    return rows

print("| variant | LUT | FF | CARRY8 | DSP | WNS @3.33 | DSP slices with cascade in | with pre-adder | C port used |")
print("|---|---|---|---|---|---|---|---|---|")
for variant in ("flt", "fx24", "fx26t", "fx26", "fx26s", "fx32", "r24", "r22"):
    d = os.path.join(root, variant)
    if not os.path.exists(f"{d}/util.rpt"):
        continue
    u = f"{d}/util.rpt"
    cascade = preadd = cport = 0
    if os.path.exists(f"{d}/dsp_cells.tsv"):
        for row in csv.DictReader(open(f"{d}/dsp_cells.tsv"), delimiter="\t"):
            cascade += row["cascade_in"] not in ("0", "")
            preadd += row["AMULTSEL"] == "AD"
            cport += row["C_used"] == "1"
    t = f"{d}/timing.rpt"
    print(f"| {variant} | {util(u, 'CLB LUTs*')} | {util(u, 'Registers')} | {util(u, 'CARRY8')} | {util(u, 'DSP Slices')} | "
          f"{wns(t) if os.path.exists(t) else '?'} | {cascade} | {preadd} | {cport} |")
