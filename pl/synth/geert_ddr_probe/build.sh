#!/usr/bin/env bash
# build.sh -- builds ddr_probe (Geert's field-solve DDR traffic alone, ddr_probe.cpp) and efield_ddr_probe (efield_CU's,
# efield_ddr_probe.cpp) into one PL-only xclbin for the VCK5000, Vitis 2022.2: v++ -c -> .xo; v++ -l -> .xsa;
# v++ -p. No AIE. Run on build02 (#45).
#   bash pl/synth/geert_ddr_probe/build.sh
# Outputs in OUT (default build/geert_ddr_probe/hw), Vivado's temps in SCRATCH; the .xsa and .xclbin are written in
# SCRATCH and copied, as efield_card/build.sh. Each step leaves <step>.done and is skipped on a rerun. Meow.
set -euo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
REPO=$(realpath "$HERE/../../..")
OUT=$(realpath -m "${OUT:-$REPO/build/geert_ddr_probe/hw}")
SCRATCH=$(realpath -m "${SCRATCH:-$OUT/scratch}")
VITIS=${VITIS:-/tools/Xilinx/Vitis/2022.2}
PLATFORM_NAME=xilinx_vck5000_gen4x8_qdma_2_202220_1
FREQ_HZ=300000000   # his kernel ran at 300 MHz (REPORT_45_field_compare). Meow.
JOBS=${JOBS:-8}

if [[ -z "${PLATFORM:-}" ]]; then
    for dir in /opt/xilinx/platforms "$HOME/xilinx_local/opt/xilinx/platforms"; do
        [[ -f "$dir/$PLATFORM_NAME/$PLATFORM_NAME.xpfm" ]] && PLATFORM=$dir/$PLATFORM_NAME/$PLATFORM_NAME.xpfm && break
    done
fi
[[ -n "${PLATFORM:-}" ]] || { echo "no $PLATFORM_NAME.xpfm found; set PLATFORM"; exit 1; }
set +u; source "$VITIS/settings64.sh"; set -u
PATH=$(echo "$PATH" | tr ':' '\n' | grep -v '^/mnt/' | paste -sd:)
mkdir -p "$OUT" "$SCRATCH"
[[ -d "$OUT/hls_include" ]] || cp -r "${VITIS/\/Vitis\//\/Vitis_HLS\/}/include" "$OUT/hls_include"
VPP=(v++ -t hw --platform "$PLATFORM" --temp_dir "$SCRATCH/_x" --log_dir "$OUT/logs" --report_dir "$OUT/reports")

step() { [[ -f "$OUT/$1.done" ]] && { echo "== $1: done already"; return 1; }; echo "== $1: $(date)"; }

if step xo; then
    "${VPP[@]}" -c -k ddr_probe --hls.clock "$FREQ_HZ:ddr_probe" "$HERE/ddr_probe.cpp" -o "$OUT/ddr_probe.xo"
    "${VPP[@]}" -c -k efield_ddr_probe --hls.clock "$FREQ_HZ:efield_ddr_probe" "$HERE/efield_ddr_probe.cpp" \
        -o "$OUT/efield_ddr_probe.xo"
    date > "$OUT/xo.done"
fi
if step xsa; then
    "${VPP[@]}" -l --vivado.impl.jobs "$JOBS" --vivado.synth.jobs "$JOBS" --clock.freqHz "$FREQ_HZ:ddr_probe_1" \
        --clock.freqHz "$FREQ_HZ:efield_ddr_probe_1" "$OUT/ddr_probe.xo" "$OUT/efield_ddr_probe.xo" -o "$SCRATCH/ddr_probe.xsa"
    cp "$SCRATCH/ddr_probe.xsa" "$OUT/ddr_probe.xsa"
    date > "$OUT/xsa.done"
fi
if step xclbin; then
    "${VPP[@]}" -p --package.out_dir "$SCRATCH/package" "$OUT/ddr_probe.xsa" -o "$SCRATCH/ddr_probe.xclbin"
    cp "$SCRATCH/ddr_probe.xclbin" "$OUT/ddr_probe.xclbin"
    date > "$OUT/xclbin.done"
fi
echo "== built $OUT/ddr_probe.xclbin"
