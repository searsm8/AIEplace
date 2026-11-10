#!/usr/bin/env bash
# top_check.sh -- runs build/top_check (pl/src/top.cpp vs sw_flat with the field solve off, bit for bit, over
# consecutive launches) on the D6 config of each design, with the device's arithmetic and field = "off".
#
#   top_check.sh [suite/name ...]   default: two small, movable macros, and two chunked designs
#
# Logs in build/top_runs/. Exits non-zero unless every design passes. Meow.
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
CHECK=("$HERE/../build/top_check")
WORK=$HERE/../build/top_runs
# XCLBIN=<top.xclbin>: the same checks with each launch on the card (build/top_xrt). Meow.
if [[ -n ${XCLBIN:-} ]]; then CHECK=("$HERE/../build/top_xrt" "$XCLBIN"); WORK=$HERE/../build/top_xrt_runs; fi
DESIGNS=("$@")
[[ ${#DESIGNS[@]} -eq 0 ]] && DESIGNS=(ispd2015/mgc_fft_a ispd2015/mgc_pci_bridge32_b mms/adaptec1
                                      ispd2005/bigblue3 ispd2005/bigblue4)
mkdir -p "$WORK"
failed=0
for design in "${DESIGNS[@]}"; do
    tag=${design/\//_}
    python3 "$HERE/d6_config.py" "$design" "$WORK/$tag" "$WORK/$tag.toml" || { echo "FAIL $design: config"; failed=1; continue; }
    printf '\n[sw_flat]\nwa_sums = "tree"\ngrad_merge = "stream"\nhpwl = "fixed"\nwa_exp = "lut"\nreductions = "lanes"\ncombine = "per_axis"\nfield = "off"\n' >> "$WORK/$tag.toml"
    if "${CHECK[@]}" "$WORK/$tag.toml" > "$WORK/$tag.log" 2>&1; then
        echo "$design: $(grep '^\[info\] [0-9]* chunks' "$WORK/$tag.log" | cut -c8-60) ... $(tail -1 "$WORK/$tag.log")"
    else
        echo "FAIL $design (see $WORK/$tag.log):"; grep -v '^\[sw_flat\]\|^sw_flat\|^ok' "$WORK/$tag.log" | tail -8 | sed 's/^/    /'
        failed=1
    fi
done
exit $failed
