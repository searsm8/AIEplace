#!/bin/bash
# remote_aiesim.sh -- the cycle-accurate run on build02, where the AIE license works (the WSL box's node
# lock does not match). Run from aie/wa_group after `make streams`. Needs `ssh build02`, ~10-15 min.
#
# Builds under /pub/scratch (local disk): aiesimulator cannot load the ELF's map file from the NFS home
# ("Invalid Map file, 2: No such file"). Each run gets its own directory: two runs sharing one deleted
# each other's sources mid-compile (2026-12-01). Results come back to build/aiesim/. Meow.
set -e
REMOTE=${REMOTE:-/pub/scratch/msears/wa_group_run_$(date +%Y%m%d_%H%M%S)}
SIM_TILES=${SIM_TILES:-2}
PL_FREQ=${PL_FREQ:-250}   # MHz, the card kernel clock (combined_card link, --clock.freqHz 250000000). Meow.
PLATFORM=/opt/xilinx/platforms/xilinx_vck5000_gen4x8_qdma_2_202220_1/xilinx_vck5000_gen4x8_qdma_2_202220_1.xpfm
echo "remote dir $REMOTE"

SIM_DIR=${SIM_DIR:-build/sim}   # the emitted streams to run (make streams); sent as build/sim. Meow.
LOCAL_OUT=${LOCAL_OUT:-build/aiesim}
tar czf - --transform "s|^$SIM_DIR|build/sim|" src test $SIM_DIR -C ../../pl/src format/wa_group_format.hpp format/pin_record.hpp |
    ssh build02 "mkdir -p $REMOTE && cd $REMOTE && tar xzf -" 2>&1 | grep -v 'module:' || true
ssh build02 "cd $REMOTE && source /tools/Xilinx/Vitis/2022.2/settings64.sh >/dev/null 2>&1 &&
  aiecompiler --target=hw --platform=$PLATFORM --include=src --include=. --include=\$XILINX_VITIS/aietools/include --stacksize=4096 \
     --Xpreproc=-DSIM_TILES=$SIM_TILES ${EXTRA_DEFS:+--Xpreproc=$EXTRA_DEFS} --pl-freq=$PL_FREQ --workdir=./Work src/graph.cpp > compile.log 2>&1 || { tail -5 compile.log; exit 1; };
  python3 -c \"import json; r = json.load(open('Work/reports/packet_switching_report.json')); print('split ids', [e['PacketID'] for e in r['Internal'] if 'Input' in e and 'Split' in e['Input']])\" &&
  mkdir -p data && cp build/sim/input.dat data/ &&
  aiesimulator --pkg-dir=./Work --output-dir=out --profile > sim.log 2>&1 &&
  python3 test/compare_packets.py build/sim/expected.dat out/output.dat | tail -3 &&
  grep -H 'Total cycle count' out/profile_funct_*.txt" 2>&1 | grep -v 'module:'
mkdir -p $LOCAL_OUT && rm -rf $LOCAL_OUT/out
scp -q -r build02:$REMOTE/out $LOCAL_OUT/ 2>&1 | grep -v 'module:' || true
