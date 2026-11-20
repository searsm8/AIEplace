#!/usr/bin/env bash
# device_loop_check.sh -- runs build/device_loop_check[_fixed][_xrt] (the device-resident loop vs sw_flat, bit for bit,
# from the initial placement through ITERATIONS iterations) on the D6 config of each design, with the device's
# arithmetic. Then each host mutant on the first design: the check must FAIL on every one.
#
#   [BACKEND=xrt|model] [TARGET=sw_emu|hw_emu|hw] [XCLBIN=top.xclbin] [ITERATIONS=12] [FIELD=off|on] [WA_ARITH=fixed|float]
#   device_loop_check.sh [suite/name ...]
#     default designs: mgc_fft_a (small) and bigblue3 (2 chunks, 50 K borrowed copies)
#
# FIELD=off (default): field = "off", the partial top's loop. FIELD=on: the full top (DEPOSIT, the host's field solve,
# GATHER) with the density CU's arithmetic and the grid capped at 1024; adds the lambda_after_schedule mutant.
# WA_ARITH=fixed (default): the R24n36 gradient CU (the _fixed binaries) vs wa_arith = "fixed" at R24n36; float: the
# float CU.
# BACKEND=xrt: the `top` kernel through XRT, XCLBIN default ../../../pl/build/$TARGET_top[_float]/top.xclbin; sw_emu and
# hw_emu set XCL_EMULATION_MODE, hw takes the card from XRT_DEVICE_BDF. BACKEND=model: top() in g++.
# Logs in build/device_loop_runs/<backend>[_fixed][_field]/. Exits non-zero unless every design passes and every
# mutant fails. Meow.
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
BACKEND=${BACKEND:-xrt}
TARGET=${TARGET:-sw_emu}
ITERATIONS=${ITERATIONS:-12}
FIELD=${FIELD:-off}
[[ -z $FIELD ]] && FIELD=off
WA_ARITH=${WA_ARITH:-fixed}
[[ -z $WA_ARITH ]] && WA_ARITH=fixed
DESIGNS=("$@")
[[ ${#DESIGNS[@]} -eq 0 ]] && DESIGNS=(ispd2015/mgc_fft_a ispd2005/bigblue3)

SUFFIX= EXTRA_TOML= MAX_GRID= PL_SUFFIX=_float
if [[ $WA_ARITH == fixed ]]; then
    SUFFIX=_fixed PL_SUFFIX=
    R24=$(python3 -c "import sys; sys.path.insert(0, '$HERE'); import wa_fixed_quality as q; print(q.R24N36)" 2>/dev/null)
    [[ $R24 == name=R24n36,* ]] || { echo "FAIL: could not read the R24n36 widths from wa_fixed_quality.py"; exit 1; }
    EXTRA_TOML=$(printf 'wa_arith = "fixed"\nwa_widths = "%s"\n' "$R24")
fi
if [[ $FIELD == on ]]; then
    DENSITY=$(printf 'slot_order = ["deposit"]\noverflow_map = "snapshot"\nfixed_base = "exact"\ndeposit = "fixed"\nbin_index = "multiply"\nforce_sum = "separable"\n')
    MAX_GRID=1024
    MUTANTS=(${MUTANTS-no_restore stale_momentum skip_swap lambda_after_schedule})
else
    DENSITY='field = "off"'
    MUTANTS=(${MUTANTS-no_restore stale_momentum skip_swap})
fi

if [[ $BACKEND == xrt ]]; then
    XCLBIN=${XCLBIN:-$(cd "$HERE/../../../pl" && pwd)/build/${TARGET}_top$PL_SUFFIX/top.xclbin}
    [[ -f $XCLBIN ]] || { echo "no $XCLBIN: run make -C pl xclbin KERNEL=top TARGET=$TARGET${PL_SUFFIX:+ WA_FLOAT=1}"; exit 2; }
    CHECK=("$HERE/../build/device_loop_check${SUFFIX}_xrt")
    EXTRA=("$XCLBIN")
    WORK=$HERE/../build/device_loop_runs/$TARGET$SUFFIX
    if [[ $TARGET != hw ]]; then export XCL_EMULATION_MODE=$TARGET EMCONFIG_PATH=$(dirname "$XCLBIN"); fi
else
    CHECK=("$HERE/../build/device_loop_check$SUFFIX")
    EXTRA=()
    WORK=$HERE/../build/device_loop_runs/model$SUFFIX
fi
[[ $FIELD == on ]] && WORK=${WORK}_field
mkdir -p "$WORK"

# One run of the check: "$1" design, "$2" log tag, mutant in DEVICE_LOOP_MUTANT. Meow.
run_check() {
    local design=$1 tag=$2
    local base=${design/\//_}
    python3 "$HERE/d6_config.py" "$design" "$WORK/$base" "$WORK/$base.toml" $MAX_GRID || return 3
    printf '\n[sw_flat]\nwa_sums = "tree"\ngrad_merge = "stream"\nhpwl = "fixed"\nwa_exp = "lut"\nreductions = "lanes"\ncombine = "per_axis"\n%s\n' "$DENSITY" >> "$WORK/$base.toml"
    [[ -n $EXTRA_TOML ]] && printf '%s\n' "$EXTRA_TOML" >> "$WORK/$base.toml"
    (cd "$WORK" && "${CHECK[@]}" "$WORK/$base.toml" "$WORK/$tag" "$ITERATIONS" "${EXTRA[@]}") > "$WORK/$tag.log" 2>&1
}

failed=0
for design in "${DESIGNS[@]}"; do
    tag=${design/\//_}
    start=$SECONDS
    if run_check "$design" "$tag"; then
        echo "$design: $(grep '^\[info\] [0-9]* chunks' "$WORK/$tag.log" | cut -c8-48) ... $(tail -1 "$WORK/$tag.log") ($((SECONDS - start)) s)"
        grep '^\[info\] median' "$WORK/$tag.log" | sed 's/^/    /'
    else
        echo "FAIL $design (see $WORK/$tag.log):"; grep -v '^\[sw_flat\]\|^sw_flat\|^ok' "$WORK/$tag.log" | tail -8 | sed 's/^/    /'
        failed=1
    fi
done

for mutant in "${MUTANTS[@]}"; do
    tag=mutant_$mutant
    DEVICE_LOOP_MUTANT=$mutant run_check "${DESIGNS[0]}" "$tag"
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
