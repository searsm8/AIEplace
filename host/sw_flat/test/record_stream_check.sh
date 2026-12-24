#!/usr/bin/env bash
# record_stream_check.sh -- runs build/record_stream_check (sw_flat's record-stream arithmetic vs
# hpwl_gradient_CU, bit for bit) on the D6 config of each design, with the PL arithmetic switched on.
#
#   record_stream_check.sh [suite/name ...]   default: two small, one unchunked large, one with movable
#                                             macros, and two chunked designs (bigblue4 with macros too)
#
# WA_ARITH=fixed (default; float: the float CU on the six designs above): the R24 CU (build/record_stream_check_fixed) vs wa_arith = "fixed" at the R24 widths, on
# the brief's designs (MMS parked, 2026-11-12), then three mutants on mgc_fft_a that must FAIL: positions
# rounded (_m1), gradients truncated (_m2), fixed-pin slots from the float image (WA_FIXED_MUTANT_HOST).
#
# SLOT_BITS=32: the U55C's R24n32 build (record_stream_check_fixed_n32), its logs in ..._fixed_runs_n32/. Meow.
#
# Logs in build/record_stream_runs/ (fixed: build/record_stream_fixed_runs/). Exits non-zero unless every
# design passes and every mutant fails. Meow.
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
FIXED=0; [[ ${WA_ARITH:-fixed} == fixed ]] && FIXED=1
CHECK=$HERE/../build/record_stream_check
WORK=$HERE/../build/record_stream_runs
DESIGNS=("$@")
if (( FIXED )); then
    SLOT_BITS=${SLOT_BITS:-36}; SUFFIX=; [[ $SLOT_BITS == 36 ]] || SUFFIX=_n$SLOT_BITS
    CHECK=${CHECK}_fixed$SUFFIX
    WORK=$HERE/../build/record_stream_fixed_runs$SUFFIX
    R24=$(python3 -c "import sys; sys.path.insert(0, '$HERE'); import wa_fixed_quality as q; print(q.R24N$SLOT_BITS)" 2>/dev/null)
    [[ $R24 == name=R24n$SLOT_BITS,* ]] || { echo "FAIL: could not read the R24n$SLOT_BITS widths from wa_fixed_quality.py"; exit 1; }
    [[ ${#DESIGNS[@]} -eq 0 ]] && DESIGNS=(ispd2015/mgc_fft_a ispd2015/mgc_pci_bridge32_b ispd2005/adaptec1
                                          ispd2005/bigblue3 ispd2005/bigblue4)
fi
[[ ${#DESIGNS[@]} -eq 0 ]] && DESIGNS=(ispd2015/mgc_fft_a ispd2015/mgc_pci_bridge32_b ispd2005/adaptec1
                                      mms/adaptec1 ispd2005/bigblue4 mms/bigblue4)
mkdir -p "$WORK"
config() {   # config <design> <tag>
    python3 "$HERE/d6_config.py" "$1" "$WORK/$2" "$WORK/$2.toml" || return 1
    printf '\n[sw_flat]\nwa_sums = "tree"\ngrad_merge = "stream"\nhpwl = "fixed"\nwa_exp = "lut"\n' >> "$WORK/$2.toml"
    (( FIXED )) && printf 'wa_arith = "fixed"\nwa_widths = "%s"\n' "$R24" >> "$WORK/$2.toml"
    return 0
}
failed=0
for design in "${DESIGNS[@]}"; do
    tag=${design/\//_}
    config "$design" "$tag" || { echo "FAIL $design: config"; failed=1; continue; }
    if "$CHECK" "$WORK/$tag.toml" > "$WORK/$tag.log" 2>&1; then
        echo "$design: $(tail -1 "$WORK/$tag.log")"
    else
        echo "FAIL $design (see $WORK/$tag.log):"; grep -v '^\[sw_flat\]\|^sw_flat' "$WORK/$tag.log" | tail -8 | sed 's/^/    /'
        failed=1
    fi
done
if (( FIXED )); then
    tag=ispd2015_mgc_fft_a
    [[ -f $WORK/$tag.toml ]] || config ispd2015/mgc_fft_a "$tag"
    for mutant in m1 m2 host; do
        if [[ $mutant == host ]]; then WA_FIXED_MUTANT_HOST=1 "$CHECK" "$WORK/$tag.toml" > "$WORK/mutant_$mutant.log" 2>&1
        else "${CHECK}_$mutant" "$WORK/$tag.toml" > "$WORK/mutant_$mutant.log" 2>&1; fi
        status=$?
        # Caught only by the gradient or HPWL check itself, not by a crash or a config error. Meow.
        caught=$(grep -E '^\[1\] GRADIENT +[1-9]|MISMATCH' "$WORK/mutant_$mutant.log" | head -2 | tr '\n' ';')
        if (( status == 1 )) && [[ -n $caught ]]; then echo "mutant $mutant: caught: $caught"
        else echo "FAIL mutant $mutant: not caught (exit $status, see $WORK/mutant_$mutant.log)"; failed=1; fi
    done
    # Saturation mutant: the model's slot word cut to 26 bits, which fft_a's gradients exceed (they need ~28):
    # [S] must see the saturated words. Meow.
    sed "s/,node_bits=$SLOT_BITS\"/,node_bits=26\"/" "$WORK/$tag.toml" > "$WORK/mutant_narrow.toml"
    "$CHECK" "$WORK/mutant_narrow.toml" > "$WORK/mutant_narrow.log" 2>&1
    status=$?
    caught=$(grep -E '^\[S\] SATURATED slot words +[1-9]' "$WORK/mutant_narrow.log")
    if (( status == 1 )) && [[ -n $caught ]]; then echo "mutant narrow: caught: $caught"
    else echo "FAIL mutant narrow: not caught (exit $status, see $WORK/mutant_narrow.log)"; failed=1; fi
fi
exit $failed
