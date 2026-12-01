#!/bin/bash
# remote_aiesim.sh -- run `make aiesim`-equivalent on build02, where the AIE license works (the WSL box's node lock
# does not match). Run from aie/wa_group after `make streams`. Needs `ssh build02` and ~2 min.
#
# Builds under /pub/scratch (local disk): aiesimulator cannot load the ELF's map file from the NFS home
# ("Invalid Map file, 2: No such file"). Results come back to build/aiesim/. Meow.
set -e
REMOTE=/pub/scratch/msears/wa_group
PLATFORM=/opt/xilinx/platforms/xilinx_vck5000_gen4x8_qdma_2_202220_1/xilinx_vck5000_gen4x8_qdma_2_202220_1.xpfm

tar czf - Makefile src test build/sim | ssh build02 "rm -rf $REMOTE && mkdir -p $REMOTE && cd $REMOTE && tar xzf -" 2>&1 | grep -v 'module:' || true
ssh build02 "cd $REMOTE && source /tools/Xilinx/Vitis/2022.2/settings64.sh >/dev/null 2>&1 &&
  aiecompiler --target=hw --platform=$PLATFORM --include=src --include=\$XILINX_VITIS/aietools/include --stacksize=4096 --workdir=./Work src/graph.cpp > compile.log 2>&1 &&
  mkdir -p data && cp build/sim/input.dat data/ &&
  aiesimulator --pkg-dir=./Work --output-dir=out --profile > sim.log 2>&1 &&
  python3 test/compare_streams.py build/sim/expected.dat out/output.dat --max-ulp 0 &&
  python3 test/group_cycles.py out/output.dat build/sim/input.dat | tail -20" 2>&1 | grep -v 'module:'
mkdir -p build/aiesim && rm -rf build/aiesim/out
scp -q -r build02:$REMOTE/out build/aiesim/ 2>&1 | grep -v 'module:' || true
grep -E "Total cycle count" build/aiesim/out/profile_funct_24_0.txt || true
