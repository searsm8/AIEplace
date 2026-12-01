#!/usr/bin/env bash
# build_graph.sh [x86sim|hw] -- on build02: aiecompiler of the 8-lane field-math graph (efield_math_graph.cpp, with the
# DSPLib FFT) into build/efield_math_<target>/ (libadf.a, Work/). EXTRA_DEFS adds -D flags (e.g. -DFRAMES=8). Meow.
set -euo pipefail
TARGET=${1:-hw}
AIE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
REPO=$(realpath "$AIE/../..")
OUT=${OUT:-$REPO/build/efield_math_$TARGET}
DSPLIB=/tools/Xilinx/Model_Composer/2022.2/tps/xf_dsp
export XILINXD_LICENSE_FILE=${XILINXD_LICENSE_FILE:-2100@hacc-lic-01.inf.ethz.ch}
set +u; source /tools/Xilinx/Vitis/2022.2/settings64.sh; set -u
PLATFORM=/opt/xilinx/platforms/xilinx_vck5000_gen4x8_qdma_2_202220_1/xilinx_vck5000_gen4x8_qdma_2_202220_1.xpfm
mkdir -p "$OUT" && cd "$OUT"
aiecompiler --target=$TARGET --platform="$PLATFORM" --include="$AIE" --include="$REPO/pl/src" \
    --include="$XILINX_VITIS/aietools/include" \
    --include="$DSPLIB/L1/include/aie" --include="$DSPLIB/L1/src/aie" --include="$DSPLIB/L1/tests/aie/inc" \
    --include="$DSPLIB/L1/tests/aie/src" --include="$DSPLIB/L2/include/aie" --include="$DSPLIB/L2/tests/aie/common/inc" \
    ${EXTRA_DEFS:+--Xpreproc="$EXTRA_DEFS"} \
    --stacksize=2048 --workdir="$OUT/Work" "$AIE/efield_math_graph.cpp" --output-archive "$OUT/libadf.a" > aiecompiler.log 2>&1 \
    || { tail -40 aiecompiler.log; exit 1; }
echo "== built $OUT/libadf.a"
