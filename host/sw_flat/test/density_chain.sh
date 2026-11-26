#!/usr/bin/env bash
# density_chain.sh -- #45: the density path deposit -> field -> gather (build/density_chain) vs sw_flat at grid 1024 on
# mgc_fft_a, adaptec1 and bigblue4 (or the designs named), each from its D6 config, JOBS at a time (default 3).
#   bash test/density_chain.sh [suite/name ...]                offline: the kernel tops in g++, AIE = software FFT
#   XCLBIN=<xclbin> bash test/density_chain.sh [suite/name ...] on the card: build/density_chain_xrt, one design at a
#                                                              time, RUNS chains each (default 3); XRT_DEVICE_BDF
# One log per design in LOGS (default build/density_chain_logs[_card]). Exits non-zero unless every design printed
# PASS. Adapted from efield_check.sh. Meow.
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
ITERATIONS=${ITERATIONS:-30}
if [[ -n "${XCLBIN:-}" ]]; then
    CHECK=${CHECK:-$HERE/../build/density_chain_xrt}
    LOGS=$(realpath -m "${LOGS:-$HERE/../build/density_chain_logs_card}")
    JOBS=1   # one card. Meow.
    EXTRA="$(realpath "$XCLBIN") ${RUNS:-3}"
    export LD_LIBRARY_PATH=${XILINX_XRT:-/opt/xilinx/xrt}/lib:${LD_LIBRARY_PATH:-}
else
    CHECK=${CHECK:-$HERE/../build/density_chain}
    LOGS=$(realpath -m "${LOGS:-$HERE/../build/density_chain_logs}")
    JOBS=${JOBS:-3}
    EXTRA=""
fi
rm -rf "$LOGS" && mkdir -p "$LOGS"

if [[ $# -gt 0 ]]; then DESIGNS=("$@")
else DESIGNS=(ispd2015/mgc_fft_a ispd2005/adaptec1 ispd2005/bigblue4)
fi

check_one() {   # check_one <logs> <check> <here> <iterations> <extra> <suite/name>
    local tag=${6/\//_}
    python3 "$3/d6_config.py" "$6" "$1/$tag.sw_only" "$1/$tag.toml" \
        && "$2" "$1/$tag.toml" "$4" $5 > "$1/$tag.txt" 2> "$1/$tag.err" || echo "FAIL $6: did not run" >> "$1/$tag.txt"
    # A hung CU stays busy into the next process (the same xclbin is not reloaded), so every later design would
    # hang too: reset the card after a hang. Meow.
    if [[ -n ${XCLBIN:-} ]] && grep -q 'did not finish' "$1/$tag.txt"; then
        "${XILINX_XRT:-/opt/xilinx/xrt}/bin/xbutil" reset -d "$XRT_DEVICE_BDF" --force > /dev/null 2>&1 \
            && echo "[info] card reset after a hang" >> "$1/$tag.txt"
    fi
}
export -f check_one
printf '%s\n' "${DESIGNS[@]}" | xargs -P "$JOBS" -I{} bash -c 'check_one "$0" "$1" "$2" "$3" "$4" "$5"' \
    "$LOGS" "$CHECK" "$HERE" "$ITERATIONS" "$EXTRA" {}

passed=0
for log in "$LOGS"/*.txt; do
    echo "== $(basename "$log" .txt)"   # bookshelf designs all call themselves RowBasedPlacement. Meow.
    grep -E '^(ok|FAIL|PASS|\[time\]|\[info\])' "$log"
    grep -q '^PASS ' "$log" && passed=$((passed + 1))
done
echo "density_chain: $passed of ${#DESIGNS[@]} designs PASS"
[[ $passed -eq ${#DESIGNS[@]} ]]
