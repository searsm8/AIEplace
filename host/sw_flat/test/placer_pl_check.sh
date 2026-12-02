#!/usr/bin/env bash
# placer_pl_check.sh -- runs build/placer_pl_check[_xrt] (the placer_pl loop vs sw_flat bit for bit, with the device's
# field fed to the golden; test/placer_pl_check.cpp) on the D6 config of each design, R24n36 and the density CU's
# arithmetic at grid 1024, phase 1. Then each mutant on the first design: the check must FAIL on every one.
#
#   [BACKEND=model|xrt] [TARGET=sw_emu|hw] [XCLBIN=placer_pl.xclbin] [ITERATIONS=30] [FIELD=device|host] [JOBS=3]
#   placer_pl_check.sh [suite/name ...]
#     default designs: mgc_fft_a, adaptec1, bigblue4
#
# BACKEND=model (default): the three kernels in g++. BACKEND=xrt: through XRT, XCLBIN default
# ../../../build/placer_pl/$TARGET/placer_pl.xclbin; sw_emu sets XCL_EMULATION_MODE, hw takes the card from
# XRT_DEVICE_BDF. FIELD=host: the host solves the field from the device's rho (no float path; the stale_field mutant
# still applies). Logs in build/placer_pl_runs/<backend>_<field>/. Exits non-zero unless every design passes and every
# mutant fails. MUTANTS="" skips them. Meow.
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
BACKEND=${BACKEND:-model}
[[ -z $BACKEND ]] && BACKEND=model
TARGET=${TARGET:-sw_emu}
[[ -z $TARGET ]] && TARGET=sw_emu
ITERATIONS=${ITERATIONS:-30}
FIELD=${FIELD:-device}
[[ -z $FIELD ]] && FIELD=device
DESIGNS=("$@")
[[ ${#DESIGNS[@]} -eq 0 ]] && DESIGNS=(ispd2015/mgc_fft_a ispd2005/adaptec1 ispd2005/bigblue4)
MUTANTS=(${MUTANTS-no_restore stale_momentum skip_swap lambda_after_schedule stale_field gather_axes_swapped rho_region hpwl_before_step})

R24=$(python3 -c "import sys; sys.path.insert(0, '$HERE'); import wa_fixed_quality as q; print(q.R24N36)" 2>/dev/null)
[[ $R24 == name=R24n36,* ]] || { echo "FAIL: could not read the R24n36 widths from wa_fixed_quality.py"; exit 1; }
TOML_TAIL=$(printf '\n[sw_flat]\nwa_sums = "tree"\ngrad_merge = "stream"\nhpwl = "fixed"\nwa_exp = "lut"\nreductions = "lanes"\ncombine = "per_axis"\nslot_order = ["deposit"]\noverflow_map = "snapshot"\nfixed_base = "exact"\ndeposit = "fixed"\nbin_index = "multiply"\nforce_sum = "separable"\nwa_arith = "fixed"\nwa_widths = "%s"\n' "$R24")

if [[ $BACKEND == xrt ]]; then
    XCLBIN=${XCLBIN:-$(cd "$HERE/../../.." && pwd)/build/placer_pl/$TARGET/placer_pl.xclbin}
    [[ -f $XCLBIN ]] || { echo "no $XCLBIN: run bash pl/synth/placer_pl/build.sh TARGET=$TARGET"; exit 2; }
    CHECK=("$HERE/../build/placer_pl_check_xrt")
    EXTRA=("$XCLBIN")
    WORK=$HERE/../build/placer_pl_runs/${TARGET}_$FIELD
    JOBS=1   # one card. Meow.
    if [[ $TARGET != hw ]]; then export XCL_EMULATION_MODE=$TARGET EMCONFIG_PATH=$(dirname "$XCLBIN"); fi
    export LD_LIBRARY_PATH=${XILINX_XRT:-/opt/xilinx/xrt}/lib:${LD_LIBRARY_PATH:-}
else
    CHECK=("$HERE/../build/placer_pl_check")
    EXTRA=()
    WORK=$HERE/../build/placer_pl_runs/model_$FIELD
    JOBS=${JOBS:-3}
fi
export PLACER_PL_FIELD=$FIELD
mkdir -p "$WORK"

# One run of the check: "$1" design, "$2" log tag, mutant in PLACER_PL_MUTANT. Meow.
run_check() {
    local design=$1 tag=$2
    local base=${design/\//_}
    python3 "$HERE/d6_config.py" "$design" "$WORK/$base" "$WORK/$tag.toml" || return 3
    printf '%s\n' "$TOML_TAIL" >> "$WORK/$tag.toml"
    (cd "$WORK" && "${CHECK[@]}" "$WORK/$tag.toml" "$WORK/$tag" "$ITERATIONS" "${EXTRA[@]}") > "$WORK/$tag.log" 2>&1
}
export -f run_check
export HERE WORK TOML_TAIL ITERATIONS
export CHECK_CMD="${CHECK[*]}" EXTRA_ARGS="${EXTRA[*]:-}"

failed=0
printf '%s\n' "${DESIGNS[@]}" | xargs -P "$JOBS" -I{} bash -c '
    design={}; tag=${design/\//_}
    CHECK=($CHECK_CMD); EXTRA=($EXTRA_ARGS)
    run_check "$design" "$tag"' 2>/dev/null
for design in "${DESIGNS[@]}"; do
    tag=${design/\//_}
    if grep -q '^PASS' "$WORK/$tag.log" 2>/dev/null; then
        echo "$design: $(grep '^\[info\] [0-9]* chunks' "$WORK/$tag.log" | cut -c8-60) ... $(grep '^PASS' "$WORK/$tag.log")"
        grep -E '^ok   \[(R|F|X)\]|^\[info\] median' "$WORK/$tag.log" | sed 's/^/    /'
    else
        echo "FAIL $design (see $WORK/$tag.log):"; grep -v '^\[sw_flat\]\|^sw_flat\|^ok' "$WORK/$tag.log" | tail -8 | sed 's/^/    /'
        failed=1
    fi
done

for mutant in "${MUTANTS[@]}"; do
    tag=mutant_$mutant
    CHECK=("${CHECK[@]}")
    PLACER_PL_MUTANT=$mutant PLACER_PL_DRIFT=0 run_check "${DESIGNS[0]}" "$tag"
    rc=$?
    # Caught = the check's own verdict (exit 1 with a FAIL line), not a crash or a config error. Meow.
    if [[ $rc -eq 1 ]] && grep -q '^FAIL' "$WORK/$tag.log"; then
        echo "mutant $mutant: caught ($(grep -c '^FAIL' "$WORK/$tag.log") FAIL lines, first: $(grep -m1 '^FAIL' "$WORK/$tag.log" | cut -c1-70))"
    else
        echo "FAIL mutant $mutant NOT caught (rc $rc, see $WORK/$tag.log)"
        failed=1
    fi
done
exit $failed
