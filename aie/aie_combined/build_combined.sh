#!/usr/bin/env bash
# build_combined.sh -- run in WSL from the worktree root. Stages this tree on build02 (aie/efield_math/stage.sh), adds
# the WA-gradient sources from branch claude/aie-hpwl-grad-38318e at WA_REV (aie/wa_group/src and the two format
# headers it uses, into wa/), and runs aiecompiler --target=hw on combined_graph.cpp there, detached.
# Result in build02:/pub/scratch/msears/<name>/build/combined (libadf.a, Work/, aiecompiler.log); run.done = exit code.
# CARD=1 then links both PL movers into an xclbin (pl/synth/combined_card/build.sh, build/combined_card).
#   [EXTRA_DEFS="-DWA_BANDS"] [CARD=1] bash aie/aie_combined/build_combined.sh [name]
# Meow.
set -euo pipefail
name=${1:-aie_combined_$(date +%Y%m%d_%H%M)}
WA_REV=${WA_REV:-af43960}   # WA mover met 250 MHz alone at 5c8e1c7; af43960 makes its 8 AIE streams separate
                             # parameters (XRT 2.18 rejects array arg ids); aie/wa_group as at 33614db. Meow.
remote=/pub/scratch/msears/$name
bash aie/efield_math/stage.sh "$name"
# wa/format goes first on the AIE include path with only the two headers the wa_group kernels need, so no other header
# of that branch can shadow this one's; wa/pl (that branch's pl/src and PL mover kit) is for the card build. Meow.
git --git-dir=/home/msears/phd/AIEplace/.git archive --prefix=wa/ "$WA_REV" \
    aie/wa_group/src pl/src pl/synth/hpwl_gradient_aie_CU |
    ssh -o BatchMode=yes build02 "cd $remote && tar xf - && mv wa/aie/wa_group/src wa/src && rm -rf wa/aie && mkdir -p wa/format \
      && cp wa/pl/src/format/wa_group_format.hpp wa/pl/src/format/pin_record.hpp wa/format/ && echo $WA_REV > wa/source_rev"
{ echo "EXTRA_DEFS='${EXTRA_DEFS:-}'"; echo "CARD='${CARD:-}'"; cat <<'EOF'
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
[[ -z "$CARD" ]] || bash "$REPO/pl/synth/combined_card/build.sh"
EOF
} > /tmp/combined_cmd_$$.sh
scp -q /tmp/combined_cmd_$$.sh build02:$remote/combined_cmd.sh && rm /tmp/combined_cmd_$$.sh
timeout 120 ssh -o BatchMode=yes build02 "cd $remote && rm -f run.done && cp \${KRB5CCNAME#FILE:} /tmp/krb5cc_efm_$name && \
  { KRB5CCNAME=FILE:/tmp/krb5cc_efm_$name setsid nohup krenew -K 30 -- bash -c 'bash combined_cmd.sh > run.log 2>&1; echo \$? > run.done' < /dev/null > /dev/null 2>&1 & } ; echo launched $name"
