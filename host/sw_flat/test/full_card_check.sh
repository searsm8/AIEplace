#!/usr/bin/env bash
# full_card_check.sh -- the full card's host offline, its four kernels as g++ models (build/full_card_{check,host}):
#   smoke     each kernel's launches vs its model on the model's inputs, 2 iterations; its mutant must FAIL
#   check     the loop vs sw_flat bit for bit, the field and the gradient bounded (test/placer_pl_check.cpp)
#   mutants   the check must FAIL on every one
# mgc_fft_a runs cut into 2 chunks (slot_capacity 32768), so the chunk table and the borrowed copies are exercised.
#   full_card_check.sh [suite/name ...]     more designs for the check, uncut (ispd2005/bigblue4 takes about 10 min)
#   ITERATIONS=10  JOBS=3                   of the check; mutants run 5 iterations
# Logs in build/full_card_runs/model/. Exits non-zero unless all pass. Meow.
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
BUILD=$(realpath "$HERE/../build")
WORK=$BUILD/full_card_runs/model
ITERATIONS=${ITERATIONS:-10}
MUTANTS=(no_restore stale_momentum skip_swap lambda_after_schedule stale_field gather_axes_swapped rho_region hpwl_before_step wa_chunk_stride)
rm -rf "$WORK" && mkdir -p "$WORK"
export HERE BUILD WORK

# job <tag> <expected: pass|fail> <design> <slot_capacity or -> <command...>, the config as {}. A mutant is caught by
# the check's own verdict (rc 1) or by the stream model's deadlock report (rc 3: a kernel handed garbage counts). Meow.
job() {
    local tag=$1 expected=$2 design=$3 capacity=${4#-} log=$WORK/$1.log rc verdict=FAIL
    shift 4
    bash "$HERE/full_card_config.sh" "$design" "$WORK/$tag" "$WORK/$tag.toml" $capacity || { echo "FAIL $tag: no config"; return; }
    timeout "${LIMIT:-1800}" env "${@//\{\}/$WORK/$tag.toml}" > "$log" 2>&1
    rc=$?
    if [[ $expected == pass ]]; then
        [[ $rc -eq 0 ]] && grep -q '^PASS' "$log" && verdict=ok
        echo "$verdict $tag: $(grep -E '^(PASS|FAIL)' "$log" | tail -1) (rc $rc)"
    else
        [[ $rc -eq 1 || $rc -eq 3 ]] && grep -q '^FAIL' "$log" && verdict=ok
        echo "$verdict $tag, must fail: $(grep -m1 '^FAIL' "$log" | cut -c1-90) (rc $rc)"
    fi
}
export -f job

fft=ispd2015/mgc_fft_a
{
    echo "job smoke pass $fft 32768 $BUILD/full_card_host {} $WORK/smoke --lockstep all --iterations 2"
    echo "job smoke_mutant fail $fft 32768 FULL_CARD_LOCKSTEP_MUTANT=1 $BUILD/full_card_host {} $WORK/smoke_mutant --lockstep density --iterations 2"
    echo "job check_fft_a_2_chunks pass $fft 32768 $BUILD/full_card_check {} $WORK/check_fft $ITERATIONS"
    for mutant in "${MUTANTS[@]}"; do
        echo "job mutant_$mutant fail $fft 32768 PLACER_PL_DRIFT=0 PLACER_PL_MUTANT=$mutant $BUILD/full_card_check {} $WORK/$mutant 5"
    done
    for design in "$@"; do
        echo "job check_${design/\//_} pass $design - $BUILD/full_card_check {} $WORK/check_${design/\//_} $ITERATIONS"
    done
} | xargs -d '\n' -P "${JOBS:-3}" -I{line} bash -c '{line}' | tee "$WORK/summary.txt"
expected_jobs=$((3 + ${#MUTANTS[@]} + $#))
passed=$(grep -c '^ok ' "$WORK/summary.txt")
echo "full_card_check: $passed of $expected_jobs ok"
[[ $passed -eq $expected_jobs ]]
