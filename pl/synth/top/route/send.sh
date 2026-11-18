#!/bin/bash
# send.sh <run_name> [kernel_freq_hz] [hls_freq_hz]: run in WSL from the worktree root (GIT_DIR set). Exports the
# worktree's tracked state (uncommitted edits included, via a dangling `git stash create` commit) of pl/ and host/sw_flat/
# to build02:/pub/scratch/msears/<run_name> and launches synth/top/route/build.sh there, detached, under krenew.
# REV=<commit> sends that commit; PBLOCKS=1, POST_PHYS_OPT=1, FLOAT=1, PLACE_DIRECTIVE pass through. Copy of bin_density_CU's. Meow.
set -e
host=${BUILD_HOST:-build02}   # build01 refused logins from 2026-11-12 22:51. Meow.
name=$1; freq=${2:-250000000}; hls_freq=${3:-400000000}
rev=${REV:-$(git stash create)}; rev=${rev:-$(git rev-parse HEAD)}
tmp=$(mktemp -d)
git archive --format=tar $rev pl host/sw_flat > $tmp/$name.tar
echo "source: $rev (HEAD $(git rev-parse --short HEAD))"
remote=/pub/scratch/msears/$name
timeout 60 ssh -o BatchMode=yes $host "mkdir -p $remote"
timeout 300 scp -q $tmp/$name.tar $host:$remote/
rm -rf $tmp
timeout 120 ssh -o BatchMode=yes $host "cd $remote && tar xf $name.tar && rm $name.tar && echo $rev > source_rev && \
  cp \${KRB5CCNAME#FILE:} /tmp/krb5cc_ft_$name && \
  { KRB5CCNAME=FILE:/tmp/krb5cc_ft_$name PBLOCKS=${PBLOCKS:-0} POST_PHYS_OPT=${POST_PHYS_OPT:-0} FLOAT=${FLOAT:-0} PLACE_DIRECTIVE=${PLACE_DIRECTIVE:-} setsid nohup krenew -K 30 -- bash pl/synth/top/route/build.sh $remote $freq $hls_freq > nohup.out 2>&1 < /dev/null & } ; echo launched $name"
