#!/bin/bash
# remote_csynth.sh -- synth_check.tcl on build02 under /pub/scratch (one directory per run). Run from
# pl/synth/hpwl_gradient_aie_CU. Prints the loops' final II and any II violation; the .xo stays remote
# (path printed) for the standalone route. Meow.
set -e
REMOTE=${REMOTE:-/pub/scratch/msears/wa_pump_cs_$(date +%Y%m%d_%H%M%S)}
echo "remote dir $REMOTE"
tar czf - -C ../.. src synth/hpwl_gradient_aie_CU/hpwl_gradient_aie_CU_top.cpp synth/hpwl_gradient_aie_CU/synth_check.tcl |
    ssh build02 "mkdir -p $REMOTE && cd $REMOTE && tar xzf -" 2>&1 | grep -v 'module:' || true
ssh build02 "cd $REMOTE/synth/hpwl_gradient_aie_CU && source /tools/Xilinx/Vitis/2022.2/settings64.sh >/dev/null 2>&1 &&
  (time vitis_hls -f synth_check.tcl) > csynth.log 2>&1; echo rc=\$?;
  grep -E 'ERROR|II Violation|Final II' csynth.log | cut -c1-220 | tail -30; ls -la *.xo 2>/dev/null" 2>&1 | grep -v 'module:'
