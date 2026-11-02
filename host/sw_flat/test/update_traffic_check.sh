#!/usr/bin/env bash
# update_traffic_check.sh -- run build/update_traffic_check on the designs in vck5000/tools/benchmarks.py (or
# the ones named), each from its D6 config with the grid capped at 1024 and the record-stream arithmetic and
# reductions = "lanes" on, JOBS at a time (default 4). One log per design in build/update_traffic_logs/.
# Exits non-zero unless every design printed PASS. Meow.
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
REPO=$(cd "$HERE/../../.." && pwd)
CHECK=$HERE/../build/update_traffic_check
LOGS=$(realpath -m "${LOGS:-$HERE/../build/update_traffic_logs}")
JOBS=${JOBS:-4}
ITERATIONS=${ITERATIONS:-30}
rm -rf "$LOGS" && mkdir -p "$LOGS"

if [[ $# -gt 0 ]]; then DESIGNS=("$@")
else mapfile -t DESIGNS < <(cd "$REPO/vck5000/tools" && python3 -c 'import benchmarks; print("\n".join(sorted(benchmarks.BENCHMARKS)))')
fi
[[ ${#DESIGNS[@]} -gt 0 ]] || { echo "FAIL: no designs"; exit 1; }

check_one() {   # check_one <logs> <check> <here> <iterations> <suite/name>
    local tag=${5/\//_}
    python3 "$3/d6_config.py" "$5" "$1/$tag.run" "$1/$tag.toml" 1024 || { echo "FAIL $5: config" > "$1/$tag.txt"; return; }
    printf '\n[sw_flat]\nwa_sums = "tree"\ngrad_merge = "stream"\nhpwl = "fixed"\nwa_exp = "lut"\nreductions = "lanes"\n' >> "$1/$tag.toml"
    "$2" "$1/$tag.toml" "$4" > "$1/$tag.txt" 2> "$1/$tag.err" || true
}
export -f check_one
printf '%s\n' "${DESIGNS[@]}" | xargs -P "$JOBS" -I{} bash -c 'check_one "$0" "$1" "$2" "$3" "$4"' "$LOGS" "$CHECK" "$HERE" "$ITERATIONS" {}

passed=0
for design in "${DESIGNS[@]}"; do
    log=$LOGS/${design/\//_}.txt
    if grep -q '^PASS' "$log" 2>/dev/null; then
        passed=$((passed + 1))
        echo "$design: $(grep -h '^\[info\] table' "$log" | cut -c8-)"
    else
        echo "FAIL $design (see $log)"
        grep -h '^FAIL' "$log" 2>/dev/null | sed 's/^/    /'
    fi
done
echo "$passed of ${#DESIGNS[@]} designs passed"
[[ $passed -eq ${#DESIGNS[@]} ]]
