#!/usr/bin/env python3
"""power_report.py <out_dir> -- energy per launch from aie_gradient_power.sh's power.txt and the [bench] line.

Mean card power over the loop window and over the idle window after it; energy per launch = loop power x median
kernel ms, and the part above idle = (loop - idle) x median ms. Exits 1 if either window holds fewer than
MIN_SAMPLES samples (then the numbers are not a measurement). Meow.
"""
import glob
import re
import sys

MIN_SAMPLES = 3


def main():
    out = sys.argv[1]
    bench = None
    for path in glob.glob(out + '/*.log'):
        for line in open(path):
            if line.startswith('[bench]'):
                bench = line
    if not bench:
        print('FAIL: no [bench] line')
        return 1
    median = float(re.search(r'median ([\d.]+)', bench).group(1))
    launches = int(re.search(r'launches (\d+)', bench).group(1))
    loop = [int(x) for x in re.search(r'loop epoch_ms (\d+) (\d+)', bench).groups()]
    idle = [int(x) for x in re.search(r'idle epoch_ms (\d+) (\d+)', bench).groups()]
    samples = []
    for line in open(out + '/power.txt'):
        stamp, _, rest = line.partition('|')
        watts = re.search(r'Power\s*:\s*([\d.]+)\s*Watts', rest)
        if stamp.strip().isdigit() and watts:
            samples.append((int(stamp), float(watts.group(1))))
    in_loop = [w for t, w in samples if loop[0] <= t <= loop[1]]
    in_idle = [w for t, w in samples if idle[0] <= t <= idle[1]]
    if len(in_loop) < MIN_SAMPLES or len(in_idle) < MIN_SAMPLES:
        print(f'FAIL: {len(in_loop)} loop / {len(in_idle)} idle samples (need {MIN_SAMPLES} each)')
        return 1
    p_loop, p_idle = sum(in_loop) / len(in_loop), sum(in_idle) / len(in_idle)
    print(f'{launches} launches, median {median:.3f} ms; power loop {p_loop:.1f} W ({len(in_loop)} samples), '
          f'idle {p_idle:.1f} W ({len(in_idle)}); energy {p_loop * median:.1f} mJ a launch, '
          f'{(p_loop - p_idle) * median:.1f} mJ above idle')
    return 0


if __name__ == '__main__':
    sys.exit(main())
