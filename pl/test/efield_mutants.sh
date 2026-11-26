#!/bin/bash
# efield_mutants.sh -- each mutant of pl/src/modules/efield_CU.hpp must make efield_CU_test FAIL. A mutant is one
# line replaced (sed); the script first checks the line exists exactly once, so a refactor that moves it fails
# here loudly instead of testing nothing. Exit 0 only if every mutant built and was caught. Meow.
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
SRC=$HERE/../src/modules/efield_CU.hpp
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

names=("twiddle sign (DCT post-twiddle)" "IDXST odd-sign flip missing" "transpose off by one column"
       "scaling: reciprocal seed off" "tiled read: a tile row's two beats merged"
       "two-port read: band halves swapped" "write address: tile slots of a band pair swapped"
       "row ping-pong: send reads the half being loaded")
from=('re0 \* cos0 + im0 \* sin0' 'flip = (transform == TF_IDXST);' 'oc = t \* fieldtile::TILE + i \/ 2,'
      '0x7EF311C3u' 'TILE_BEATS) + tile_beat % 2 :' 'from_hi ? BAND_BEATS \/ 2 : 0'
      'tr \* fieldtile::TILE_BEATS;' 'send_base = ((tr + 1) \& 1)')
to=('re0 * cos0 - im0 * sin0' 'flip = false;' 'oc = t * fieldtile::TILE + (i \/ 2 + 1) % fieldtile::TILE,'
    '0x7F3311C3u' 'TILE_BEATS) :' 'from_hi ? 0 : BAND_BEATS \/ 2' '(tr ^ 1) * fieldtile::TILE_BEATS;' 'send_base = (tr \& 1)')

fail=0
for i in "${!names[@]}"; do
    dir=$tmp/m$i
    mkdir -p "$dir/modules"
    if [[ $(grep -c "${from[$i]}" "$SRC") -ne 1 ]]; then
        echo "FAIL mutant '${names[$i]}': its line is not in efield_CU.hpp exactly once"; fail=1; continue
    fi
    sed "s/${from[$i]}/${to[$i]}/" "$SRC" > "$dir/modules/efield_CU.hpp"
    if ! make -s -C "$HERE" BUILD="$dir/build" EFIELD_SRC="$dir" "$dir/build/efield_CU_test" > "$dir/build.log" 2>&1; then
        echo "FAIL mutant '${names[$i]}': did not build"; cat "$dir/build.log"; fail=1; continue
    fi
    if "$dir/build/efield_CU_test" > "$dir/run.log" 2>&1; then
        echo "FAIL mutant '${names[$i]}': efield_CU_test passed it"; fail=1
    else
        echo "ok mutant '${names[$i]}' caught: $(grep -m1 'rel_rms' "$dir/run.log" | sed 's/^ *//')"
    fi
done
[[ $fail -eq 0 ]] && echo "PASS efield_mutants: ${#names[@]} of ${#names[@]} caught"
exit $fail
