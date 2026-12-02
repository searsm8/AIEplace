#!/usr/bin/env bash
# build.sh -- the placer_pl xclbin (#45): a whole placement iteration on the VCK5000, four kernels and the AIE graph,
# Vitis 2022.2:
#   placer_pl          pl/src/placer_pl.cpp                 STEP, COMBINE x / y                PLACER_FREQ_HZ (200 MHz)
#   hpwl_gradient_pl   pl/src/hpwl_gradient_pl.cpp          HPWL and the WL gradient, x, y     HPWL_FREQ_HZ (250 MHz)
#   density_CU_top     pl/synth/density_CU/density_CU_top   the deposit and the gather         DENSITY_FREQ_HZ (250 MHz)
#   efield_CU_top      pl/synth/efield_CU/efield_CU_top     the field, with efield_graph.cpp   the platform's 300 MHz
# aiecompiler -> libadf.a;  v++ -c x 4 -> .xo;  v++ -l -> .xsa;  routed analysis;  v++ -p.
#
#   bash pl/synth/placer_pl/build.sh [TARGET=hw|sw_emu] [STOP_AFTER=aie|xo_placer|xo_hpwl|xo_density|xo_field|xsa|analysis]
#
# Separate kernels, not one (Mark, 2026-11-26): the one-kernel top did not route above 219.7 MHz (die-wide wire,
# HANDOFF_45_full_top_20261117.md 4.6), and each of these closed alone at its own clock. The gradient left placer_pl in
# try 10 (Mark, 2026-12-02) so the host can run it beside the density chain; 250 MHz is where its R24n36 CU routed
# alone (REPORT_45_cu_r24_20261112.md), and density's clock already runs there. placer_pl and hpwl_gradient_pl get
# Pblocks of their own, their m_axi adapters with them (PBLOCKS=1, pblocks.tcl); density and efield do not, only
# density's bank columns do (pblocks.tcl says why). phys_opt after routing (POST_PHYS_OPT=1); the routed WNS is reported as it is (no v++ clock
# rescaling). Outputs in OUT (default build/placer_pl/<TARGET>), Vivado's temps in SCRATCH; the .xsa and .xclbin are
# written into SCRATCH and copied. Each step leaves <step>.done and is skipped on a rerun. From
# density_kernel/build.sh. Meow.
set -euo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
REPO=$(realpath "$HERE/../../..")
TARGET=${TARGET:-hw}
STOP_AFTER=${STOP_AFTER:-}
OUT=$(realpath -m "${OUT:-$REPO/build/placer_pl/$TARGET}")
SCRATCH=$(realpath -m "${SCRATCH:-$OUT/scratch}")
VITIS=${VITIS:-/tools/Xilinx/Vitis/2022.2}
DSPLIB=${DSPLIB:-/tools/Xilinx/Model_Composer/2022.2/tps/xf_dsp}
PLATFORM_NAME=xilinx_vck5000_gen4x8_qdma_2_202220_1
PLACER_FREQ_HZ=${PLACER_FREQ_HZ:-200000000}
DENSITY_FREQ_HZ=${DENSITY_FREQ_HZ:-250000000}
HPWL_FREQ_HZ=${HPWL_FREQ_HZ:-250000000}
PLACER_HLS_FREQ_HZ=${PLACER_HLS_FREQ_HZ:-400000000}   # the full top's: deeper pipelines, every loop II = 1. Meow.
HLS_FREQ_HZ=${HLS_FREQ_HZ:-300000000}                 # density and efield, as density_kernel. Meow.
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

if step xo_placer; then
    "${VPP[@]}" -c --hls.jobs "$JOBS" -I "$REPO/pl/src" -k placer_pl --hls.clock "$PLACER_HLS_FREQ_HZ:placer_pl" \
        --hls.pre_tcl "$HERE/placer_hls_pre.tcl" \
        "$REPO/pl/src/placer_pl.cpp" -o "$OUT/placer_pl.xo"
    finish xo_placer
fi

# R24n36 gradient CU (-DPL_WA_FIXED), the default build since 2026-11-19; HLS settings as when it was in placer_pl
# (try 9), so only its kernel boundary changes. Meow.
if step xo_hpwl; then
    "${VPP[@]}" -c --hls.jobs "$JOBS" -I "$REPO/pl/src" -DPL_WA_FIXED -k hpwl_gradient_pl \
        --hls.clock "$PLACER_HLS_FREQ_HZ:hpwl_gradient_pl" --hls.pre_tcl "$HERE/placer_hls_pre.tcl" \
        "$REPO/pl/src/hpwl_gradient_pl.cpp" -o "$OUT/hpwl_gradient_pl.xo"
    finish xo_hpwl
fi

if step xo_density; then
    "${VPP[@]}" -c --hls.jobs "$JOBS" -I "$REPO/pl/src" -k density_CU_top --hls.clock "$HLS_FREQ_HZ:density_CU_top" \
        "$REPO/pl/synth/density_CU/density_CU_top.cpp" -o "$OUT/density_CU_top.xo"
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
    [[ $PBLOCKS == 1 ]] && LINK_OPTS+=(--vivado.prop "run.impl_1.STEPS.PLACE_DESIGN.TCL.PRE=$HERE/pblocks.tcl")
    LINK_OPTS+=(--vivado.prop "run.impl_1.STEPS.PLACE_DESIGN.TCL.POST=$HERE/post_place.tcl")
    # Try 5 was not routable at level 6 with density's deposit piled into X0Y2..X2Y2; AltSpreadLogic_high spreads it
    # over the kernel's Pblock. PLACE_DIRECTIVE= (empty) gives Vivado's default placer. Meow.
    PLACE_DIRECTIVE=${PLACE_DIRECTIVE-AltSpreadLogic_high}
    [[ -n $PLACE_DIRECTIVE ]] && LINK_OPTS+=(--vivado.prop "run.impl_1.STEPS.PLACE_DESIGN.ARGS.DIRECTIVE=$PLACE_DIRECTIVE")
    [[ $POST_PHYS_OPT == 1 ]] && LINK_OPTS+=(--vivado.prop run.impl_1.STEPS.POST_ROUTE_PHYS_OPT_DESIGN.IS_ENABLED=true
                                             --vivado.prop run.impl_1.STEPS.POST_ROUTE_PHYS_OPT_DESIGN.ARGS.DIRECTIVE=AggressiveExplore)
    # FROM_STEP=vpl.impl reruns a failed link from its kept synthesis (same SCRATCH, ~3 h saved). Meow.
    if [[ -n ${FROM_STEP:-} ]]; then
        LINK_OPTS+=(--from_step "$FROM_STEP")
        (cd "$SCRATCH" && vivado -mode batch -nojournal -nolog -source "$HERE/impl_directive.tcl" \
            -tclargs "$SCRATCH/_x/link/vivado/vpl/prj/prj.xpr" "$PLACE_DIRECTIVE") | grep impl_directive.tcl
    fi
    "${VPP[@]}" -l --save-temps --vivado.impl.jobs "$JOBS" --vivado.synth.jobs "$JOBS" --config "$HERE/placer_pl_link.ini" \
        --clock.freqHz "$PLACER_FREQ_HZ:placer_pl_1" --clock.freqHz "$HPWL_FREQ_HZ:hpwl_gradient_pl_1" \
        --clock.freqHz "$DENSITY_FREQ_HZ:density_CU_top_1" "${LINK_OPTS[@]}" \
        "$OUT/placer_pl.xo" "$OUT/hpwl_gradient_pl.xo" "$OUT/density_CU_top.xo" "$OUT/efield_CU_top.xo" "$OUT/libadf.a" -o "$SCRATCH/placer_pl.xsa"
    cp "$SCRATCH/placer_pl.xsa" "$OUT/placer_pl.xsa"
    finish xsa
fi

if [[ $TARGET == hw ]] && step analysis; then
    impl=$SCRATCH/_x/link/vivado/vpl/prj/prj.runs/impl_1
    dcp=$(ls "$impl"/*_postroute_physopt.dcp "$impl"/*_routed.dcp 2>/dev/null | head -1)
    mkdir -p "$OUT/analysis"
    (cd "$SCRATCH" && vivado -mode batch -nojournal -log "$OUT/analysis/vivado.log" -source "$HERE/analyze.tcl" \
        -tclargs "$dcp" "$OUT/analysis") > /dev/null
    grep -hE "Route 35-448|Route 35-581|Route 35-447|highly congested|preventing the router" "$impl/runme.log" | sort | uniq -c \
        > "$OUT/analysis/congestion_runme.txt" || true
    grep -h "pblocks.tcl" "$impl/runme.log" > "$OUT/analysis/pblocks_runme.txt" || true
    cp "$impl/runme.log" "$OUT/analysis/impl_runme.log"
    finish analysis
fi

if step xclbin; then
    "${VPP[@]}" -p --package.out_dir "$SCRATCH/package" "$OUT/placer_pl.xsa" "$OUT/libadf.a" -o "$SCRATCH/placer_pl.xclbin"
    cp "$SCRATCH/placer_pl.xclbin" "$OUT/placer_pl.xclbin"
    [[ $TARGET == sw_emu ]] && (cd "$OUT" && emconfigutil --platform "$PLATFORM" --nd 1)
    xclbinutil --info --input "$OUT/placer_pl.xclbin" > "$OUT/xclbin_info.txt" 2>&1 || true
    finish xclbin
fi
grep -h 'selected the following frequencies' "$OUT/logs/link/v++.log" 2>/dev/null || true
cat "$OUT"/analysis/*_1.txt 2>/dev/null || true
echo "== built $OUT/placer_pl.xclbin"
