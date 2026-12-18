#!/usr/bin/env bash
# run_lane_rate.sh -- on build02, in a tree stage.sh made: one full field-math lane (scale, pre, DSPLib FFT, post) in
# aiesimulator on FRAMES frames (kernel_check's inputs: every pass's transform and scale in turn), for its rate:
# lane_rate.txt gets each kernel's cycles per call (the profile) and the steady-state time between output frames (the
# output PLIO's time stamps). No verdict on values here; kernel_check is the bit-for-bit one. Meow.
set -euo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
AIE=$(realpath "$HERE/..")
REPO=$(realpath "$AIE/../..")
FRAMES=${FRAMES:-12}
OUT=$REPO/build/lane_rate
HLS_INC=/tools/Xilinx/Vitis_HLS/2022.2/include
rm -rf "$OUT" && mkdir -p "$OUT/data"
OUT=$OUT EXTRA_DEFS="-DEFIELD_MATH_LANES=1 -DFRAMES=$FRAMES" bash "$AIE/build_graph.sh" hw
set +u; source /tools/Xilinx/Vitis/2022.2/settings64.sh; set -u
cd "$OUT"
g++ -std=c++17 -O2 -ffp-contract=off -DFRAMES=$FRAMES -I"$REPO/pl/src" -I"$REPO/pl/test" -isystem "$HLS_INC" \
    -Wno-unknown-pragmas -Wno-unused-label "$HERE/kernel_check.cpp" -o kernel_check
./kernel_check gen "$OUT"
aiesimulator --pkg-dir="$OUT/Work" --input-dir="$OUT" --output-dir="$OUT/out" --profile > sim.log 2>&1 || { tail -30 sim.log; exit 1; }
{
    echo "== cycles per call: calls total min avg max (kernel)"
    for f in out/profile_funct_*.txt; do
        grep -E '^ +[0-9]+ .*(spectral_scale|dct_pre|dct_post|fft|Fft)' "$f" | awk '{print $1, $2, $4, $5, $6, $(NF)}' | sort -u
    done
    echo "== output frames: time stamp of each frame's first word (ns)"
    awk '/^T /{t=$2; u=$3; if (u=="ps") t=t/1000; if (u=="us") t=t*1000; next} {n+=NF; while (n >= 1024*f) {print f, t; f++}}' f=0 out/data/out0.txt
} > lane_rate.txt
cat lane_rate.txt
