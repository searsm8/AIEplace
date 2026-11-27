#!/usr/bin/env bash
# run_card.sh -- on vck, in the tree stage.sh made: builds the XRT hosts (host/sw_flat build/placer_pl_check_xrt and
# build/placer_pl_host_xrt), then
#   CHECK=1 (default): the bit-exact gate on the card, test/placer_pl_check.sh BACKEND=xrt TARGET=hw (ITERATIONS,
#                      default 30; MUTANTS default none on the card), on the designs named or mgc_fft_a, adaptec1,
#                      bigblue4
#   RUN=N:             then placer_pl_host on each design for N iterations, timings in card_runs/<design>/
# XRT_DEVICE_BDF picks the card (default 0000:c1:00.1; device 0 on vck is a U55C). Log in card_<timestamp>.log; exits
# with the gate's verdict. From density_kernel/run_card.sh. Meow.
#   bash pl/synth/placer_pl/run_card.sh [suite/name ...]
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
KIT=$(realpath "$HERE/../../..")
export XCLBIN=$(realpath "${XCLBIN:-$KIT/build/placer_pl/hw/placer_pl.xclbin}")
export XILINX_XRT=${XILINX_XRT:-/opt/xilinx/xrt}
export XRT_DEVICE_BDF=${XRT_DEVICE_BDF:-0000:c1:00.1}
export LD_LIBRARY_PATH=$XILINX_XRT/lib:${LD_LIBRARY_PATH:-}
unset XCL_EMULATION_MODE
DESIGNS=("$@")
[[ ${#DESIGNS[@]} -eq 0 ]] && DESIGNS=(ispd2015/mgc_fft_a ispd2005/adaptec1 ispd2005/bigblue4)
log=$KIT/card_$(date +%Y%m%d_%H%M%S).log
make -C "$KIT/host/sw_flat" -j16 build/placer_pl_check_xrt build/placer_pl_host_xrt \
    HLS_INC="${HLS_INC:-$KIT/build/placer_pl/hw/hls_include}" > /dev/null || { echo "FAIL: build of the XRT hosts"; exit 1; }
rc=0
if [[ ${CHECK:-1} == 1 ]]; then
    MUTANTS=${MUTANTS-} BACKEND=xrt TARGET=hw bash "$KIT/host/sw_flat/test/placer_pl_check.sh" "${DESIGNS[@]}" 2>&1 | tee -a "$log"
    rc=${PIPESTATUS[0]}
fi
if [[ -n ${RUN:-} ]]; then
    for design in "${DESIGNS[@]}"; do
        tag=${design/\//_}
        out=$KIT/card_runs/$tag
        mkdir -p "$out"
        # The gate's own config (D6 + the device's sw_flat knobs). Meow.
        cat "$KIT/host/sw_flat/build/placer_pl_runs/hw_device/$tag.toml" > "$out/run.toml" 2>/dev/null \
            || { echo "no gate config for $design: run CHECK=1 first"; continue; }
        "$KIT/host/sw_flat/build/placer_pl_host_xrt" "$out/run.toml" "$out" --xclbin "$XCLBIN" --iterations "$RUN" 2>&1 \
            | grep -v '^\[sw_flat\]' | tail -4 | sed "s|^|$design: |" | tee -a "$log"
    done
fi
exit $rc
