#!/usr/bin/env bash
# efield_aie_check.sh -- #45: efield_aie_CU + the AIE field-math lanes vs Placer::field_solve at grid 1024
# (build/efield_aie_check; EFIELD_MATH_X86SIM=<build_graph.sh x86sim output dir> adds the x86sim graph), on mgc_fft_a, adaptec1
# and bigblue4 (or the designs named), each from its D6 config, JOBS at a time (default 3). One log per design in
# build/efield_aie_logs/. Exits non-zero unless every design printed PASS. Adapted from efield_check.sh. Meow.
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
CHECK=${CHECK:-$HERE/../build/efield_aie_check}
LOGS=$(realpath -m "${LOGS:-$HERE/../build/efield_aie_logs}")
JOBS=${JOBS:-3}
ITERATIONS=${ITERATIONS:-30}
rm -rf "$LOGS" && mkdir -p "$LOGS"

if [[ $# -gt 0 ]]; then DESIGNS=("$@")
else DESIGNS=(ispd2015/mgc_fft_a ispd2005/adaptec1 ispd2005/bigblue4)
fi

check_one() {   # check_one <logs> <check> <here> <iterations> <suite/name>
    local tag=${5/\//_}
    python3 "$3/d6_config.py" "$5" "$1/$tag.sw_only" "$1/$tag.toml" \
        && "$2" "$1/$tag.toml" "$4" > "$1/$tag.txt" 2> "$1/$tag.err" || echo "FAIL $5: did not run" >> "$1/$tag.txt"
}
export -f check_one
printf '%s\n' "${DESIGNS[@]}" | xargs -P "$JOBS" -I{} bash -c 'check_one "$0" "$1" "$2" "$3" "$4"' "$LOGS" "$CHECK" "$HERE" "$ITERATIONS" {}

passed=0
for log in "$LOGS"/*.txt; do
    echo "== $(basename "$log" .txt)"   # bookshelf designs all call themselves RowBasedPlacement. Meow.
    grep -E '^(ok|FAIL|PASS)' "$log"
    grep -q '^PASS ' "$log" && passed=$((passed + 1))
done
echo "efield_aie_check: $passed of ${#DESIGNS[@]} designs PASS"
[[ $passed -eq ${#DESIGNS[@]} ]]
