#!/usr/bin/env bash
# top_check.sh -- runs build/top_check (pl/src/top.cpp vs sw_flat, bit for bit, over consecutive launches) on the D6
# config of each design, with the device's arithmetic.
#
#   [WA_ARITH=fixed|float] [FIELD=on] top_check.sh [suite/name ...]
#
# FIELD=off (default): field = "off", the partial top's check (STEP, HPWL, COMBINE; zero forces), 4 launches.
# FIELD=on: the full top -- DEPOSIT, the host's field solve from the device's rho, GATHER -- with the density CU's
#   arithmetic (deposit = "fixed", bin_index = "multiply", force_sum = "separable", overflow_map = "snapshot",
#   fixed_base = "exact", slot_order deposit), grid capped at 1024, 30 launches from iteration 1; then each host mutant
#   (TOP_MUTANT) on the first design, which must FAIL.
# WA_ARITH=fixed (default): the top with the R24n36 hpwl_gradient_CU (build/top_check_fixed) vs wa_arith = "fixed" at
# R24n36. WA_ARITH=float: the float CU (build/top_check).
# Logs in build/top[_fixed][_field]_runs/. Exits non-zero unless every design passes and every mutant fails. Meow.
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
CHECK=("$HERE/../build/top_check")
WORK=$HERE/../build/top_runs
FIELD=${FIELD:-off}
EXTRA=
if [[ ${WA_ARITH:-fixed} == fixed ]]; then
    SLOT_BITS=${SLOT_BITS:-36}; SUFFIX=; [[ $SLOT_BITS == 36 ]] || SUFFIX=_n$SLOT_BITS   # 32: the U55C's R24n32. Meow.
    CHECK=("$HERE/../build/top_check_fixed$SUFFIX"); WORK=$HERE/../build/top_fixed_runs$SUFFIX
    R24=$(python3 -c "import sys; sys.path.insert(0, '$HERE'); import wa_fixed_quality as q; print(q.R24N$SLOT_BITS)" 2>/dev/null)
    [[ $R24 == name=R24n$SLOT_BITS,* ]] || { echo "FAIL: could not read the R24n$SLOT_BITS widths from wa_fixed_quality.py"; exit 1; }
    EXTRA=$(printf 'wa_arith = "fixed"\nwa_widths = "%s"\n' "$R24")
fi
MAX_GRID=
if [[ $FIELD == on ]]; then
    WORK=${WORK}_field
    MAX_GRID=1024
    DENSITY=$(printf 'slot_order = ["deposit"]\noverflow_map = "snapshot"\nfixed_base = "exact"\ndeposit = "fixed"\nbin_index = "multiply"\nforce_sum = "separable"\n')
    MUTANTS=(${MUTANTS-stale_field lambda_after_schedule swap_field_axes})
else
    DENSITY='field = "off"'
    MUTANTS=()
fi
DESIGNS=("$@")
# The float field-off gate keeps mms/adaptec1 (movable macros: refresh / fold); the rest are ISPD only, MMS parked. Meow.
if [[ ${#DESIGNS[@]} -eq 0 && $FIELD == off && -z $EXTRA ]]; then
    DESIGNS=(ispd2015/mgc_fft_a ispd2015/mgc_pci_bridge32_b mms/adaptec1 ispd2005/bigblue3 ispd2005/bigblue4)
fi
[[ ${#DESIGNS[@]} -eq 0 ]] && DESIGNS=(ispd2015/mgc_fft_a ispd2015/mgc_pci_bridge32_b ispd2005/adaptec1
                                      ispd2005/bigblue3 ispd2005/bigblue4)
mkdir -p "$WORK"

# One run: "$1" design, "$2" log tag, mutant in TOP_MUTANT. Meow.
run_check() {
    local design=$1 tag=$2 base=${1/\//_}
    python3 "$HERE/d6_config.py" "$design" "$WORK/$base" "$WORK/$base.toml" $MAX_GRID || return 3
    printf '\n[sw_flat]\nwa_sums = "tree"\ngrad_merge = "stream"\nhpwl = "fixed"\nwa_exp = "lut"\nreductions = "lanes"\ncombine = "per_axis"\n%s\n' "$DENSITY" >> "$WORK/$base.toml"
    [[ -n $EXTRA ]] && printf '%s\n' "$EXTRA" >> "$WORK/$base.toml"
    "${CHECK[@]}" "$WORK/$base.toml" > "$WORK/$tag.log" 2>&1
}

failed=0
for design in "${DESIGNS[@]}"; do
    tag=${design/\//_}
    start=$SECONDS
    if run_check "$design" "$tag"; then
        echo "$design: $(grep '^\[info\] [0-9]* chunks' "$WORK/$tag.log" | cut -c8-60) ... $(tail -1 "$WORK/$tag.log") ($((SECONDS - start)) s)"
    else
        echo "FAIL $design (see $WORK/$tag.log):"; grep -v '^\[sw_flat\]\|^sw_flat\|^ok' "$WORK/$tag.log" | tail -8 | sed 's/^/    /'
        failed=1
    fi
done

for mutant in "${MUTANTS[@]}"; do
    tag=mutant_$mutant
    TOP_MUTANT=$mutant run_check "${DESIGNS[0]}" "$tag"
    rc=$?
    # Caught = the check's own verdict (exit 1 with a FAIL line), not a crash or a config error. Meow.
    if [[ $rc -eq 1 ]] && grep -q '^FAIL' "$WORK/$tag.log"; then
        echo "mutant $mutant: caught ($(grep -c '^FAIL' "$WORK/$tag.log") FAIL lines, first: $(grep -m1 '^FAIL' "$WORK/$tag.log" | cut -c1-60))"
    else
        echo "FAIL mutant $mutant NOT caught (rc $rc, see $WORK/$tag.log)"
        failed=1
    fi
done
exit $failed
