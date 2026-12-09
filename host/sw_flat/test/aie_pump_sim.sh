#!/usr/bin/env bash
# aie_pump_sim.sh -- #45: runs build/aie_pump_sim (the AIE WA gradient's cycle model) on the three designs the card
# ran, against the card's ms per launch (card-aie-gradient, vck c1:00.1, 2026-12-08, REPORT_45_aie_hpwl_gradient).
#
#   aie_pump_sim.sh [key=value ...]   extra keys go to every run (what-ifs: tiles=, plios=, rows_depth=, ...);
#                                     with any key given, the card comparison is printed but not asserted
#
# Logs in build/aie_pump_runs/. Exits non-zero unless every design passes. Meow.
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
SIM=$HERE/../build/aie_pump_sim
WORK=$HERE/../build/aie_pump_runs
mkdir -p "$WORK"
declare -A CARD_MS=([ispd2015/mgc_fft_a]=0.41 [ispd2005/adaptec1]=2.06 [ispd2005/bigblue4]=15.7)
failed=0
for design in ispd2015/mgc_fft_a ispd2005/adaptec1 ispd2005/bigblue4; do
    tag=${design/\//_}
    python3 "$HERE/d6_config.py" "$design" "$WORK/$tag" "$WORK/$tag.toml" || { echo "FAIL $design: config"; failed=1; continue; }
    printf '\n[sw_flat]\nwa_sums = "tree"\ngrad_merge = "stream"\nhpwl = "fixed"\nwa_exp = "lut"\n' >> "$WORK/$tag.toml"
    measured=${CARD_MS[$design]}
    [[ $# -gt 0 ]] && measured=0
    if "$SIM" "$WORK/$tag.toml" "$measured" "$@" > "$WORK/$tag.log" 2>&1; then status=ok; else status=FAIL; failed=1; fi
    echo "== $design ($status, card ${CARD_MS[$design]} ms)"
    grep -E '^\[info\]|^ok|^FAIL' "$WORK/$tag.log" | grep -v '^\[sw_flat\]' | sed 's/^/    /'
done
exit $failed
