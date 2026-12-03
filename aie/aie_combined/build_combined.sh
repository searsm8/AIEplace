#!/usr/bin/env bash
# build_combined.sh -- run in WSL from the worktree root. Stages this tree on build02 (aie/efield_math/stage.sh), adds
# the WA-gradient sources from branch claude/aie-hpwl-grad-38318e at WA_REV (aie/wa_group/src and the two format
# headers it uses, into wa/), and runs aiecompiler --target=hw on combined_graph.cpp there, detached.
# Result in build02:/pub/scratch/msears/<name>/build/combined (libadf.a, Work/, aiecompiler.log); run.done = exit code.
#   [EXTRA_DEFS="-DWA_BANDS"] bash aie/aie_combined/build_combined.sh [name]
# Meow.
set -euo pipefail
name=${1:-aie_combined_$(date +%Y%m%d_%H%M)}
WA_REV=${WA_REV:-f23c587}
remote=/pub/scratch/msears/$name
bash aie/efield_math/stage.sh "$name"
# wa/ goes first on the include path: the wa_group kernels need that branch's format headers. Meow.
git --git-dir=/home/msears/phd/AIEplace/.git archive --prefix=wa/ "$WA_REV" \
    aie/wa_group/src pl/src/format/wa_group_format.hpp pl/src/format/pin_record.hpp |
    ssh -o BatchMode=yes build02 "cd $remote && tar xf - && mv wa/aie/wa_group/src wa/src && mv wa/pl/src/format wa/format && rm -rf wa/aie wa/pl && echo $WA_REV > wa/source_rev"
{ echo "EXTRA_DEFS='${EXTRA_DEFS:-}'"; cat <<'EOF'
set -euo pipefail
REPO=$PWD
OUT=$REPO/build/combined
DSPLIB=/tools/Xilinx/Model_Composer/2022.2/tps/xf_dsp
set +u; source /tools/Xilinx/Vitis/2022.2/settings64.sh; set -u
PLATFORM=/opt/xilinx/platforms/xilinx_vck5000_gen4x8_qdma_2_202220_1/xilinx_vck5000_gen4x8_qdma_2_202220_1.xpfm
mkdir -p "$OUT" && cd "$OUT"
# wa_group's per-tile code includes src/<kernel>.h relative to the workdir's parent (C9's note). Meow.
ln -sfn "$REPO/wa/src" src
aiecompiler --target=hw --platform="$PLATFORM" --include="$REPO/wa/src" --include="$REPO/wa" \
    --include="$REPO/aie/efield_math" --include="$REPO/pl/src" --include="$XILINX_VITIS/aietools/include" \
    --include="$DSPLIB/L1/include/aie" --include="$DSPLIB/L1/src/aie" --include="$DSPLIB/L1/tests/aie/inc" \
    --include="$DSPLIB/L1/tests/aie/src" --include="$DSPLIB/L2/include/aie" --include="$DSPLIB/L2/tests/aie/common/inc" \
    ${EXTRA_DEFS:+--Xpreproc="$EXTRA_DEFS"} --stacksize=2048 --workdir="$OUT/Work" "$REPO/aie/aie_combined/combined_graph.cpp" --output-archive "$OUT/libadf.a" \
    > aiecompiler.log 2>&1 || { tail -40 aiecompiler.log; exit 1; }
echo "== built $OUT/libadf.a"
EOF
} > /tmp/combined_cmd_$$.sh
scp -q /tmp/combined_cmd_$$.sh build02:$remote/combined_cmd.sh && rm /tmp/combined_cmd_$$.sh
timeout 120 ssh -o BatchMode=yes build02 "cd $remote && rm -f run.done && cp \${KRB5CCNAME#FILE:} /tmp/krb5cc_efm_$name && \
  { KRB5CCNAME=FILE:/tmp/krb5cc_efm_$name setsid nohup krenew -K 30 -- bash -c 'bash combined_cmd.sh > run.log 2>&1; echo \$? > run.done' < /dev/null > /dev/null 2>&1 & } ; echo launched $name"
