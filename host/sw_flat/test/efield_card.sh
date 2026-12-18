#!/usr/bin/env bash
# efield_card.sh -- builds and runs efield_card (test/efield_card.cpp): efield_CU + its 8-lane AIE FFT on synthetic rho.
#   bash test/efield_card.sh                     offline: the "device" is efield_CU in g++ with a float FFT
#   bash test/efield_card.sh <xclbin> [runs=3]   on the card: XRT host (XILINX_XRT, default /opt/xilinx/xrt);
#                                                XRT_DEVICE_BDF picks the card (default 0000:c1:00.1)
#   EFIELD_AIE=1                                 efield_aie_CU (AIE field math, aie/efield_math) instead of efield_CU
# Needs Vitis HLS's headers (HLS_INC, header-only). Exits with the host's verdict. Meow.
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
SW_FLAT=$(realpath "$HERE/..")
REPO=$(realpath "$SW_FLAT/../..")
OUT=${OUT:-$SW_FLAT/build/efield_card}
XILINX_XRT=${XILINX_XRT:-/opt/xilinx/xrt}
HLS_INC=${HLS_INC:-/tools/Xilinx/Vitis_HLS/2022.2/include}
CXX=${CXX:-g++}
mkdir -p "$OUT"

FLAGS=(-std=c++17 -O2 -I"$REPO/pl/src" -I"$REPO/pl/test" -isystem "$HLS_INC" -I"$REPO/host/src/common/include"
       -I"$REPO/host/src/sw_only/include" -Wno-unknown-pragmas -Wno-unused-label)
[[ ${EFIELD_AIE:-0} == 1 ]] && FLAGS+=(-DEFIELD_AIE)
XRT_FLAGS=()
if [[ $# -gt 0 ]]; then
    FLAGS+=(-DEFIELD_XRT -I"$XILINX_XRT/include")
    XRT_FLAGS=(-L"$XILINX_XRT/lib" -lxrt_coreutil -luuid -pthread)
fi
"$CXX" "${FLAGS[@]}" "$HERE/efield_card.cpp" "$REPO/host/src/sw_only/src/DCT.cpp" -o "$OUT/efield_card" "${XRT_FLAGS[@]}" \
    || { echo "FAIL: build of efield_card"; exit 1; }

[[ $# -gt 0 && -z "${XCL_EMULATION_MODE:-}" ]] && export LD_LIBRARY_PATH="$XILINX_XRT/lib:${LD_LIBRARY_PATH:-}"
"$OUT/efield_card" "$@"
