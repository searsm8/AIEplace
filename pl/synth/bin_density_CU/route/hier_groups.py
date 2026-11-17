#!/usr/bin/env python3
"""hier_groups.py <worst.txt.hier>: fold analyze.tcl's routed utilization-by-hierarchy of bin_density_CU_top into
its structures (producers, bank-column units, the bank FIFOs, drain_banks, the reader, ...), so builds compare by structure, not
by HLS instance number. Only leaf rows and "(self)" rows are summed, so every cell counts once. Meow."""
import re
import sys

GROUPS = [   # first match on the instance path wins
    ("producers",                  r"/produce(_\d+)?_U0(/|$)"),
    ("bank-column units",          r"/deposit_unit\w*_U\d+(/|$)"),
    ("cell chain FIFOs",           r"/cell_FIFO_\d+_\d+_U(/|$)"),
    ("bank FIFOs",                 r"/bank_FIFO(_\d+)+_U(/|$)"),
    ("drain_banks",                r"/drain_banks_U0(/|$)"),
    ("gather_columns",             r"/gather_columns_U0(/|$)"),
    ("gather_prepare",             r"/gather_prepare_U0(/|$)"),
    ("gather_finish",              r"/gather_finish_U0(/|$)"),
    ("gather slow tiles",          r"/grp_slow_forces_fu_\d+(/|$)"),
    ("gather other",               r"/grp_gather_region_DDR_fu_\d+(/|$)"),
    ("reader deal_slots",          r"/deal_slots_U0(/|$)"),
    ("slot/edge/table FIFOs",      r"/(slot|edges|table)_FIFO_\d+_U(/|$)"),
    ("deposit_region other",       r"/grp_deposit_region_fu_\d+(/|$)"),
    ("m_axi + control",            r"/(gmem\d+_m_axi_U|control_s_axi_U)(/|$)"),
    ("CU other",                   r"."),
]
COLS = ["Total LUTs", "Logic LUTs", "LUTRAMs", "SRLs", "FFs", "RAMB36", "RAMB18", "URAM", "DSP Blocks"]

lines = open(sys.argv[1]).read().splitlines()
start = next(i for i, l in enumerate(lines) if l.startswith("|") and "Instance" in l)
names = [c.strip() for c in lines[start].strip().strip("|").split("|")]
col_at = [names.index(c) if c in names else None for c in COLS]

rows, stack = [], []
for line in lines[start + 2:]:
    if not line.startswith("|"):
        continue
    cells = line.strip().strip("|").split("|")
    depth = (len(cells[0]) - len(cells[0].lstrip(" "))) // 2
    name = cells[0].strip()
    del stack[depth:]
    stack.append(name.strip("()"))
    num = lambda k: float(cells[k].strip()) if k is not None and re.fullmatch(r"[\d.]+", cells[k].strip()) else 0.0
    rows.append((depth, "/" + "/".join(stack), [num(k) for k in col_at], name.startswith("(")))

totals = {g: [0.0] * len(COLS) for g, _ in GROUPS}
for i, (depth, path, vals, self_row) in enumerate(rows[1:], 1):
    if not (self_row or i + 1 == len(rows) or rows[i + 1][0] <= depth):
        continue
    group = next(g for g, pattern in GROUPS if re.search(pattern, path))
    totals[group] = [a + b for a, b in zip(totals[group], vals)]

print(f"{'':28s}" + "".join(f"{c.split()[0]:>9s}" for c in COLS))
print(f"{'kernel':28s}" + "".join(f"{v:9.0f}" for v in rows[0][2]))
for g, _ in GROUPS:
    print(f"{g:28s}" + "".join(f"{v:9.0f}" for v in totals[g]))
