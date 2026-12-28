#!/usr/bin/env python3
"""plio_scaling.py -- #45: how many tiles one PLIO pair keeps busy, from aiesim runs of one PLIO with K tiles.

    plio_scaling.py <K>:<sim_dir>:<profile_dir> [...]

sim_dir holds the run's input.dat / expected.dat (wa_group_model_test --emit), profile_dir its
profile_funct_*.txt (remote_aiesim.sh). Each run must give every tile the same number of packets, so the
tiles' own work per tile is equal across runs and only the switching differs.

A tile's time is `main` (func+desc): the static constructor before it (~127 k cycles of software divides,
once at graph load on the card) is left out.

Prints per run: the longest tile's main, the share of it inside small_block / large_net, and packets per
1000 AIE cycles through the PLIO. Asserts (exit 1) the finding of 2026-12-09:
  [1] the fewest-tile run is tile-bound: >= TILE_BOUND_SHARE of main inside the calls;
  [2] the PLIO saturates: the most-tile run moves < SATURATION_GAIN x the packets per cycle of the run
      with half its tiles, though it has twice the tiles. Meow.
"""
import glob
import re
import sys

TILE_BOUND_SHARE = 0.70
SATURATION_GAIN = 1.25


def packets(path):
    count = 0
    for line in open(path):
        if line.strip() == 'TLAST':
            count += 1
    return count


def run_stats(profile_dir):
    mains, in_calls = [], 0
    for path in glob.glob(profile_dir + '/profile_funct_*.txt'):
        text = open(path).read()
        main = re.search(r'^\s+1\s+\d+\s+[\d.]+%\s+\d+\s+\d+\s+\d+\s+(\d+).*\smain\s', text, re.M)
        mains.append(int(main.group(1)))
        for function in ('small_block', 'large_net'):
            row = re.search(r'^\s+\d+\s+(\d+)\s+[\d.]+%.*\s' + function + r'\s', text, re.M)
            in_calls += int(row.group(1)) if row else 0
    return max(mains), in_calls / sum(mains), len(mains)


def main():
    runs = []
    for arg in sys.argv[1:]:
        tiles, sim_dir, profile_dir = arg.split(':')
        longest, share, profiles = run_stats(profile_dir)
        # input.dat: one CMD_CONFIG and one CMD_END per tile besides the work packets
        work = packets(sim_dir + '/input.dat') - 2 * int(tiles)
        if profiles != int(tiles):
            print(f'FAIL {tiles} tiles: {profiles} profiles')
            return 1
        rate = 1000.0 * work / longest
        runs.append((int(tiles), longest, share, rate))
        print(f'{tiles:>3} tiles, {work} packets: main {longest} cycles, {share:.0%} in calls, {rate:.2f} packets / 1000 cycles')
    runs.sort()
    failures = 0
    fewest = runs[0]
    ok = fewest[2] >= TILE_BOUND_SHARE
    failures += not ok
    print(f'{"ok  " if ok else "FAIL"} [1] {fewest[0]} tiles: {fewest[2]:.0%} in calls (need >= {TILE_BOUND_SHARE:.0%})')
    most = runs[-1]
    half = next((r for r in runs if 2 * r[0] == most[0]), None)
    if half:
        gain = most[3] / half[3]
        ok = gain < SATURATION_GAIN
        failures += not ok
        print(f'{"ok  " if ok else "FAIL"} [2] {most[0]} vs {half[0]} tiles: {gain:.2f}x the packets per cycle (need < {SATURATION_GAIN})')
    print('PASS' if not failures else 'FAIL')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
