#!/usr/bin/env bash
# gather_read_model.sh -- runs build/gather_read_model (#48 plan step 2) on the D6 config of each design,
# grid capped at 1024, JOBS at a time (default 4). Logs in build/gather_read_runs/. Meow.
#
#   gather_read_model.sh [suite/name ...]     default: the plan's four
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
MODEL=$HERE/../build/gather_read_model
WORK=$HERE/../build/gather_read_runs
JOBS=${JOBS:-4}
ITERATION=${ITERATION:-30}
DESIGNS=("$@")
[[ ${#DESIGNS[@]} -eq 0 ]] && DESIGNS=(ispd2005/bigblue4 ispd2005/adaptec1 mms/adaptec2 mms/newblue2)
mkdir -p "$WORK"
run_one() {   # run_one <work> <model> <test dir> <iteration> <suite/name>
    local tag=${5/\//_}
    python3 "$3/d6_config.py" "$5" "$1/$tag" "$1/$tag.toml" 1024 > /dev/null         && "$2" "$1/$tag.toml" "$4" > "$1/$tag.txt" 2> "$1/$tag.err" || echo "FAIL $5: did not run" >> "$1/$tag.txt"
}
export -f run_one
printf '%s\n' "${DESIGNS[@]}" | xargs -P "$JOBS" -I{} bash -c 'run_one "$0" "$1" "$2" "$3" "$4"' "$WORK" "$MODEL" "$HERE/../test" "$ITERATION" {}
failed=0
for design in "${DESIGNS[@]}"; do
    log=$WORK/${design/\//_}.txt
    echo "== $design"
    grep -v '^\[sw_flat\]\|^sw_flat' "$log"
    grep -q '^ok  ' "$log" || failed=1
done
exit $failed
