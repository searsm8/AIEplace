#!/usr/bin/env bash
# run_x86sim_check.sh [suite/name ...] -- on build02, in a tree stage.sh made: the 8-lane field-math graph for x86sim
# (build_graph.sh), then host/sw_flat's efield_aie_check with EFIELD_MATH_X86SIM pointing at it, on mgc_fft_a,
# adaptec1, bigblue4 (or the designs named): efield_aie_CU in g++, the AIE graph in x86sim, vs Placer::field_solve.
# Logs in host/sw_flat/build/efield_aie_logs/. Exits with efield_aie_check.sh's verdict. Meow.
set -euo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
REPO=$(realpath "$HERE/../../..")
bash "$HERE/../build_graph.sh" x86sim
set +u; source /tools/Xilinx/Vitis/2022.2/settings64.sh; set -u
make -C "$REPO/host/sw_flat" -j16 build/efield_aie_check > /dev/null
EFIELD_MATH_X86SIM=$REPO/build/efield_math_x86sim bash "$REPO/host/sw_flat/test/efield_aie_check.sh" "$@"
