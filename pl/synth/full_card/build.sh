#!/usr/bin/env bash
# build.sh -- the full design in one routed xclbin (#45), on build02:
#   update_CU          pl/src/update_CU.cpp                          STEP, COMBINE x / y    UPDATE_FREQ_HZ (200 MHz)
#   density_CU_top     pl/synth/density_CU/density_CU_top.cpp        deposit + gather       KERNEL_FREQ_HZ (250 MHz)
#   efield_aie_CU_top  combined_card run 8's .xo (field mover)                              KERNEL_FREQ_HZ
#   hpwl_gradient_aie_CU_top  combined_card run 8's .xo (WA mover)                          KERNEL_FREQ_HZ
#   the combined AIE graph (field math cols 0-11, WA gradient cols 12-49): run 8's libadf.a
# The movers and the graph are taken prebuilt (MOVERS, AIE_LIBADF, WA_NOC_QOS) because run 8 is what passed on the
# card; this tree builds only its own two kernels. Every kernel is held to its footprint (pblocks.tcl). The link reports
# the routed WNS as it is (no frequency scaling) and writes the xclbin even when timing fails: this build answers
# whether the floorplan routes. No host runs it yet. Each step leaves <step>.done in OUT and is skipped on a rerun. Meow.
set -euo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
REPO=$(realpath "$HERE/../../..")
OUT=$(realpath -m "${OUT:-$REPO/build/full_card}")
SCRATCH=$OUT/scratch
CARD=${CARD:-/pub/scratch/msears/aie_card_1}
MOVERS=${MOVERS:-$CARD/build/combined_card}
AIE_LIBADF=${AIE_LIBADF:-$CARD/build/combined/libadf.a}
WA_NOC_QOS=${WA_NOC_QOS:-$CARD/wa/pl/synth/hpwl_gradient_aie_CU/noc_qos.tcl}
KERNEL_FREQ_HZ=${KERNEL_FREQ_HZ:-250000000}
UPDATE_FREQ_HZ=${UPDATE_FREQ_HZ:-200000000}
UPDATE_HLS_FREQ_HZ=${UPDATE_HLS_FREQ_HZ:-400000000}   # placer_pl's: deeper pipelines, every loop II = 1. Meow.
DENSITY_HLS_FREQ_HZ=${DENSITY_HLS_FREQ_HZ:-300000000}
UPDATE_DEFINES=${UPDATE_DEFINES:-}   # e.g. -DPL_UPDATE_BEAT_II=4: a slot beat every 4 cycles, half the DSPs. Meow.
JOBS=${JOBS:-8}
export XILINXD_LICENSE_FILE=${XILINXD_LICENSE_FILE:-2100@hacc-lic-01.inf.ethz.ch}
PLATFORM=${PLATFORM:-/opt/xilinx/platforms/xilinx_vck5000_gen4x8_qdma_2_202220_1/xilinx_vck5000_gen4x8_qdma_2_202220_1.xpfm}
set +u; source /tools/Xilinx/Vitis/2022.2/settings64.sh; set -u
# v++ -p dies when a Windows PATH with spaces leaks in from WSL. Meow.
PATH=$(echo "$PATH" | tr ':' '\n' | grep -v '^/mnt/' | paste -sd:)
for f in "$MOVERS/efield_aie_CU_top.xo" "$MOVERS/hpwl_gradient_aie_CU_top.xo" "$AIE_LIBADF" "$WA_NOC_QOS"; do
    [[ -f $f ]] || { echo "missing $f (set CARD, MOVERS, AIE_LIBADF or WA_NOC_QOS)"; exit 1; }
done
mkdir -p "$OUT" "$SCRATCH"
VPP=(v++ -t hw --platform "$PLATFORM" --temp_dir "$SCRATCH/_x" --log_dir "$OUT/logs" --report_dir "$OUT/reports")

step() { [[ -f "$OUT/$1.done" ]] && { echo "== $1: done already"; return 1; }; echo "== $1: $(date)"; }
finish() { date > "$OUT/$1.done"; }

if step xo_update; then
    "${VPP[@]}" -c --hls.jobs "$JOBS" -I "$REPO/pl/src" -k update_CU --hls.clock "$UPDATE_HLS_FREQ_HZ:update_CU" \
        --hls.pre_tcl "$REPO/pl/synth/placer_pl/placer_hls_pre.tcl" $UPDATE_DEFINES "$REPO/pl/src/update_CU.cpp" -o "$OUT/update_CU.xo"
    finish xo_update
fi
# FIELD_FROM_SOURCE=1 compiles the field mover from this tree (the 12-18 lane links) instead of taking MOVERS'. Meow.
FIELD_XO=$MOVERS/efield_aie_CU_top.xo
if [[ -n ${FIELD_FROM_SOURCE:-} ]]; then
    FIELD_XO=$OUT/efield_aie_CU_top.xo
    if step xo_field; then
        "${VPP[@]}" -c --hls.jobs "$JOBS" -I "$REPO/pl/src" -k efield_aie_CU_top --hls.clock 300000000:efield_aie_CU_top \
            "$REPO/pl/synth/efield_aie_CU/efield_aie_CU_top.cpp" -o "$FIELD_XO"
        finish xo_field
    fi
fi
if step xo_density; then
    "${VPP[@]}" -c --hls.jobs "$JOBS" -I "$REPO/pl/src" -k density_CU_top --hls.clock "$DENSITY_HLS_FREQ_HZ:density_CU_top" \
        "$REPO/pl/synth/density_CU/density_CU_top.cpp" -o "$OUT/density_CU_top.xo"
    finish xo_density
fi
# Every run leaves a placed checkpoint and congestion reports in impl_1; PLACE_ONLY=1 stops there. Meow.
PLACE_PROPS=(--vivado.prop "run.impl_1.STEPS.PLACE_DESIGN.TCL.POST=$HERE/place_$([[ -n ${PLACE_ONLY:-} ]] && echo only || echo reports).tcl")
# full_card_1/2 placed with the default directive and piled density's gather into X0..X2 Y1..Y2 (placer level 6), as
# placer_pl try 5 did before AltSpreadLogic_high. PLACE_DIRECTIVE=Default restores Vivado's default placer. Meow.
PLACE_DIRECTIVE=${PLACE_DIRECTIVE:-AltSpreadLogic_high}
PLACE_PROPS+=(--vivado.prop "run.impl_1.STEPS.PLACE_DESIGN.ARGS.DIRECTIVE=$PLACE_DIRECTIVE")
if step xsa; then
    "${VPP[@]}" -l "${PLACE_PROPS[@]}" --save-temps --vivado.impl.jobs "$JOBS" --vivado.synth.jobs "$JOBS" --config "$HERE/link.ini" \
        --clock.freqHz "$UPDATE_FREQ_HZ:update_CU_1" --clock.freqHz "$KERNEL_FREQ_HZ:density_CU_top_1" \
        --clock.freqHz "$KERNEL_FREQ_HZ:efield_aie_CU_top_1" --clock.freqHz "$KERNEL_FREQ_HZ:hpwl_gradient_aie_CU_top_1" \
        --advanced.param compiler.skipTimingCheckAndFrequencyScaling=1 \
        --advanced.param "compiler.userPostSysLinkOverlayTcl=$WA_NOC_QOS" \
        --vivado.prop "run.impl_1.STEPS.OPT_DESIGN.TCL.PRE=$HERE/no_bufg.tcl" \
        --vivado.prop "run.impl_1.STEPS.PLACE_DESIGN.TCL.PRE=$HERE/pblocks.tcl" \
        --vivado.prop run.impl_1.STEPS.POST_ROUTE_PHYS_OPT_DESIGN.IS_ENABLED=true \
        --vivado.prop run.impl_1.STEPS.POST_ROUTE_PHYS_OPT_DESIGN.ARGS.DIRECTIVE=AggressiveExplore \
        "$OUT/update_CU.xo" "$OUT/density_CU_top.xo" "$FIELD_XO" "$MOVERS/hpwl_gradient_aie_CU_top.xo" \
        "$AIE_LIBADF" -o "$SCRATCH/full_card.xsa"
    cp "$SCRATCH/full_card.xsa" "$OUT/full_card.xsa"
    finish xsa
fi
if step analysis; then
    impl=$SCRATCH/_x/link/vivado/vpl/prj/prj.runs/impl_1
    {
        grep -h "pblocks" "$impl/runme.log" || true
        grep -hE "Route 35-448|Route 35-581|preventing the router|Post Physical Optimization Timing Summary" "$impl/runme.log" | tail -8 || true
        grep -h -A2 "Design Timing Summary" "$impl"/*timing_summary_postroute_physopted.rpt 2>/dev/null | tail -1 || true
        grep -h "timing constraints are" "$impl"/*timing_summary_postroute_physopted.rpt 2>/dev/null || true
    } > "$OUT/summary.txt"
    cp "$impl/runme.log" "$OUT/impl_runme.log"
    cp "$impl"/*util*routed*.rpt "$OUT/" 2>/dev/null || true
    finish analysis
fi
if step xclbin; then
    "${VPP[@]}" -p --package.out_dir "$SCRATCH/package" "$OUT/full_card.xsa" "$AIE_LIBADF" -o "$SCRATCH/full_card.xclbin"
    cp "$SCRATCH/full_card.xclbin" "$OUT/full_card.xclbin"
    finish xclbin
fi
cat "$OUT/summary.txt"
echo "== built $OUT/full_card.xclbin"
