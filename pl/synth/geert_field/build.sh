#!/usr/bin/env bash
# build.sh -- builds Geert's 96-lane field solve (origin/geert: AIE v2 graph, 96 x DSPLib FFT cascade 3, and PL
# v4_density_accelerator_96lanes) into an xclbin with Vitis 2022.2, his sources unchanged:
#   aiecompiler -> libadf.a;  v++ -c -> .xo;  his generate_link_cfg.py -d 96 -> link.cfg;  v++ -l -> .xsa;  v++ -p.
#
#   bash pl/synth/geert_field/build.sh [TARGET=hw|sw_emu] [STOP_AFTER=aie|xo|xsa]
#
# His sources: GEERT_SRC (a directory holding vck5000/aie/src/v2 and vck5000/pl/src/v4_density_accelerator_96lanes,
# what stage.sh puts in geert_src/), else git archive of GEERT_REV from this repo. DSPLib is 2022.2's own
# (Model_Composer/2022.2/tps/xf_dsp), not his submodule: his pin moved to the 2025.2 branch (a36dce8), and this
# platform only builds with 2022.2. Outputs land in OUT (default build/geert_field/<TARGET>); Vivado's temps in
# SCRATCH. Each step leaves <step>.done and is skipped on a rerun. Meow.
set -euo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
REPO=$(realpath "$HERE/../../..")
TARGET=${TARGET:-hw}
STOP_AFTER=${STOP_AFTER:-}
GEERT_REV=${GEERT_REV:-a36dce8}
OUT=$(realpath -m "${OUT:-$REPO/build/geert_field/$TARGET}")
SCRATCH=$(realpath -m "${SCRATCH:-$OUT/scratch}")
VITIS=${VITIS:-/tools/Xilinx/Vitis/2022.2}
DSPLIB=${DSPLIB:-/tools/Xilinx/Model_Composer/2022.2/tps/xf_dsp}
PLATFORM_NAME=xilinx_vck5000_gen4x8_qdma_2_202220_1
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
# The card host (run_card.sh) needs HLS's header-only types, and the card node has no Vitis 2022.2. Meow.
[[ -d "$OUT/hls_include" ]] || cp -r "${VITIS/\/Vitis\//\/Vitis_HLS\/}/include" "$OUT/hls_include"

SRC=$OUT/geert_src
if [[ -n "${GEERT_SRC:-}" ]]; then
    rm -rf "$SRC" && cp -r "$GEERT_SRC" "$SRC"
elif [[ ! -d "$SRC" ]]; then
    GIT_COMMON=$(git -C "$REPO" rev-parse --git-common-dir 2>/dev/null) || GIT_COMMON=${REPO%%/.claude/worktrees/*}/.git
    mkdir -p "$SRC"
    git --git-dir="$GIT_COMMON" archive "$GEERT_REV" vck5000/aie/src/v2 vck5000/pl/src/v4_density_accelerator_96lanes \
        | tar -x -C "$SRC"
fi
AIE_SRC=$SRC/vck5000/aie/src/v2/src
PL_SRC=$SRC/vck5000/pl/src/v4_density_accelerator_96lanes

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
        --include="$AIE_SRC" --include="$VITIS/aietools/include" \
        --include="$DSPLIB/L1/include/aie" --include="$DSPLIB/L1/src/aie" --include="$DSPLIB/L1/tests/aie/inc" \
        --include="$DSPLIB/L1/tests/aie/src" --include="$DSPLIB/L2/include/aie" --include="$DSPLIB/L2/tests/aie/common/inc" \
        --Xpreproc="-DPARTIALS_INSTANCES=1 -DDENSITY_CHANNELS=96" --stacksize=2048 \
        --workdir="$SCRATCH/Work" "$AIE_SRC/TopGraph.cpp" --output-archive "$OUT/libadf.a")
    finish aie
fi

if step xo; then
    "${VPP[@]}" -c --hls.jobs "$JOBS" -I "$PL_SRC/include" -k density_accelerator \
        "$PL_SRC/src/density_accelerator.cpp" "$PL_SRC/src/density_mm2s.cpp" "$PL_SRC/src/density_s2mm.cpp" \
        -o "$OUT/density_accelerator.xo"
    finish xo
fi

if step xsa; then
    python3 "$PL_SRC/generate_link_cfg.py" "$OUT/link.cfg" -d 96
    "${VPP[@]}" -l --vivado.impl.jobs "$JOBS" --vivado.synth.jobs "$JOBS" -I "$PL_SRC/include" --config "$OUT/link.cfg" \
        "$OUT/density_accelerator.xo" "$OUT/libadf.a" -o "$SCRATCH/geert_field.xsa"
    # v++ 2022.2 could not move its .xsa from scratch to the NFS home, yet exited 0 and deleted the routed run (6.5 h
    # lost, 2026-11-21). So it writes into scratch, and the copy home is ours and checked. Meow.
    cp "$SCRATCH/geert_field.xsa" "$OUT/geert_field.xsa"
    finish xsa
fi

if step xclbin; then
    "${VPP[@]}" -p --package.out_dir "$SCRATCH/package" "$OUT/geert_field.xsa" "$OUT/libadf.a" \
        -o "$SCRATCH/geert_field.xclbin"
    cp "$SCRATCH/geert_field.xclbin" "$OUT/geert_field.xclbin"
    [[ $TARGET == sw_emu ]] && (cd "$OUT" && emconfigutil --platform "$PLATFORM" --nd 1)
    xclbinutil --info --input "$OUT/geert_field.xclbin" > "$OUT/xclbin_info.txt" 2>&1 || true
    finish xclbin
fi
grep -iE 'clock|freq' "$OUT/xclbin_info.txt" | head -12 || true
echo "== built $OUT/geert_field.xclbin"
