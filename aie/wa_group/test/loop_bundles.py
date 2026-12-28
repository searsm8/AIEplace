#!/usr/bin/env python3
"""loop_bundles.py LISTING -- every innermost loop body in an AIE core listing (Work/aie/<tile>/Release/<tile>.lst),
as VLIW bundles between .begin_of_loop and .end_of_loop, with the function it sits in. A software-pipelined
loop body is short (its II); one that is not pipelined is the whole latency chain. Reading aid for the
compile-only iteration loop ([info] only, not a verdict). Meow."""
import re
import sys

function, inside, bundles, start = "?", False, 0, 0
for number, line in enumerate(open(sys.argv[1]), 1):
    label = re.match(r"^(_Z\w+|\w+):", line)
    if label and not line.startswith("."):
        function = label.group(1)
    if ".begin_of_loop" in line:
        inside, bundles, start = True, 0, number
    elif ".end_of_loop" in line:
        print(f"{bundles:5d} bundles  line {start:6d}  {function[:90]}")
        inside = False
    elif inside and re.match(r"^\s+\S", line) and not line.strip().startswith("."):
        bundles += 1
