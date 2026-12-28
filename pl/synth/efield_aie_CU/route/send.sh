#!/bin/bash
# send.sh <run_name> [kernel_freq_hz] [hls_freq_hz]: run in WSL from the worktree root. Tars the working tree's pl/ and
# host/sw_flat/ (tracked and untracked-not-ignored files, so uncommitted work goes too) to
# build02:/pub/scratch/msears/<run_name> and launches build.sh there, detached, under krenew. OOC_ONLY=1 stops after
# the C-synthesis + out-of-context synthesis; SKIP_OOC=1 goes straight to the routed link. GIT_DIR/GIT_WORK_TREE: WSL git cannot follow this worktree's
# Windows-path .git file. Adapted from synth/density_CU/route/send.sh. Meow.
set -e
host=${BUILD_HOST:-build02}
name=$1; freq=${2:-250000000}; hls_freq=${3:-300000000}
wt=$(basename "$PWD")
export GIT_DIR=${GIT_DIR:-/home/msears/phd/AIEplace/.git/worktrees/$wt} GIT_WORK_TREE=$PWD
tmp=$(mktemp -d)
git ls-files -co --exclude-standard pl host/sw_flat aie | grep -v '/build/' | tar cf $tmp/$name.tar -T -
echo "source: working tree of $wt at $(git rev-parse --short HEAD) (+ uncommitted)"
remote=/pub/scratch/msears/$name
timeout 60 ssh -o BatchMode=yes $host "mkdir -p $remote"
timeout 300 scp -q $tmp/$name.tar $host:$remote/
rm -rf $tmp
timeout 120 ssh -o BatchMode=yes $host "cd $remote && tar xf $name.tar && rm $name.tar && echo $(git rev-parse HEAD) > source_rev && \
  cp \${KRB5CCNAME#FILE:} /tmp/krb5cc_efa_$name && \
  { KRB5CCNAME=FILE:/tmp/krb5cc_efa_$name OOC_ONLY=${OOC_ONLY:-0} SKIP_OOC=${SKIP_OOC:-0} setsid nohup krenew -K 30 -- bash pl/synth/efield_aie_CU/route/build.sh $remote $freq $hls_freq > nohup.out 2>&1 < /dev/null & } ; echo launched $name"
