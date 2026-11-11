#!/usr/bin/env bash
# device_loop_check.sh -- runs build/device_loop_check[_xrt] (the device-resident loop vs sw_flat with the field
# solve off, bit for bit, from the initial placement through ITERATIONS iterations) on the D6 config of each
# design, with the device's arithmetic and field = "off". Then each host mutant on the first design: the check
# must FAIL on every one.
#
#   [BACKEND=xrt|model] [TARGET=sw_emu|hw_emu|hw] [XCLBIN=top.xclbin] [ITERATIONS=12] device_loop_check.sh [suite/name ...]
#     default designs: mgc_fft_a (small) and bigblue3 (2 chunks, 50 K borrowed copies)
#
# BACKEND=xrt: the `top` kernel through XRT, XCLBIN default ../../../pl/build/$TARGET_top/top.xclbin; sw_emu and
# hw_emu set XCL_EMULATION_MODE, hw takes the card from XRT_DEVICE_BDF. BACKEND=model: top() in g++.
# Logs in build/device_loop_runs/<backend>/. Exits non-zero unless every design passes and every mutant fails. Meow.
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
BACKEND=${BACKEND:-xrt}
TARGET=${TARGET:-sw_emu}
ITERATIONS=${ITERATIONS:-12}
MUTANTS=(${MUTANTS-no_restore stale_momentum skip_swap})
DESIGNS=("$@")
[[ ${#DESIGNS[@]} -eq 0 ]] && DESIGNS=(ispd2015/mgc_fft_a ispd2005/bigblue3)

if [[ $BACKEND == xrt ]]; then
    XCLBIN=${XCLBIN:-$(cd "$HERE/../../../pl" && pwd)/build/${TARGET}_top/top.xclbin}
    [[ -f $XCLBIN ]] || { echo "no $XCLBIN: run make -C pl xclbin KERNEL=top TARGET=$TARGET"; exit 2; }
    CHECK=("$HERE/../build/device_loop_check_xrt")
    EXTRA=("$XCLBIN")
    WORK=$HERE/../build/device_loop_runs/$TARGET
    if [[ $TARGET != hw ]]; then export XCL_EMULATION_MODE=$TARGET EMCONFIG_PATH=$(dirname "$XCLBIN"); fi
else
    CHECK=("$HERE/../build/device_loop_check")
    EXTRA=()
    WORK=$HERE/../build/device_loop_runs/model
fi
mkdir -p "$WORK"

# One run of the check: "$1" design, "$2" log tag, mutant in DEVICE_LOOP_MUTANT. Meow.
run_check() {
    local design=$1 tag=$2
    local base=${design/\//_}
    python3 "$HERE/d6_config.py" "$design" "$WORK/$base" "$WORK/$base.toml" || return 3
    printf '\n[sw_flat]\nwa_sums = "tree"\ngrad_merge = "stream"\nhpwl = "fixed"\nwa_exp = "lut"\nreductions = "lanes"\ncombine = "per_axis"\nfield = "off"\n' >> "$WORK/$base.toml"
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
