#!/usr/bin/env bash
# aie_gradient_power.sh <xclbin> <out_dir> [suite/name] -- on vck: the AIE gradient card check with the [bench] loop
# (LOOP_S, default 20 s), and the card's power sampled with xrt-smi from before the host starts until it exits, as
# pl/card/run.sh does. Writes check.log ([bench] line) and power.txt ("<epoch ms>|<power lines>"); power_report.py
# lines them up. XRT_DEVICE_BDF picks the card (default c1:00.1). Meow.
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
xclbin=$(realpath "$1"); out=$2; design=${3:-ispd2005/bigblue4}
bdf=${XRT_DEVICE_BDF:-0000:c1:00.1}
mkdir -p "$out"
xrt-smi examine -d "$bdf" -r electrical > "$out/power_examine.txt" 2>&1
while true; do
    echo "$(date +%s%3N)|$(xrt-smi examine -d "$bdf" -r electrical 2>&1 | grep -iE '^ *power *:' | tr '\n' ';')"
done > "$out/power.txt" &
sampler=$!
LOOP_S=${LOOP_S:-20} XRT_DEVICE_BDF=$bdf CHECK=$HERE/../build/aie_gradient_card AIE_GRADIENT_XCLBIN=$xclbin \
    bash "$HERE/aie_gradient_check.sh" "$design" > "$out/check.log" 2>&1
status=$?
kill $sampler
cp "$HERE/../build/aie_gradient_runs/${design/\//_}.log" "$out/" 2>/dev/null
grep -h '^\[bench\]\|^\[info\] card' "$out"/*.log
exit $status
