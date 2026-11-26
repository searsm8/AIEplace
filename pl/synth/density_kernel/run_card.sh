#!/usr/bin/env bash
# run_card.sh -- on vck, in the tree stage.sh made: builds the XRT host (host/sw_flat build/density_chain_xrt) and runs
# the density chain on the card against sw_flat (test/density_chain.sh with XCLBIN), RUNS chains per design (default
# 3), on the designs named or mgc_fft_a, adaptec1, bigblue4. XRT_DEVICE_BDF picks the card (default 0000:c1:00.1;
# device 0 on vck is a U55C). Log in card_<timestamp>.log; exits with the host's verdict.
#   bash pl/synth/density_kernel/run_card.sh [suite/name ...]
# Meow.
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
KIT=$(realpath "$HERE/../../..")
export XCLBIN=$(realpath "${XCLBIN:-$KIT/build/density_kernel/hw/density_kernel.xclbin}")
export XILINX_XRT=${XILINX_XRT:-/opt/xilinx/xrt}
export XRT_DEVICE_BDF=${XRT_DEVICE_BDF:-0000:c1:00.1}
unset XCL_EMULATION_MODE
make -C "$KIT/host/sw_flat" -j16 build/density_chain_xrt HLS_INC="${HLS_INC:-$KIT/build/density_kernel/hw/hls_include}" \
    > /dev/null || { echo "FAIL: build of density_chain_xrt"; exit 1; }
bash "$KIT/host/sw_flat/test/density_chain.sh" "$@" 2>&1 | tee "$KIT/card_$(date +%Y%m%d_%H%M%S).log"
exit "${PIPESTATUS[0]}"
