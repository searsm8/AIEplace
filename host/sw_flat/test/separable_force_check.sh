#!/usr/bin/env bash
# separable_force_check.sh -- runs build/separable_force_check (force_sum = "separable" vs the bin-by-bin
# sum, within rounding) on the D6 config of each design: a cell-only design and two with wide macros.
#
#   separable_force_check.sh [suite/name ...]
#
# Logs in build/separable_runs/. Exits non-zero unless every design passes. Meow.
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
CHECK=$HERE/../build/separable_force_check
WORK=$HERE/../build/separable_runs
DESIGNS=("$@")
[[ ${#DESIGNS[@]} -eq 0 ]] && DESIGNS=(ispd2015/mgc_fft_a mms/adaptec1 mms/adaptec2)
mkdir -p "$WORK"
failed=0
for design in "${DESIGNS[@]}"; do
    tag=${design/\//_}
    python3 "$HERE/d6_config.py" "$design" "$WORK/$tag" "$WORK/$tag.toml" > /dev/null || { echo "FAIL $design: config"; failed=1; continue; }
    if "$CHECK" "$WORK/$tag.toml" > "$WORK/$tag.log" 2>&1; then
        echo "$design: $(grep '^\[info\]' "$WORK/$tag.log" | tail -1) ... $(tail -1 "$WORK/$tag.log")"
    else
        echo "FAIL $design (see $WORK/$tag.log):"; grep -v '^\[sw_flat\]\|^sw_flat' "$WORK/$tag.log" | tail -8 | sed 's/^/    /'
        failed=1
    fi
done
exit $failed
