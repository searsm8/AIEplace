#!/usr/bin/env python3
"""csynth_table.py -- one markdown row per C-synthesis run in prj/: top-level DSP/FF/LUT/BRAM/URAM, the
worst slack, and each beat-loop stage's pipeline depth and II. Also checks the verdict: exits 1 if any
beat-loop stage is not II=1 or any slack is negative.

    csynth_table.py [prj]     Meow.
"""
import glob
import re
import sys
import xml.etree.ElementTree as ET

root_dir = sys.argv[1] if len(sys.argv) > 1 else "prj"
bad = 0
print("| run | DSP | FF | LUT | BRAM | URAM | est. clock (ns) | stage A / B / C depth | II |")
print("|---|---|---|---|---|---|---|---|---|")
for rpt in sorted(glob.glob(f"{root_dir}/*/sol1/syn/report/csynth.xml")):
    run = rpt.split("/")[-5]
    x = ET.parse(rpt).getroot()
    res = x.find("AreaEstimates/Resources")
    get = lambda tag: res.findtext(tag)
    clock = x.findtext("PerformanceEstimates/SummaryOfTimingAnalysis/EstimatedClockPeriod")
    text = open(rpt.replace(".xml", ".rpt")).read()
    depths, iis = [], []
    for loop in ("stage_a_loop|hpwl_CU_loop", "stage_b_loop|wa_sums_loop", "stage_c_loop|wa_gradient_loop"):
        m = re.search(rf"o ({loop})\s*\|[^|]*\|[^|]*\|[^|]*\|[^|]*\|\s*(\d+)\|\s*(\d+)\|", text)
        depths.append(m.group(2) if m else "?")
        iis.append(m.group(3) if m else "?")
    bad += any(ii != "1" for ii in iis)
    bad += bool(re.search(r"\|\s*-\d+\.\d+\|", text.split("Performance & Resource Estimates")[-1].split("HW Interfaces")[0]))
    print(f"| {run} | {get('DSP')} | {get('FF')} | {get('LUT')} | {get('BRAM_18K')} | {get('URAM')} | {clock} | "
          f"{' / '.join(depths)} | {'/'.join(iis)} |")
sys.exit(1 if bad else 0)
