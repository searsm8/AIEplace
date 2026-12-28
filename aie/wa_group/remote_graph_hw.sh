#!/bin/bash
# remote_graph_hw.sh -- compile graph_hw.cpp (the xclbin's graph) for hw on build02 and report whether it
# maps: tiles used, PLIO columns, and the packet ids behind each pktsplit / pktmerge (the pump assumes
# 0..K-1 per PLIO). libadf.a stays remote, path printed, for the v++ link. Run from aie/wa_group. Meow.
set -e
REMOTE=${REMOTE:-/pub/scratch/msears/wa_graph_hw_$(date +%Y%m%d_%H%M%S)}
TILES=${TILES:-28}
PLATFORM=/opt/xilinx/platforms/xilinx_vck5000_gen4x8_qdma_2_202220_1/xilinx_vck5000_gen4x8_qdma_2_202220_1.xpfm
echo "remote dir $REMOTE"
tar czf - src -C ../../pl/src format/wa_group_format.hpp format/pin_record.hpp |
    ssh build02 "mkdir -p $REMOTE && cd $REMOTE && tar xzf -" 2>&1 | grep -v 'module:' || true
ssh build02 "cd $REMOTE && source /tools/Xilinx/Vitis/2022.2/settings64.sh >/dev/null 2>&1 &&
  (time aiecompiler --target=hw --platform=$PLATFORM --include=src --include=. --include=\$XILINX_VITIS/aietools/include --stacksize=4096 \
     --Xpreproc=-DWA_TILES_PER_PLIO=$TILES --workdir=./Work src/graph_hw.cpp) > compile.log 2>&1 || { grep -B2 -A3 -E 'ERROR|error:' compile.log | head -30; exit 1; };
  python3 -c \"
import json
r = json.load(open('Work/reports/packet_switching_report.json'))
ids = sorted(set(tuple(e['PacketID']) for e in r['Internal'] if 'Input' in e and 'Split' in e['Input']))
print('split input ids', ids)
\";
  grep -E 'real|Total|tiles|PLIO' compile.log | tail -5; ls -la libadf.a" 2>&1 | grep -v 'module:'
