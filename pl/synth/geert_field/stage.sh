#!/usr/bin/env bash
# stage.sh -- run in WSL. Copies a clean tree (git archive of REV, default this worktree's committed HEAD) plus
# Geert's sources (GEERT_REV: AIE v2 graph and PL v4, into geert_src/) to DEST_HOST:~/DEST (default build:~/geert_card;
# vck shares that home), so uncommitted edits elsewhere never reach the build. Then prints the next commands. Meow.
set -euo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
REPO=$(realpath "$HERE/../../..")
DEST_HOST=${DEST_HOST:-build}
DEST=${DEST:-geert_card}
GEERT_REV=${GEERT_REV:-a36dce8}

GIT_COMMON=$(git -C "$REPO" rev-parse --git-common-dir 2>/dev/null) || GIT_COMMON=${REPO%%/.claude/worktrees/*}/.git
WORKTREE_HEAD=$GIT_COMMON/worktrees/$(basename "$REPO")/HEAD
if [[ -z "${REV:-}" ]]; then
    REV=HEAD
    [[ -f "$WORKTREE_HEAD" ]] && REV=$(sed 's#^ref: ##' "$WORKTREE_HEAD")
fi
STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT
git --git-dir="$GIT_COMMON" archive "$REV" pl host/sw_flat/test host/src/common/include host/src/sw_only \
    | tar -x -C "$STAGE"
mkdir -p "$STAGE/geert_src"
git --git-dir="$GIT_COMMON" archive "$GEERT_REV" vck5000/aie/src/v2 vck5000/pl/src/v4_density_accelerator_96lanes \
    | tar -x -C "$STAGE/geert_src"
echo "$REV $(git --git-dir="$GIT_COMMON" rev-parse "$REV"), geert $GEERT_REV" > "$STAGE/STAGED_FROM"
tar -c -C "$STAGE" . | ssh "$DEST_HOST" "mkdir -p ~/$DEST && tar -x -C ~/$DEST"
echo "staged $(cat "$STAGE/STAGED_FROM") to $DEST_HOST:~/$DEST. Next:"
echo "  ssh $DEST_HOST 'cd ~/$DEST && GEERT_SRC=\$PWD/geert_src SCRATCH=/pub/scratch/\$USER/geert_field nohup bash pl/synth/geert_field/build.sh > build.log 2>&1 &'"
echo "  # ~2-3 h; done when ~/$DEST/build/geert_field/hw/xclbin.done exists. Then, with the card booked:"
echo "  ssh vck 'cd ~/$DEST && bash pl/synth/geert_field/run_card.sh'"
