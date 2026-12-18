#!/usr/bin/env bash
# run_kernel_check.sh [x86sim|hw] -- on build02, in a tree stage.sh made: the AIE field-math kernels with the FFT
# taken out (one lane, -DEFIELD_MATH_NO_FFT) through x86sim (default) or aiesimulator (hw), against their C++ model,
# bit for bit (kernel_check.cpp). Work in build/kernel_check_<target>[_TAG]/; EXTRA_DEFS adds -D flags. Exits with
# kernel_check's verdict. Meow.
set -euo pipefail
TARGET=${1:-x86sim}
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
AIE=$(realpath "$HERE/..")
REPO=$(realpath "$AIE/../..")
FRAMES=${FRAMES:-16}
WORK=$REPO/build/kernel_check_$TARGET${TAG:+_$TAG}
export XILINXD_LICENSE_FILE=${XILINXD_LICENSE_FILE:-2100@hacc-lic-01.inf.ethz.ch}
set +u; source /tools/Xilinx/Vitis/2022.2/settings64.sh; set -u
PLATFORM=/opt/xilinx/platforms/xilinx_vck5000_gen4x8_qdma_2_202220_1/xilinx_vck5000_gen4x8_qdma_2_202220_1.xpfm
HLS_INC=/tools/Xilinx/Vitis_HLS/2022.2/include
rm -rf "$WORK" && mkdir -p "$WORK/data"
cd "$WORK"

g++ -std=c++17 -O2 -ffp-contract=off -DFRAMES=$FRAMES -I"$REPO/pl/src" -I"$REPO/pl/test" -isystem "$HLS_INC" \
    -Wno-unknown-pragmas -Wno-unused-label "$HERE/kernel_check.cpp" -o kernel_check
./kernel_check gen "$WORK"

aiecompiler --target=$TARGET --platform="$PLATFORM" --include="$AIE" --include="$REPO/pl/src" \
    --Xpreproc="-DEFIELD_MATH_NO_FFT -DEFIELD_MATH_LANES=1 -DFRAMES=$FRAMES ${EXTRA_DEFS:-}" \
    --stacksize=2048 --workdir="$WORK/Work" "$AIE/efield_math_graph.cpp" > aiecompiler.log 2>&1 \
    || { tail -40 aiecompiler.log; exit 1; }

if [[ $TARGET == x86sim ]]; then
    x86simulator --pkg-dir="$WORK/Work" --input-dir="$WORK" --output-dir="$WORK/out" > sim.log 2>&1 || { tail -30 sim.log; exit 1; }
else
    aiesimulator --pkg-dir="$WORK/Work" --input-dir="$WORK" --output-dir="$WORK/out" --profile > sim.log 2>&1 || { tail -30 sim.log; exit 1; }
fi
out=$(find "$WORK/out" -name out0.txt | head -1)
./kernel_check check "$WORK" "$out"
