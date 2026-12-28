#!/usr/bin/env bash
# aie_gradient_check.sh -- runs build/aie_gradient_check (hpwl_gradient_aie_CU, the AIE WA gradient, vs sw_flat:
# gradient and HPWL at iteration 30, 30-iteration trajectories) on the D6 config of each design, with the PL
# arithmetic switched on.
#
#   aie_gradient_check.sh [suite/name ...]   default: mgc_fft_a, adaptec1, bigblue4 (chunked)
#
# Logs in build/aie_gradient_runs/. Exits non-zero unless every design passes. Meow.
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
CHECK=${CHECK:-$HERE/../build/aie_gradient_check}   # make card-aie-gradient passes the XRT build
WORK=$HERE/../build/aie_gradient_runs
DESIGNS=("$@")
[[ ${#DESIGNS[@]} -eq 0 ]] && DESIGNS=(ispd2015/mgc_fft_a ispd2005/adaptec1 ispd2005/bigblue4)
mkdir -p "$WORK"
failed=0
for design in "${DESIGNS[@]}"; do
    tag=${design/\//_}
    python3 "$HERE/d6_config.py" "$design" "$WORK/$tag" "$WORK/$tag.toml" || { echo "FAIL $design: config"; failed=1; continue; }
    printf '\n[sw_flat]\nwa_sums = "tree"\ngrad_merge = "stream"\nhpwl = "fixed"\nwa_exp = "lut"\n' >> "$WORK/$tag.toml"
    if "$CHECK" "$WORK/$tag.toml" > "$WORK/$tag.log" 2>&1; then
        echo "$design: $(tail -1 "$WORK/$tag.log")"
    else
        echo "FAIL $design (see $WORK/$tag.log):"; grep -v '^\[sw_flat\]\|^sw_flat' "$WORK/$tag.log" | tail -8 | sed 's/^/    /'
        failed=1
    fi
done
exit $failed
