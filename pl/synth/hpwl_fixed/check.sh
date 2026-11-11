#!/usr/bin/env bash
# check.sh -- runs build/wa_fixed_check (the fixed beat-loop HLS C vs sw_flat's wa_fixed.cpp, bit for
# bit) on the D6 config of each design, with the PL arithmetic switches on.
#
#   check.sh [suite/name ...]   default: P = 5 (two ISPD-2015), P = 11 (adaptec1), movable macros (mms/adaptec1)
#
# Logs in build/runs/. Exits non-zero unless every design passes. Meow.
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
SW_FLAT=$HERE/../../../host/sw_flat
CHECK=$HERE/build/wa_fixed_check
WORK=$HERE/build/runs
DESIGNS=("$@")
[[ ${#DESIGNS[@]} -eq 0 ]] && DESIGNS=(ispd2015/mgc_fft_a ispd2015/mgc_pci_bridge32_b ispd2005/adaptec1 mms/adaptec1)
mkdir -p "$WORK"
failed=0
for design in "${DESIGNS[@]}"; do
    tag=${design/\//_}
    python3 "$SW_FLAT/test/d6_config.py" "$design" "$WORK/$tag" "$WORK/$tag.toml" || { echo "FAIL $design: config"; failed=1; continue; }
    printf '\n[sw_flat]\nwa_sums = "tree"\ngrad_merge = "stream"\nhpwl = "fixed"\nwa_exp = "lut"\n' >> "$WORK/$tag.toml"
    if "$CHECK" "$WORK/$tag.toml" > "$WORK/$tag.log" 2>&1; then
        echo "$design: $(tail -1 "$WORK/$tag.log")"
    else
        echo "FAIL $design (see $WORK/$tag.log):"; grep '^\[\|FAIL' "$WORK/$tag.log" | grep -v 'need 0)$' | tail -12 | sed 's/^/    /'
        grep 'need 0)' "$WORK/$tag.log" | grep -v ' 0 of\| 0 values' | sed 's/^/    /'
        failed=1
    fi
done
exit $failed
