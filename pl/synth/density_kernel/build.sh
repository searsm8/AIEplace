#!/usr/bin/env bash
# build.sh -- the density kernel (#45): bin_density_CU_top (deposit, and the gather on the same URAM banks; synth/
# bin_density_CU) and efield_CU_top (synth/efield_CU) with its 8-lane AIE FFT graph (efield_card/efield_graph.cpp),
# linked into one xclbin, Vitis 2022.2:
#   aiecompiler -> libadf.a;  v++ -c x 2 (HLS at HLS_FREQ_HZ) -> .xo;  v++ -l -> .xsa;  routed analysis;  v++ -p.
#
#   bash pl/synth/density_kernel/build.sh [TARGET=hw|sw_emu] [STOP_AFTER=aie|xo_density|xo_field|xsa|analysis]
#
# Two kernels, not one: both tops are the ones already routed and card- or route-verified alone, unchanged, and the
# AIE streams stay on the one kernel that has them. bin_density_CU_top gets its own fixed clock (DENSITY_FREQ_HZ, the
# 250 MHz it routed at alone, bd_gather_pb4); efield_CU_top sits on the platform's data clock with the AIE PLIOs, as
# in efield_card (300 MHz). The bd_gather_pb4 recipe stays: URAM bank-column Pblocks before placement (PBLOCKS=1) and
# phys_opt after routing (POST_PHYS_OPT=1); the routed WNS is reported as it is (no v++ clock rescaling).
#
# Outputs in OUT (default build/density_kernel/<TARGET>), Vivado's temps in SCRATCH; the .xsa and .xclbin are written
# into SCRATCH and copied (v++ once lost a routed .xsa moving it to the NFS home, geert_field/build.sh). Each step
# leaves <step>.done and is skipped on a rerun. Meow.
set -euo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
REPO=$(realpath "$HERE/../../..")
TARGET=${TARGET:-hw}
STOP_AFTER=${STOP_AFTER:-}
OUT=$(realpath -m "${OUT:-$REPO/build/density_kernel/$TARGET}")
SCRATCH=$(realpath -m "${SCRATCH:-$OUT/scratch}")
VITIS=${VITIS:-/tools/Xilinx/Vitis/2022.2}
DSPLIB=${DSPLIB:-/tools/Xilinx/Model_Composer/2022.2/tps/xf_dsp}
PLATFORM_NAME=xilinx_vck5000_gen4x8_qdma_2_202220_1
DENSITY_FREQ_HZ=${DENSITY_FREQ_HZ:-250000000}
HLS_FREQ_HZ=${HLS_FREQ_HZ:-300000000}
PBLOCKS=${PBLOCKS:-1}
POST_PHYS_OPT=${POST_PHYS_OPT:-1}
JOBS=${JOBS:-8}
export XILINXD_LICENSE_FILE=${XILINXD_LICENSE_FILE:-2100@hacc-lic-01.inf.ethz.ch}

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

if step aie; then
    (cd "$SCRATCH" && aiecompiler --target=$AIE_TARGET --platform="$PLATFORM" \
        --include="$VITIS/aietools/include" \
        --include="$DSPLIB/L1/include/aie" --include="$DSPLIB/L1/src/aie" --include="$DSPLIB/L1/tests/aie/inc" \
        --include="$DSPLIB/L1/tests/aie/src" --include="$DSPLIB/L2/include/aie" --include="$DSPLIB/L2/tests/aie/common/inc" \
        --stacksize=2048 --workdir="$SCRATCH/Work" "$REPO/pl/synth/efield_card/efield_graph.cpp" --output-archive "$OUT/libadf.a")
    finish aie
fi

if step xo_density; then
    "${VPP[@]}" -c --hls.jobs "$JOBS" -I "$REPO/pl/src" -k bin_density_CU_top --hls.clock "$HLS_FREQ_HZ:bin_density_CU_top" \
        "$REPO/pl/synth/bin_density_CU/bin_density_CU_top.cpp" -o "$OUT/bin_density_CU_top.xo"
    finish xo_density
fi

if step xo_field; then
    "${VPP[@]}" -c --hls.jobs "$JOBS" -I "$REPO/pl/src" -k efield_CU_top --hls.clock "$HLS_FREQ_HZ:efield_CU_top" \
        "$REPO/pl/synth/efield_CU/efield_CU_top.cpp" -o "$OUT/efield_CU_top.xo"
    finish xo_field
fi

if step xsa; then
    LINK_OPTS=(--vivado.prop "run.impl_1.STEPS.OPT_DESIGN.TCL.PRE=$HERE/no_bufg.tcl"
               --advanced.param compiler.skipTimingCheckAndFrequencyScaling=1)
    [[ $PBLOCKS == 1 ]] && LINK_OPTS+=(--vivado.prop "run.impl_1.STEPS.PLACE_DESIGN.TCL.PRE=$REPO/pl/synth/bin_density_CU/pblocks.tcl")
    [[ $POST_PHYS_OPT == 1 ]] && LINK_OPTS+=(--vivado.prop run.impl_1.STEPS.POST_ROUTE_PHYS_OPT_DESIGN.IS_ENABLED=true
                                             --vivado.prop run.impl_1.STEPS.POST_ROUTE_PHYS_OPT_DESIGN.ARGS.DIRECTIVE=AggressiveExplore)
    "${VPP[@]}" -l --save-temps --vivado.impl.jobs "$JOBS" --vivado.synth.jobs "$JOBS" --config "$HERE/density_link.ini" \
        --clock.freqHz "$DENSITY_FREQ_HZ:bin_density_CU_top_1" "${LINK_OPTS[@]}" \
        "$OUT/bin_density_CU_top.xo" "$OUT/efield_CU_top.xo" "$OUT/libadf.a" -o "$SCRATCH/density_kernel.xsa"
    cp "$SCRATCH/density_kernel.xsa" "$OUT/density_kernel.xsa"
    finish xsa
fi

if [[ $TARGET == hw ]] && step analysis; then
    impl=$SCRATCH/_x/link/vivado/vpl/prj/prj.runs/impl_1
    dcp=$(ls "$impl"/*_postroute_physopt.dcp "$impl"/*_routed.dcp 2>/dev/null | head -1)
    mkdir -p "$OUT/analysis"
    (cd "$SCRATCH" && vivado -mode batch -nojournal -log "$OUT/analysis/vivado.log" -source "$HERE/analyze.tcl" \
        -tclargs "$dcp" "$OUT/analysis") > /dev/null
    grep -hE "Route 35-448|Route 35-581" "$impl/runme.log" | sort | uniq -c > "$OUT/analysis/congestion_runme.txt" || true
    cp "$impl/runme.log" "$OUT/analysis/impl_runme.log"
    finish analysis
fi

if step xclbin; then
    "${VPP[@]}" -p --package.out_dir "$SCRATCH/package" "$OUT/density_kernel.xsa" "$OUT/libadf.a" \
        -o "$SCRATCH/density_kernel.xclbin"
    cp "$SCRATCH/density_kernel.xclbin" "$OUT/density_kernel.xclbin"
    [[ $TARGET == sw_emu ]] && (cd "$OUT" && emconfigutil --platform "$PLATFORM" --nd 1)
    xclbinutil --info --input "$OUT/density_kernel.xclbin" > "$OUT/xclbin_info.txt" 2>&1 || true
    finish xclbin
fi
grep -h 'selected the following frequencies' "$OUT/logs/link/v++.log" 2>/dev/null || true
cat "$OUT"/analysis/*_top_1.txt 2>/dev/null || true
echo "== built $OUT/density_kernel.xclbin"
