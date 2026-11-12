#!/usr/bin/env python3
"""dsp_by_op.py -- DSPs per operator core in a C-synthesis run. ap_int operators carry no source line
in the Bind Op table, but each module report names the core with its operand widths
(mul_52s_23ns_75_2_1: 52-bit signed x 23-bit unsigned -> 75 bits, latency 2), which identifies the
operation in the C. Two tables hold them: Instance (cores with their DSP count; multi-slice multiplies)
and DSP (one slice each: mul_mul_/mac_muladd_, a multiply with its pre/post-add in one DSP58).
Rows naming a submodule (another stage, a Pipeline) are skipped, so nothing is counted twice.

    dsp_by_op.py <project>/sol1/syn/report     Meow.
"""
import collections
import glob
import re
import sys

count, dsp = collections.Counter(), collections.Counter()
for path in glob.glob(f"{sys.argv[1]}/*_csynth.rpt"):
    stage = re.sub(r'.*/(\w+?)_(WaCfg|GammaCfg|Pipeline|\d+_s_|s_csynth).*', r'\1', path)
    table = None
    for line in open(path):
        if re.match(r'\s*\* (Instance|DSP|Memory|FIFO|Expression|Multiplexer|Register):', line):
            table = line.split('*')[1].split(':')[0].strip()
            continue
        m = re.match(r'\s*\|(\w+)_U\d+\s*\|(\w+)\s*\|(.*)', line)
        if not m or re.search(r'stage_|chunk|beat_loop|Pipeline', m.group(2)):
            continue
        if table == 'Instance':
            cells = [c.strip() for c in m.group(3).split('|')]
            slices = int(cells[1]) if len(cells) > 1 and cells[1].isdigit() else 0
        elif table == 'DSP':
            slices = 1
        else:
            continue
        if slices:
            count[(stage, m.group(2))] += 1
            dsp[(stage, m.group(2))] += slices
total = collections.Counter()
for key in sorted(dsp, key=lambda k: (k[0], -dsp[k])):
    print(f"{key[0]:28s} {key[1]:38s} n={count[key]:4d} dsp={dsp[key]:4d} ({dsp[key] / count[key]:.1f} each)")
    total[key[0]] += dsp[key]
print("TOTAL", dict(total), sum(total.values()))
