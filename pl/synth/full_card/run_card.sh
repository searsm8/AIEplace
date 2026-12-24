#!/usr/bin/env bash
# run_card.sh -- on vck, in a Card Window Mark has opened, in the tree stage_host.sh made (~/full_card_host):
#   bash pl/synth/full_card/run_card.sh
# full_card.xclbin's first run, cheapest first; it stops at the first failure, and resets the card then (a hung kernel
# stays busy into the next process). Each step has a timeout:
#   1-4  smoke          each kernel alone vs its g++ model on the same inputs, mgc_fft_a cut into 2 chunks, 2 iterations
#   5    one iteration  the four kernels together vs sw_flat, bit for bit but for the two float paths
#   6    10 iterations  the same, with the drift
#   7    adaptec1       10 iterations vs sw_flat
#   8-9  bigblue4       timing over 30 iterations: the gradient beside the deposit, the field and the gathers, then alone
#   10   bigblue4       one iteration vs sw_flat
#   11   converge       adaptec1 to its stop test, against sw_flat's own run (its CPU time dominates). Not mgc_fft_a: at
#                       grid 1024 sw_flat itself ends on the divergence guard there
#   12   converge       bigblue4 the same (LONG=1 only)
# The hosts are built before the card is touched. Logs and configs: card_runs/<timestamp>/, on the NFS home. Exits
# non-zero unless every step passed. Meow.
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
KIT=$(realpath "$HERE/../../..")
source "$HERE/xclbin.sha256.sh"
XCLBIN=$(realpath "${XCLBIN:-$KIT/full_card.xclbin}")
export XILINX_XRT=${XILINX_XRT:-/opt/xilinx/xrt}
export XRT_DEVICE_BDF=${XRT_DEVICE_BDF:-0000:c1:00.1}   # device 0 on vck is a U55C. Meow.
export LD_LIBRARY_PATH=$XILINX_XRT/lib:${LD_LIBRARY_PATH:-}
unset XCL_EMULATION_MODE
RUN=$KIT/card_runs/$(date +%Y%m%d_%H%M%S)
BUILD=$KIT/host/sw_flat/build
mkdir -p "$RUN"
exec > >(tee "$RUN/summary.log") 2>&1

# No driver on the card: stop here, with nothing to reset. xbutil exits 0 even when it finds no device. Meow.
[[ -e /sys/bus/pci/devices/$XRT_DEVICE_BDF/driver ]] \
    || { echo "FAIL: no driver is bound to $XRT_DEVICE_BDF (xocl not loaded?); nothing was run"; exit 1; }
echo "$XCLBIN_SHA256  $XCLBIN" | sha256sum -c - || { echo "FAIL: not full_card_12's xclbin"; exit 1; }
timeout 900 make -C "$KIT/host/sw_flat" -j16 full-card-xrt WA_MOVER_SRC="$BUILD/wa_mover_src" \
    HLS_INC="${HLS_INC:-$KIT/hls_include}" > "$RUN/build.log" 2>&1 || { echo "FAIL: build of the hosts ($RUN/build.log)"; exit 1; }

config() { bash "$KIT/host/sw_flat/test/full_card_config.sh" "$1" "$RUN/$2" "$RUN/$2.toml" ${3:-} || exit 1; }
config ispd2015/mgc_fft_a chunked 32768
config ispd2005/adaptec1 adaptec1
config ispd2005/bigblue4 bigblue4

# step <name> <limit, s> <command...>. Passes on exit 0 and a PASS line (timing runs, with no golden, end in their table). Meow.
step() {
    local name=$1 limit=$2 log=$RUN/$1.log rc start=$SECONDS
    shift 2
    timeout -k 10 "$limit" "$@" > "$log" 2>&1
    rc=$?
    if [[ $rc -eq 0 ]] && grep -qE '^PASS|ITERATION, wall' "$log"; then
        echo "ok   $name ($((SECONDS - start)) s) $(grep -E '^PASS' "$log" | tail -1)"
        sed -n '/ms per launch over/,/ITERATION, wall/p' "$log"
        return
    fi
    echo "FAIL $name (rc $rc, $((SECONDS - start)) s, $log)"
    grep -E '^FAIL|did not finish|rror' "$log" | head -12
    timeout 120 "$XILINX_XRT/bin/xbutil" reset -d "$XRT_DEVICE_BDF" --force > "$RUN/reset.log" 2>&1 \
        && echo "[info] card reset" || echo "FAIL: card reset ($RUN/reset.log): the card is NOT clean"
    exit 1
}

HOST=$BUILD/full_card_host_xrt CHECK=$BUILD/full_card_check_xrt
for kernel in field update density gradient; do
    step "smoke_$kernel" 180 "$HOST" "$RUN/chunked.toml" "$RUN/smoke_$kernel" --xclbin "$XCLBIN" --lockstep $kernel --iterations 2
done
step one_iteration 180 env PLACER_PL_DRIFT=0 "$CHECK" "$RUN/chunked.toml" "$RUN/one" 1 "$XCLBIN"
step ten_iterations 300 "$CHECK" "$RUN/chunked.toml" "$RUN/ten" 10 "$XCLBIN"
step adaptec1 600 "$CHECK" "$RUN/adaptec1.toml" "$RUN/adaptec1" 10 "$XCLBIN"
step timing_bigblue4 1200 "$HOST" "$RUN/bigblue4.toml" "$RUN/timing" --xclbin "$XCLBIN" --iterations 30
step timing_bigblue4_alone 1200 "$HOST" "$RUN/bigblue4.toml" "$RUN/timing_alone" --xclbin "$XCLBIN" --iterations 30 --serial 1
step bigblue4_one_iteration 1800 env PLACER_PL_DRIFT=0 "$CHECK" "$RUN/bigblue4.toml" "$RUN/bigblue4_one" 1 "$XCLBIN"
step converge_adaptec1 3600 "$HOST" "$RUN/adaptec1.toml" "$RUN/converge_adaptec1" --xclbin "$XCLBIN" --golden 1
[[ ${LONG:-0} == 1 ]] && step converge_bigblue4 14400 "$HOST" "$RUN/bigblue4.toml" "$RUN/converge_bigblue4" --xclbin "$XCLBIN" --golden 1
echo "PASS: every step. Logs in $RUN"
