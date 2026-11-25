#!/usr/bin/env bash
# run_card.sh -- on vck: builds the XRT host probe_card2.cpp and times efield_ddr_probe2.xclbin, RUNS launches per mode
# (default 5). XRT_DEVICE_BDF picks the card (default 0000:c1:00.1; device 0 on vck is a U55C). Exits with the
# host's verdict. Meow.
#   bash pl/synth/efield_ddr_probe2/run_card.sh [<xclbin>]
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
KIT=$(realpath "$HERE/../../..")
XCLBIN=$(realpath "${1:-$KIT/build/efield_ddr_probe2/hw/efield_ddr_probe2.xclbin}")
HLS_INC=${HLS_INC:-$(dirname "$XCLBIN")/hls_include}
export XILINX_XRT=${XILINX_XRT:-/opt/xilinx/xrt}
export XRT_DEVICE_BDF=${XRT_DEVICE_BDF:-0000:c1:00.1}
unset XCL_EMULATION_MODE
g++ -std=c++17 -O2 -DPROBE_XRT -I"$HLS_INC" -I"$XILINX_XRT/include" -Wno-unknown-pragmas "$HERE/probe_card2.cpp" \
    -o "$(dirname "$XCLBIN")/probe_card2" -L"$XILINX_XRT/lib" -lxrt_coreutil -luuid -pthread || { echo "FAIL: host build"; exit 1; }
export LD_LIBRARY_PATH="$XILINX_XRT/lib:${LD_LIBRARY_PATH:-}"
"$(dirname "$XCLBIN")/probe_card2" "$XCLBIN" "${RUNS:-5}" 2>&1 | tee "$KIT/probe2_$(date +%Y%m%d_%H%M%S).log"
exit "${PIPESTATUS[0]}"
