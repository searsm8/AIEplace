#!/usr/bin/env bash
# geert_card.sh -- builds and runs geert_card (test/geert_card.cpp): Geert's 96-lane field solve on synthetic rho.
#   bash test/geert_card.sh                     offline: the "device" is his PL code in g++ with a float FFT
#   bash test/geert_card.sh <xclbin> [runs=3]   on the card: XRT host (XILINX_XRT, default /opt/xilinx/xrt);
#                                               XRT_DEVICE_BDF picks the card (default 0000:c1:00.1);
#                                               with XCL_EMULATION_MODE=sw_emu, EMCONFIG_PATH and XRT_DEVICE_BDF=0
# Needs Vitis HLS's headers (HLS_INC, header-only) and git (his sources come from geert_sources.sh). Exits with the
# host's verdict. Meow.
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
SW_FLAT=$(realpath "$HERE/..")
REPO=$(realpath "$SW_FLAT/../..")
OUT=${OUT:-$SW_FLAT/build/geert_card}
XILINX_XRT=${XILINX_XRT:-/opt/xilinx/xrt}

source "$HERE/geert_sources.sh"
FLAGS=(-std=c++17 -O2 "${GEERT_INCLUDES[@]}" -I"$REPO/host/src/common/include" -I"$REPO/host/src/sw_only/include"
       -Wno-unknown-pragmas -Wno-unused-label)
XRT_FLAGS=()
if [[ $# -gt 0 ]]; then
    FLAGS+=(-DGEERT_XRT -I"$XILINX_XRT/include")
    XRT_FLAGS=(-L"$XILINX_XRT/lib" -lxrt_coreutil -luuid -pthread)
fi
"$CXX" "${FLAGS[@]}" "$HERE/geert_card.cpp" "$REPO/host/src/sw_only/src/DCT.cpp" "${GEERT_OBJS[@]}" \
    -o "$OUT/geert_card" "${XRT_FLAGS[@]}" || { echo "FAIL: build of geert_card"; exit 1; }

# Under XCL_EMULATION_MODE the caller's library path stands: sw_emu needs Vitis's lnx64.o ahead of XRT's lib. Meow.
[[ $# -gt 0 && -z "${XCL_EMULATION_MODE:-}" ]] && export LD_LIBRARY_PATH="$XILINX_XRT/lib:${LD_LIBRARY_PATH:-}"
"$OUT/geert_card" "$@"
