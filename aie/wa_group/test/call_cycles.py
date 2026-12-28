#!/usr/bin/env python3
"""call_cycles.py -- #45: the tile's cycles per packet shape, from an aiesimulator run with --profile.

    call_cycles.py <input.dat> <profile_funct_A.txt> [<profile_funct_B.txt> ...]
    call_cycles.py --map <placement.txt> --split-ids <id,id,..> <input.dat> <profile_funct_*.txt>

With many tiles, call counts alone match several packet ids; --map then gives each profile its id directly:
placement.txt has lines "CR(col,row) tiles[t]" (graph_mapping_analysis_report.txt), and split.out[t] carries
--split-ids[t] (packet_switching_report.json). Meow.

Joins each tile's small_block / large_net calls (profile "Cycle count details", in call order) to the packets
input.dat sent that tile (by packet id), and prints min / max cycles per shape: ('S', degree, beats) or
('L', span). These are host/sw_flat/test/aie_pump_sim.cpp's TILE_CALIBRATION rows.

Asserts (exit 1): every profile matches one packet id's call counts, and every shape's calls agree within
SPREAD_TOL. A wider spread means the tile waited on its streams inside the call, and the min is then not
the tile's own cost. Meow.
"""
import collections
import re
import sys

SPREAD_TOL = 0.02


def packets_by_id(path):
    """input.dat: 4 words a line, 'T' time lines, and 'TLAST' BEFORE a packet's last beat."""
    packets, cur, last = [], [], False
    for line in open(path):
        line = line.strip()
        if line == 'TLAST':
            last = True
            continue
        if not line or line.startswith('T '):
            continue
        cur.append([int(x) & 0xFFFFFFFF for x in line.split()])
        if last:
            packets.append(cur)
            cur, last = [], False
    per_id = collections.defaultdict(list)
    for p in packets:
        head = p[0]
        per_id[head[0] & 0x1F].append((head[1], head[3]))   # (command, argument)
    return per_id


def calls(path, function):
    lines = open(path).read().splitlines()
    start = next(k for k, l in enumerate(lines) if l.startswith('Cycle count details for function ' + function + ' '))
    out = []
    for line in lines[start + 5:]:
        if not line.strip():
            break
        out.append(int(line.split()[1]))
    return out


def main():
    args = sys.argv[1:]
    id_at = {}   # 'col_row' -> packet id
    if args[0] == '--map':
        split_ids = [int(x) for x in args[3].split(',')]
        for line in open(args[1]):
            m = re.match(r'CR\((\d+),(\d+)\) tiles\[(\d+)\]', line.strip())
            if m:
                id_at[m.group(1) + '_' + m.group(2)] = split_ids[int(m.group(3))]
        args = args[4:]
    per_id = packets_by_id(args[0])
    failures = 0
    shapes = collections.defaultdict(list)
    for profile in args[1:]:
        small, large = calls(profile, 'small_block'), calls(profile, 'large_net')
        match = [pid for pid, seq in per_id.items()
                 if sum(c == 1 for c, _ in seq) == len(small) and sum(c == 2 for c, _ in seq) == len(large)]
        where = re.search(r'profile_funct_(\d+_\d+)', profile)
        if id_at and where and where.group(1) in id_at:
            match = [pid for pid in match if pid == id_at[where.group(1)]]
        if len(match) != 1:
            print(f'FAIL {profile}: {len(match)} packet ids match its {len(small)} + {len(large)} calls')
            failures += 1
            continue
        seq = per_id[match[0]]
        for (_, arg), cycles in zip([x for x in seq if x[0] == 1], small):
            shapes[('S', arg & 0xFF, arg >> 8)].append(cycles)
        for (_, arg), cycles in zip([x for x in seq if x[0] == 2], large):
            shapes[('L', arg)].append(cycles)
    for shape in sorted(shapes):
        c = shapes[shape]
        spread = max(c) / min(c) - 1
        ok = spread <= SPREAD_TOL
        failures += not ok
        print(f'{"ok  " if ok else "FAIL"} {shape}: {len(c)} calls, min {min(c)}, max {max(c)} (spread {spread:.3f}, bound {SPREAD_TOL})')
    print('PASS' if not failures else 'FAIL')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
