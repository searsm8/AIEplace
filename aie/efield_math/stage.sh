#!/usr/bin/env bash
# stage.sh <name> [command ...] -- run in WSL from the worktree root. Copies the working tree (tracked and
# untracked-not-ignored files, so uncommitted work goes too) of aie/, pl/, host/sw_flat, host/src and what they build
# against to build02:/pub/scratch/msears/<name>, links the three check designs from ~/AIEplace there, and, given a
# command, runs it in that tree detached under krenew (log <name>/run.log, exit code <name>/run.done).
# GIT_DIR/GIT_WORK_TREE: WSL git cannot follow this worktree's Windows-path .git file (efield_CU/route/send.sh). Meow.
set -euo pipefail
host=${BUILD_HOST:-build02}
name=$1; shift
wt=$(basename "$PWD")
export GIT_DIR=${GIT_DIR:-/home/msears/phd/AIEplace/.git/worktrees/$wt} GIT_WORK_TREE=$PWD
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
git ls-files -co --exclude-standard aie pl host/sw_flat host/src third_party/tabulate/include vck5000/tools \
    vck5000/test/regress/configs | grep -v '/build/' | tar cf "$tmp/stage.tar" -T -
remote=/pub/scratch/msears/$name
echo "source: working tree of $wt at $(git rev-parse --short HEAD) (+ uncommitted) -> $host:$remote"
timeout 60 ssh -o BatchMode=yes "$host" "mkdir -p $remote"
timeout 300 scp -q "$tmp/stage.tar" "$host:$remote/"
timeout 120 ssh -o BatchMode=yes "$host" "cd $remote && tar xf stage.tar && rm stage.tar && echo $(git rev-parse HEAD) > source_rev \
  && mkdir -p host/benchmarks && for s in ispd2005 ispd2015 mms; do ln -sfn ~/AIEplace/host/benchmarks/\$s host/benchmarks/\$s; done"
[[ $# -gt 0 ]] || { echo "staged"; exit 0; }
cmd=$(printf '%q ' "$@")
timeout 120 ssh -o BatchMode=yes "$host" "cd $remote && rm -f run.done && cp \${KRB5CCNAME#FILE:} /tmp/krb5cc_efm_$name && \
  { KRB5CCNAME=FILE:/tmp/krb5cc_efm_$name setsid nohup krenew -K 30 -- bash -c '$cmd > run.log 2>&1; echo \$? > run.done' < /dev/null > /dev/null 2>&1 & } ; echo launched $name"
