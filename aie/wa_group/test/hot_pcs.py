#!/usr/bin/env python3
"""hot_pcs.py PROFILE_INSTR [FUNCTION_SUBSTRING] [N] -- where a tile spends its cycles, from aiesimulator's
profile_instr_<col>_<row>.txt: the function's PCs ranked by cycles, with execution counts and the
VLIW bundle, plus the cycles per basic run of consecutive PCs sharing one execution count (a loop
body). [info] only: a reading aid for the optimisation, not a verdict. Meow."""
import re
import sys

LINE = re.compile(r"^\s+(\d+)\s+((?:[0-9a-f]{2} )+)\s*(.*?)\s{2,}(\d+)\s+(\d+)\s+(\d+)\s+(\d+)")


def main():
    path = sys.argv[1]
    want = sys.argv[2] if len(sys.argv) > 2 else "run"
    top = int(sys.argv[3]) if len(sys.argv) > 3 else 40
    rows, inside = [], False
    for line in open(path):
        if line.startswith("Function detail:"):
            inside = want in line
            continue
        m = LINE.match(line) if inside else None
        if m:
            rows.append((int(m.group(1)), m.group(3).strip(), int(m.group(4)), int(m.group(5))))
    total = sum(r[3] for r in rows)
    print(f"[info] {len(rows)} PCs, {total} cycles in functions matching '{want}'")
    runs, start = [], 0
    for i in range(1, len(rows) + 1):
        if i == len(rows) or rows[i][2] != rows[start][2]:
            runs.append((sum(r[3] for r in rows[start:i]), rows[start][2], rows[start][0], rows[i - 1][0], i - start))
            start = i
    print("cycles  exe_count  pc_range  bundles   (runs of PCs with one execution count = loop bodies)")
    for cycles, exe, lo, hi, n in sorted(runs, reverse=True)[:top]:
        print(f"{cycles:8d} {exe:8d}  {lo:5d}-{hi:5d} {n:4d}")


main()
