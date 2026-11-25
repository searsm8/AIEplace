#!/usr/bin/env bash
# build.sh -- builds efield_ddr_probe2 (efield_CU's DDR traffic at 5a0f79a on one or two port pairs,
# efield_ddr_probe2.cpp) into a PL-only xclbin for the VCK5000, Vitis 2022.2: v++ -c -> .xo; v++ -l -> .xsa; v++ -p.
# No AIE. Run on build02 (#45). Same flow as geert_ddr_probe/build.sh.
#   bash pl/synth/efield_ddr_probe2/build.sh
# Outputs in OUT (default build/efield_ddr_probe2/hw), Vivado's temps in SCRATCH. Each step leaves <step>.done and is
# skipped on a rerun. Meow.
set -euo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
REPO=$(realpath "$HERE/../../..")
OUT=$(realpath -m "${OUT:-$REPO/build/efield_ddr_probe2/hw}")
SCRATCH=$(realpath -m "${SCRATCH:-$OUT/scratch}")
VITIS=${VITIS:-/tools/Xilinx/Vitis/2022.2}
PLATFORM_NAME=xilinx_vck5000_gen4x8_qdma_2_202220_1
FREQ_HZ=300000000   # efield_card's kernel runs at 300 MHz (v++ log). Meow.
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
    "${VPP[@]}" -c -k efield_ddr_probe2 --hls.clock "$FREQ_HZ:efield_ddr_probe2" "$HERE/efield_ddr_probe2.cpp" \
        -D PROBE_RD_OUTSTANDING="${RD_OUTSTANDING:-16}" -D PROBE_WR_OUTSTANDING="${WR_OUTSTANDING:-32}" \
        -o "$OUT/efield_ddr_probe2.xo"
    date > "$OUT/xo.done"
fi
if step xsa; then
    "${VPP[@]}" -l --vivado.impl.jobs "$JOBS" --vivado.synth.jobs "$JOBS" --clock.freqHz "$FREQ_HZ:efield_ddr_probe2_1" \
        "$OUT/efield_ddr_probe2.xo" -o "$SCRATCH/efield_ddr_probe2.xsa"
    cp "$SCRATCH/efield_ddr_probe2.xsa" "$OUT/efield_ddr_probe2.xsa"
    date > "$OUT/xsa.done"
fi
if step xclbin; then
    "${VPP[@]}" -p --package.out_dir "$SCRATCH/package" "$OUT/efield_ddr_probe2.xsa" -o "$SCRATCH/efield_ddr_probe2.xclbin"
    cp "$SCRATCH/efield_ddr_probe2.xclbin" "$OUT/efield_ddr_probe2.xclbin"
    date > "$OUT/xclbin.done"
fi
echo "== built $OUT/efield_ddr_probe2.xclbin"
