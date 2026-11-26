#!/usr/bin/env bash
# run_card.sh -- on vck, in the tree geert_field/stage.sh made (DEST=efield_card): builds the XRT host
# (host/sw_flat/test/efield_card.sh) and runs efield_CU's xclbin on synthetic rho, RUNS launches per map (default 3).
# XRT_DEVICE_BDF picks the card (default 0000:c1:00.1; device 0 on vck is a U55C). Exits with the host's verdict.
#   bash pl/synth/efield_card/run_card.sh [<xclbin>]
# Meow.
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
KIT=$(realpath "$HERE/../../..")
XCLBIN=$(realpath "${1:-$KIT/build/efield_card/hw/efield_card.xclbin}")
export HLS_INC=${HLS_INC:-$KIT/build/efield_card/hw/hls_include}
export XILINX_XRT=${XILINX_XRT:-/opt/xilinx/xrt}
export XRT_DEVICE_BDF=${XRT_DEVICE_BDF:-0000:c1:00.1}
unset XCL_EMULATION_MODE
bash "$KIT/host/sw_flat/test/efield_card.sh" "$XCLBIN" "${RUNS:-3}" 2>&1 | tee "$KIT/card_$(date +%Y%m%d_%H%M%S).log"
exit "${PIPESTATUS[0]}"
