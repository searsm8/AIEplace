#!/bin/bash
# micro_pipe.sh -- compile test/micro_pipe.cpp's loop probes on build02 and print chess's
# "software pipelining has not succeeded" warnings plus every loop body size. Run from aie/wa_group. Meow.
REMOTE=/pub/scratch/msears/wa_micro_$(date +%Y%m%d_%H%M%S)
PLATFORM=/opt/xilinx/platforms/xilinx_vck5000_gen4x8_qdma_2_202220_1/xilinx_vck5000_gen4x8_qdma_2_202220_1.xpfm
GRAPH=${GRAPH:-micro_graph.cpp}
tar czf - test | ssh build02 "mkdir -p $REMOTE && cd $REMOTE && tar xzf -" 2>&1 | grep -v module:
ssh build02 "cd $REMOTE && source /tools/Xilinx/Vitis/2022.2/settings64.sh >/dev/null 2>&1 &&
  aiecompiler --target=hw --platform=$PLATFORM --include=test --include=\$XILINX_VITIS/aietools/include --workdir=./Work test/$GRAPH > compile.log 2>&1;
  grep -A3 -E 'Error|error:' compile.log | head -30;
  tile=\$(ls Work/aie | grep -E '^[0-9]+_[0-9]+\$' | head -1);
  grep -A2 'Warning in' Work/aie/\$tile/\$tile.log | grep -E 'line|succeeded';
  python3 test/loop_bundles.py Work/aie/\$tile/Release/\$tile.lst" 2>&1 | grep -v module:
