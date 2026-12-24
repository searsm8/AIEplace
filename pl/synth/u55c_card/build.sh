#!/usr/bin/env bash
# build.sh -- place and route the PL-only design for the Alveo U55C (#45), on build02, Vitis 2022.2. Four kernels and
# the FFT stand-in (link.ini); no AIE. Five v++ -c side by side, then one link per clock in FREQS_MHZ, side by side.
#
#   bash pl/synth/u55c_card/build.sh        OUT (build/u55c_card), FREQS_MHZ ("200 250"), JOBS per link (4),
#                                           PLACE_DIRECTIVE (Default)
#
# The link stops after place and route (--to_step): NO xclbin is written, since the stand-in is not an FFT.
# The gradient is R24n32 (-DPL_SLOT_BITS=32, two words per URAM row). WNS is reported as routed, with no v++ clock
# rescaling. Results: OUT/<MHz>/analysis/. A finished step leaves a .done and is skipped on a rerun. Meow.
set -euo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
REPO=$(realpath "$HERE/../../..")
OUT=$(realpath -m "${OUT:-$REPO/build/u55c_card}")
FREQS_MHZ=${FREQS_MHZ:-200 250}
JOBS=${JOBS:-4}
PLACE_DIRECTIVE=${PLACE_DIRECTIVE:-Default}
PLATFORM=${PLATFORM:-/opt/xilinx/platforms/xilinx_u55c_gen3x16_xdma_3_202210_1/xilinx_u55c_gen3x16_xdma_3_202210_1.xpfm}
export XILINXD_LICENSE_FILE=${XILINXD_LICENSE_FILE:-2100@hacc-lic-01.inf.ethz.ch}
set +u; source /tools/Xilinx/Vitis/2022.2/settings64.sh; set -u
mkdir -p "$OUT"

compile() {   # compile <kernel> <source> <hls MHz> [options...]
    local kernel=$1 source=$2 mhz=$3; shift 3
    [[ -f $OUT/$kernel.done ]] && return 0
    v++ -t hw --platform "$PLATFORM" --temp_dir "$OUT/xo/_x_$kernel" --log_dir "$OUT/xo/logs_$kernel" \
        --report_dir "$OUT/xo/reports_$kernel" -c --hls.jobs 2 -I "$REPO/pl/src" -k "$kernel" \
        --hls.clock "${mhz}000000:$kernel" "$@" "$REPO/pl/$source" -o "$OUT/$kernel.xo" > "$OUT/$kernel.log" 2>&1 \
        || { echo "== $kernel: v++ -c FAILED ($OUT/$kernel.log)"; return 1; }
    date > "$OUT/$kernel.done"; echo "== $kernel compiled $(date)"
}
# update_CU at 250 as full_card, the rest at 300: the schedules the plan's HLS and Vivado areas were made with. Meow.
PRE_TCL=(--hls.pre_tcl "$REPO/pl/synth/placer_pl/placer_hls_pre.tcl")
compile update_CU        src/update_CU.cpp                   250 "${PRE_TCL[@]}" & pids=($!)
compile hpwl_gradient_pl src/hpwl_gradient_pl.cpp            300 "${PRE_TCL[@]}" -DPL_WA_FIXED -DPL_SLOT_BITS=32 & pids+=($!)
compile density_CU_top   synth/density_CU/density_CU_top.cpp 300 & pids+=($!)
compile efield_CU_top    synth/efield_CU/efield_CU_top.cpp   300 & pids+=($!)
compile fft_loopback     synth/efield_CU/fft_loopback.cpp    300 & pids+=($!)
for pid in "${pids[@]}"; do wait "$pid" || exit 1; done

link() {   # link <MHz>: exits non-zero only if place and route itself failed, not if timing is missed
    local mhz=$1 dir=$OUT/$1
    mkdir -p "$dir/analysis"
    if [[ ! -f $dir/link.done ]]; then
        v++ -t hw --platform "$PLATFORM" --temp_dir "$dir/_x" --log_dir "$dir/logs" --report_dir "$dir/reports" \
            -l --to_step vpl.impl.post_route_phys_opt_design --save-temps --vivado.impl.jobs "$JOBS" --vivado.synth.jobs "$JOBS" \
            --config "$HERE/link.ini" --kernel_frequency "$mhz" \
            --advanced.param compiler.skipTimingCheckAndFrequencyScaling=1 \
            --vivado.prop "run.impl_1.STEPS.PLACE_DESIGN.ARGS.DIRECTIVE=$PLACE_DIRECTIVE" \
            --vivado.prop "run.impl_1.STEPS.PLACE_DESIGN.TCL.POST=$REPO/pl/synth/full_card/place_reports.tcl" \
            --vivado.prop run.impl_1.STEPS.POST_ROUTE_PHYS_OPT_DESIGN.IS_ENABLED=true \
            --vivado.prop run.impl_1.STEPS.POST_ROUTE_PHYS_OPT_DESIGN.ARGS.DIRECTIVE=AggressiveExplore \
            "$OUT"/{update_CU,hpwl_gradient_pl,density_CU_top,efield_CU_top,fft_loopback}.xo -o "$dir/u55c_card.xclbin" \
            > "$dir/link.log" 2>&1 || { echo "== $mhz MHz: link FAILED ($dir/link.log)"; return 1; }
        date > "$dir/link.done"
    fi
    local impl=$dir/_x/link/vivado/vpl/prj/prj.runs/impl_1 dcp
    dcp=$(ls "$impl"/*_postroute_physopt.dcp "$impl"/*_routed.dcp 2>/dev/null | head -1)
    (cd "$dir" && vivado -mode batch -nojournal -log analysis/vivado.log -source "$HERE/analyze.tcl" -tclargs "$dcp" "$dir/analysis") > /dev/null
    cp "$impl/runme.log" "$dir/analysis/impl_runme.log"
    echo "== $mhz MHz analysed $(date)"; cat "$dir/analysis/kernels.txt"
}
pids=()
for mhz in $FREQS_MHZ; do link "$mhz" & pids+=($!); done
failed=0; for pid in "${pids[@]}"; do wait "$pid" || failed=1; done
echo "== build.sh done, failed=$failed $(date)"
exit $failed
