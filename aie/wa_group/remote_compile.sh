#!/bin/bash
# remote_compile.sh -- compile the graph for hw on build02 and print every loop's body size from the
# tile listing (test/loop_bundles.py): the ~4 min check of whether a loop pipelined, before a ~15 min
# aiesimulator run. Run from aie/wa_group. Meow.
set -e
REMOTE=${REMOTE:-/pub/scratch/msears/wa_group_cc_$(date +%Y%m%d_%H%M%S)}
PLATFORM=/opt/xilinx/platforms/xilinx_vck5000_gen4x8_qdma_2_202220_1/xilinx_vck5000_gen4x8_qdma_2_202220_1.xpfm
tar czf - src test -C ../../pl/src format/wa_group_format.hpp format/pin_record.hpp |
    ssh build02 "mkdir -p $REMOTE && cd $REMOTE && tar xzf -" 2>&1 | grep -v 'module:' || true
ssh build02 "cd $REMOTE && source /tools/Xilinx/Vitis/2022.2/settings64.sh >/dev/null 2>&1 &&
  aiecompiler --target=hw --platform=$PLATFORM --include=src --include=. --include=\$XILINX_VITIS/aietools/include --stacksize=4096 \
     --Xpreproc=-DSIM_TILES=2 --workdir=./Work src/graph.cpp > compile.log 2>&1 || { grep -A3 -E 'Error|error:' compile.log | head -30; exit 1; };
  tile=\$(ls Work/aie | grep -E '^[0-9]+_[0-9]+\$' | head -1);
  python3 test/loop_bundles.py Work/aie/\$tile/Release/\$tile.lst" 2>&1 | grep -v 'module:'
