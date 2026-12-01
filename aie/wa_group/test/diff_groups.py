#!/usr/bin/env python3
"""diff_groups.py EXPECTED OUTPUT INPUT -- which groups, pins and lanes differ (debug aid). Meow."""
import sys


def floats(path):
    out = []
    for line in open(path):
        if line.startswith("T "):
            continue
        out += [float(t) for t in line.split()]
    return out


expected, output, stream = floats(sys.argv[1]), floats(sys.argv[2]), floats(sys.argv[3])
# input: config(8) + lut vectors, then groups
lut_size = int(stream[2])
position = 8 + 8 * ((lut_size + 7) // 8)
out_position = 0
group = 0
while True:
    degree = int(stream[position])
    if degree == 0:
        break
    position += 8 * (degree + 1)
    words = 8 * (degree + 1)
    bad_lanes = {}
    for index in range(words):
        want, got = expected[out_position + index], output[out_position + index]
        if want != got:
            bad_lanes.setdefault(index % 8, []).append((index // 8, want, got))
    if bad_lanes and group < 6:
        kind = {lane: len(items) for lane, items in bad_lanes.items()}
        print(f"group {group} degree {degree}: lanes with differences (count per lane) {kind}")
        lane = min(bad_lanes)
        for pin, want, got in bad_lanes[lane][:3]:
            print(f"   lane {lane} vec {pin}{' (hpwl)' if pin == degree else ''}: want {want:.9e} got {got:.9e}")
    out_position += words
    group += 1
print(f"{group} groups")
