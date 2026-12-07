#!/usr/bin/env bash
# build.sh -- links both AIE modules into one xclbin on build02 (#45), in a run dir that aie/aie_combined/build_combined.sh
# staged and compiled (CARD=1 there runs this after aiecompiler):
#   build/combined/libadf.a      the combined graph (field math cols 0-11, WA gradient cols 12-49)
#   wa/pl                        claude/aie-hpwl-grad's pl/src and pl/synth/hpwl_gradient_aie_CU at WA_REV
# v++ -c both PL movers (each with its own kit's HLS clock and defines) -> v++ -l (link.ini) -> v++ -p.
# Frequency scaling does not rescue a miss: the kernel clock is an unscalable system clock, so a failing WNS stops the link
# at write_device_image (aie_card_1 at 250 MHz: -1.390 ns, 2026-12-04). Lower KERNEL_FREQ_HZ instead. Outputs in
# build/combined_card; each step leaves <step>.done. Meow.
set -euo pipefail
REPO=$(realpath "$(dirname "${BASH_SOURCE[0]}")/../../..")
OUT=$REPO/build/combined_card
SCRATCH=$OUT/scratch
KERNEL_FREQ_HZ=${KERNEL_FREQ_HZ:-250000000}
WA_TILES_PER_PLIO=${WA_TILES_PER_PLIO:-28}
JOBS=${JOBS:-8}
set +u; source /tools/Xilinx/Vitis/2022.2/settings64.sh; set -u
PATH=$(echo "$PATH" | tr ':' '\n' | grep -v '^/mnt/' | paste -sd:)
PLATFORM=/opt/xilinx/platforms/xilinx_vck5000_gen4x8_qdma_2_202220_1/xilinx_vck5000_gen4x8_qdma_2_202220_1.xpfm
LIBADF=$REPO/build/combined/libadf.a
WA_KIT=$REPO/wa/pl/synth/hpwl_gradient_aie_CU
KIT=$REPO/pl/synth/combined_card
VPP=(v++ -t hw --platform "$PLATFORM" --temp_dir "$SCRATCH/_x" --log_dir "$OUT/logs" --report_dir "$OUT/reports")
mkdir -p "$OUT" "$SCRATCH"
[[ -f $LIBADF ]] || { echo "no $LIBADF: run build_combined.sh first"; exit 1; }

step() { [[ -f "$OUT/$1.done" ]] && { echo "== $1: done already"; return 1; }; echo "== $1: $(date)"; }
finish() { date > "$OUT/$1.done"; }

if step field_xo; then
    "${VPP[@]}" -c --hls.jobs "$JOBS" -I "$REPO/pl/src" -k efield_aie_CU_top --hls.clock 300000000:efield_aie_CU_top \
        "$REPO/pl/synth/efield_aie_CU/efield_aie_CU_top.cpp" -o "$OUT/efield_aie_CU_top.xo"
    finish field_xo
fi
if step wa_xo; then
    "${VPP[@]}" -c -I "$REPO/wa/pl/src" -DPL_AIE_TILES_PER_PLIO="$WA_TILES_PER_PLIO" -k hpwl_gradient_aie_CU_top \
        --hls.clock 400000000:hpwl_gradient_aie_CU_top "$WA_KIT/hpwl_gradient_aie_CU_top.cpp" -o "$OUT/hpwl_gradient_aie_CU_top.xo"
    finish wa_xo
fi
if step xsa; then
    # The WA kit's NoC bandwidth requests (keyed by its kernel's m_axi bundles, so the field kernel is untouched). Post-route
    # phys_opt is how the WA mover met 250 MHz alone (its route 11: -0.001 -> +0.006 ns). Meow.
    "${VPP[@]}" -l --save-temps --vivado.impl.jobs "$JOBS" --vivado.synth.jobs "$JOBS" --config "$KIT/link.ini" \
        --clock.freqHz "$KERNEL_FREQ_HZ:efield_aie_CU_top_1" --clock.freqHz "$KERNEL_FREQ_HZ:hpwl_gradient_aie_CU_top_1" \
        --vivado.prop "run.impl_1.STEPS.OPT_DESIGN.TCL.PRE=$KIT/no_bufg.tcl" \
        --vivado.prop run.impl_1.STEPS.POST_ROUTE_PHYS_OPT_DESIGN.IS_ENABLED=true \
        --advanced.param "compiler.userPostSysLinkOverlayTcl=$WA_KIT/noc_qos.tcl" \
        "$OUT/efield_aie_CU_top.xo" "$OUT/hpwl_gradient_aie_CU_top.xo" "$LIBADF" -o "$SCRATCH/combined_card.xsa"
    cp "$SCRATCH/combined_card.xsa" "$OUT/combined_card.xsa"
    finish xsa
fi
if step xclbin; then
    "${VPP[@]}" -p --package.out_dir "$SCRATCH/package" "$OUT/combined_card.xsa" "$LIBADF" -o "$SCRATCH/combined_card.xclbin"
    cp "$SCRATCH/combined_card.xclbin" "$OUT/combined_card.xclbin"
    xclbinutil --info --input "$OUT/combined_card.xclbin" > "$OUT/xclbin_info.txt" 2>&1 || true
    finish xclbin
fi
grep -iE 'clock|freq' "$OUT/xclbin_info.txt" | head -12 || true
echo "== built $OUT/combined_card.xclbin"
