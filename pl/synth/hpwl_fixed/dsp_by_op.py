#!/usr/bin/env python3
"""dsp_by_op.py -- DSPs per operator core in a C-synthesis run. ap_int operators carry no source line
in the Bind Op table, but each pipeline report's Instance table names the core with its operand widths
(mul_52s_23ns_75_2_1: 52-bit signed x 23-bit unsigned -> 75 bits, latency 2), which identifies the
operation in the C. Float cores (fadd/fmul/...) are listed the same way.

    dsp_by_op.py <project>/sol1/syn/report     Meow.
"""
import collections
import glob
import re
import sys

count, dsp = collections.Counter(), collections.Counter()
for path in glob.glob(f"{sys.argv[1]}/*_Pipeline_*csynth.rpt"):
    stage = re.sub(r'.*/(\w+?)_(WaCfg|GammaCfg|Pipeline).*', r'\1', path)
    for line in open(path):
        m = re.match(r'\s*\|(\w+)_U\d+\s*\|(\w+)\s*\|\s*\d+\|\s*(\d+)\|', line)
        if m and int(m.group(3)) > 0:
            key = (stage, m.group(2))
            count[key] += 1
            dsp[key] += int(m.group(3))
total = collections.Counter()
for key in sorted(dsp, key=lambda k: (k[0], -dsp[k])):
    print(f"{key[0]:28s} {key[1]:34s} n={count[key]:4d} dsp={dsp[key]:4d} ({dsp[key] / count[key]:.1f} each)")
    total[key[0]] += dsp[key]
print("TOTAL", dict(total), sum(total.values()))
