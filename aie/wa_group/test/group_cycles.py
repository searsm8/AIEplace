#!/usr/bin/env python3
"""group_cycles.py OUTPUT INPUT [--period-ps N] -- AIE cycles per group by degree, from aiesimulator's
"T <time> ps" stamps on the output stream. Meow.

A group of degree d answers with d+1 vectors = 2(d+1) 128-bit lines; the time from the group's first output
line to the next group's first line is the tile's occupancy for that group (the steady-state cost, since the
input is already waiting). Reported per degree: median cycles, cycles per pin (= per input vector)."""
import statistics
import sys


def stamps(path):
    times = []
    for line in open(path):
        if line.startswith("T "):
            times.append(int(line.split()[1]))
    return times


def degrees(path):
    values = []
    for line in open(path):
        values += [float(token) for token in line.split()]
    lut_size = int(values[2])
    position = 8 + 8 * ((lut_size + 7) // 8)
    out = []
    while int(values[position]) != 0:
        degree = int(values[position])
        out.append(degree)
        position += 8 * (degree + 1)
    return out


period_ps = int(sys.argv[sys.argv.index("--period-ps") + 1]) if "--period-ps" in sys.argv else 800
times, group_degrees = stamps(sys.argv[1]), degrees(sys.argv[2])
assert len(times) == sum(2 * (d + 1) for d in group_degrees), "stamp count does not match the groups"

first_line, per_degree = 0, {}
group_starts = []
for degree in group_degrees:
    group_starts.append(times[first_line])
    first_line += 2 * (degree + 1)
for index in range(len(group_degrees) - 1):
    cycles = (group_starts[index + 1] - group_starts[index]) / period_ps
    if cycles <= 0:
        continue  # the output stamps of the largest groups are not monotone; use the profile's total instead
    per_degree.setdefault(group_degrees[index], []).append(cycles)

print(f"clock period {period_ps} ps; cycles per group by degree (consecutive-group spacing)")
print("degree  groups  median_cycles  cycles_per_pin")
for degree in sorted(per_degree):
    median = statistics.median(per_degree[degree])
    print(f"{degree:6d}  {len(per_degree[degree]):6d}  {median:13.0f}  {median / degree:14.1f}")
