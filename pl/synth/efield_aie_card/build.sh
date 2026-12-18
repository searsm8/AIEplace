#!/usr/bin/env bash
# build.sh -- builds efield_aie_CU (pl/src/modules/efield_aie_CU.hpp, top synth/efield_aie_CU/efield_aie_CU_top.cpp)
# with its 8-lane AIE field-math graph (aie/efield_math/efield_math_graph.cpp: scale, DCT pre, FFT, DCT post) into an
# xclbin, Vitis 2022.2. efield_card/build.sh with the new kernel and graph, so the two compare on the same flow (#45):
#   aiecompiler -> libadf.a;  v++ -c (HLS at HLS_FREQ_HZ) -> .xo;  v++ -l (link at KERNEL_FREQ_HZ) -> .xsa;  v++ -p.
#
#   bash pl/synth/efield_card/build.sh [TARGET=hw|sw_emu] [STOP_AFTER=aie|xo|xsa] [LOOPBACK=1]
#
# LOOPBACK=1 links the PL field_loopback (efield_aie_CU/loopback.ini) instead of the AIE graph: no math, so the values
# are wrong, but the card then shows whether efield_aie_CU itself completes (OUT build/efield_aie_card_loopback/<TARGET>).
#
# Outputs in OUT (default build/efield_aie_card/<TARGET>), Vivado's temps in SCRATCH; the .xsa and .xclbin are written
# into SCRATCH and copied (v++ once lost a routed .xsa moving it to the NFS home, geert_field/build.sh). Each step
# leaves <step>.done and is skipped on a rerun. Meow.
set -euo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
REPO=$(realpath "$HERE/../../..")
TARGET=${TARGET:-hw}
STOP_AFTER=${STOP_AFTER:-}
LOOPBACK=${LOOPBACK:-0}
[[ $LOOPBACK == 1 ]] && DEFAULT_OUT=$REPO/build/efield_aie_card_loopback/$TARGET || DEFAULT_OUT=$REPO/build/efield_aie_card/$TARGET
OUT=$(realpath -m "${OUT:-$DEFAULT_OUT}")
SCRATCH=$(realpath -m "${SCRATCH:-$OUT/scratch}")
VITIS=${VITIS:-/tools/Xilinx/Vitis/2022.2}
DSPLIB=${DSPLIB:-/tools/Xilinx/Model_Composer/2022.2/tps/xf_dsp}
PLATFORM_NAME=xilinx_vck5000_gen4x8_qdma_2_202220_1
# As efield_card: the link asks 250 MHz; with the AIE PLIOs the kernel lands on the 300 MHz data clock. Meow.
KERNEL_FREQ_HZ=${KERNEL_FREQ_HZ:-250000000}
HLS_FREQ_HZ=${HLS_FREQ_HZ:-300000000}
JOBS=${JOBS:-8}

if [[ -z "${PLATFORM:-}" ]]; then
    for dir in /opt/xilinx/platforms "$HOME/xilinx_local/opt/xilinx/platforms"; do
        [[ -f "$dir/$PLATFORM_NAME/$PLATFORM_NAME.xpfm" ]] && PLATFORM=$dir/$PLATFORM_NAME/$PLATFORM_NAME.xpfm && break
    done
fi
[[ -n "${PLATFORM:-}" ]] || { echo "no $PLATFORM_NAME.xpfm found; set PLATFORM"; exit 1; }
set +u; source "$VITIS/settings64.sh"; set -u
# v++ -p dies when a Windows PATH with spaces leaks in from WSL. Meow.
PATH=$(echo "$PATH" | tr ':' '\n' | grep -v '^/mnt/' | paste -sd:)
mkdir -p "$OUT" "$SCRATCH"
# The card host needs HLS's header-only types, and the card node has no Vitis 2022.2. Meow.
[[ -d "$OUT/hls_include" ]] || cp -r "${VITIS/\/Vitis\//\/Vitis_HLS\/}/include" "$OUT/hls_include"

[[ $TARGET == sw_emu ]] && AIE_TARGET=x86sim || AIE_TARGET=hw
VPP=(v++ -t "$TARGET" --platform "$PLATFORM" --temp_dir "$SCRATCH/_x" --log_dir "$OUT/logs" --report_dir "$OUT/reports")

step() {   # step <name>: true if it still has to run. Meow.
    [[ -f "$OUT/$1.done" ]] && { echo "== $1: done already"; return 1; }
    echo "== $1: $(date)"
}
finish() {
    date > "$OUT/$1.done"
    [[ "$STOP_AFTER" == "$1" ]] && { echo "== stopping after $1"; exit 0; }
    return 0
}

if [[ $LOOPBACK == 1 ]]; then
    LINK_INPUTS=("$OUT/field_loopback.xo")
    LINK_CONFIG=$REPO/pl/synth/efield_aie_CU/loopback.ini
    PACKAGE_INPUTS=()
else
    LINK_INPUTS=("$OUT/libadf.a")
    LINK_CONFIG=$HERE/efield_aie_link.ini
    PACKAGE_INPUTS=("$OUT/libadf.a")
fi

if [[ $LOOPBACK == 1 ]] && step loopback_xo; then
    "${VPP[@]}" -c -I "$REPO/pl/src" -k field_loopback --hls.clock "$HLS_FREQ_HZ:field_loopback" \
        "$REPO/pl/synth/efield_aie_CU/field_loopback.cpp" -o "$OUT/field_loopback.xo"
    finish loopback_xo
fi

if [[ $LOOPBACK != 1 ]] && step aie; then
    (cd "$SCRATCH" && aiecompiler --target=$AIE_TARGET --platform="$PLATFORM" \
        --include="$VITIS/aietools/include" --include="$REPO/aie/efield_math" --include="$REPO/pl/src" \
        --include="$DSPLIB/L1/include/aie" --include="$DSPLIB/L1/src/aie" --include="$DSPLIB/L1/tests/aie/inc" \
        --include="$DSPLIB/L1/tests/aie/src" --include="$DSPLIB/L2/include/aie" --include="$DSPLIB/L2/tests/aie/common/inc" \
        --stacksize=2048 --workdir="$SCRATCH/Work" "$REPO/aie/efield_math/efield_math_graph.cpp" --output-archive "$OUT/libadf.a")
    finish aie
fi

if step xo; then
    "${VPP[@]}" -c --hls.jobs "$JOBS" -I "$REPO/pl/src" -k efield_aie_CU_top --hls.clock "$HLS_FREQ_HZ:efield_aie_CU_top" \
        "$REPO/pl/synth/efield_aie_CU/efield_aie_CU_top.cpp" -o "$OUT/efield_aie_CU_top.xo"
    finish xo
fi

if step xsa; then
    # no_bufg: opt_design otherwise promotes a high-fanout enable to a BUFG the dynamic region cannot place
    # (HDPR-18), as in efield_CU's standalone route. Meow.
    "${VPP[@]}" -l --vivado.impl.jobs "$JOBS" --vivado.synth.jobs "$JOBS" --config "$LINK_CONFIG" \
        --clock.freqHz "$KERNEL_FREQ_HZ:efield_aie_CU_top_1" \
        --vivado.prop "run.impl_1.STEPS.OPT_DESIGN.TCL.PRE=$REPO/pl/synth/efield_aie_CU/no_bufg.tcl" \
        "$OUT/efield_aie_CU_top.xo" "${LINK_INPUTS[@]}" -o "$SCRATCH/efield_card.xsa"
    cp "$SCRATCH/efield_card.xsa" "$OUT/efield_card.xsa"
    finish xsa
fi

if step xclbin; then
    "${VPP[@]}" -p --package.out_dir "$SCRATCH/package" "$OUT/efield_card.xsa" "${PACKAGE_INPUTS[@]}" \
        -o "$SCRATCH/efield_card.xclbin"
    cp "$SCRATCH/efield_card.xclbin" "$OUT/efield_card.xclbin"
    [[ $TARGET == sw_emu ]] && (cd "$OUT" && emconfigutil --platform "$PLATFORM" --nd 1)
    xclbinutil --info --input "$OUT/efield_card.xclbin" > "$OUT/xclbin_info.txt" 2>&1 || true
    finish xclbin
fi
grep -iE 'clock|freq' "$OUT/xclbin_info.txt" | head -12 || true
echo "== built $OUT/efield_card.xclbin"
