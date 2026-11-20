#!/usr/bin/env bash
# geert_field_check.sh -- Geert's 96-lane field solve (his PL code at GEERT_REV, default a36dce8 on origin/geert) vs
# Placer::field_solve at grid 1024 (test/geert_field_check.cpp), on mgc_fft_a, adaptec1 and bigblue4 (or the designs
# named). His sources come from geert_sources.sh; runs JOBS designs at a time (default 3). Needs `make` for the placer
# objects first (the Makefile target does it). Exits non-zero unless every design printed PASS. Meow.
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
SW_FLAT=$(realpath "$HERE/..")
REPO=$(realpath "$SW_FLAT/../..")
BUILD=$SW_FLAT/build
OUT=$BUILD/geert_v4
LOGS=$BUILD/geert_field_logs
JOBS=${JOBS:-3}
ITERATIONS=${ITERATIONS:-30}

source "$HERE/geert_sources.sh"
rm -rf "$LOGS" && mkdir -p "$LOGS"
"$CXX" -std=c++2a -O2 -g -fopenmp -I"$SW_FLAT" "${GEERT_INCLUDES[@]}" -I"$REPO/host/src/common/include" \
    -I"$REPO/third_party/tabulate/include" -I"$REPO/host/src/sw_only/include" -Wno-unknown-pragmas -Wno-unused-label \
    -c "$HERE/geert_field_check.cpp" -o "$OUT/geert_field_check.o" || { echo "FAIL: build"; exit 1; }

PLACER_OBJS=(placer setup wirelength record_stream wa_fixed density step schedule def_writer DCT
             DataBase DesignReader Grid Net Logger Common flat_database)
PLACER_OBJS=("${PLACER_OBJS[@]/#/$BUILD/}")
"$CXX" -fopenmp -no-pie "$OUT/geert_field_check.o" "${GEERT_OBJS[@]}" "${PLACER_OBJS[@]/%/.o}" \
    -o "$OUT/geert_field_check" -lstdc++fs -ldl || { echo "FAIL: link"; exit 1; }

if [[ $# -gt 0 ]]; then DESIGNS=("$@")
else DESIGNS=(ispd2015/mgc_fft_a ispd2005/adaptec1 ispd2005/bigblue4)
fi

check_one() {   # check_one <logs> <check> <here> <iterations> <suite/name>
    local tag=${5/\//_}
    python3 "$3/d6_config.py" "$5" "$1/$tag.sw_only" "$1/$tag.toml" \
        && "$2" "$1/$tag.toml" "$4" > "$1/$tag.txt" 2> "$1/$tag.err"
    grep -qE '^(PASS|FAIL) ' "$1/$tag.txt" 2>/dev/null || echo "FAIL $5: did not run" >> "$1/$tag.txt"
}
export -f check_one
printf '%s\n' "${DESIGNS[@]}" | xargs -P "$JOBS" -I{} bash -c 'check_one "$0" "$1" "$2" "$3" "$4"' \
    "$LOGS" "$OUT/geert_field_check" "$HERE" "$ITERATIONS" {}

passed=0
for log in "$LOGS"/*.txt; do
    echo "== $(basename "$log" .txt)"
    grep -E '^(ok|FAIL|PASS)' "$log"
    grep -q '^PASS ' "$log" && passed=$((passed + 1))
done
echo "geert_field_check: $passed of ${#DESIGNS[@]} designs PASS"
[[ $passed -eq ${#DESIGNS[@]} ]]
