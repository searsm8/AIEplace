#!/bin/bash
# send.sh <run_name>: run in WSL from the worktree root. Exports the tracked tree (uncommitted edits included, via a
# dangling `git stash create` commit; the shared stash stack is not touched) of pl/ to build:/pub/scratch/msears/<run_name>
# and launches build.sh there, detached under krenew (tickets live 1 h; the ssh session's dies with it). Environment
# (CARD, MOVERS, KERNEL_FREQ_HZ, ...) is passed through by name. From density_CU/route/send.sh. Meow.
set -e
host=${BUILD_HOST:-build02}
name=$1
rev=${REV:-$(git stash create)}; rev=${rev:-$(git rev-parse HEAD)}
tmp=$(mktemp -d)
git archive --format=tar $rev pl > $tmp/$name.tar
echo "source: $rev (HEAD $(git rev-parse --short HEAD))"
remote=/pub/scratch/msears/$name
pass=""
for var in CARD MOVERS AIE_LIBADF WA_NOC_QOS KERNEL_FREQ_HZ UPDATE_FREQ_HZ UPDATE_HLS_FREQ_HZ UPDATE_DEFINES DENSITY_HLS_FREQ_HZ JOBS PLACE_ONLY PLACE_DIRECTIVE FIELD_FROM_SOURCE; do
    [ -n "${!var:-}" ] && pass="$pass $var=${!var}"
done
timeout 60 ssh -o BatchMode=yes $host "mkdir -p $remote"
timeout 300 scp -q $tmp/$name.tar $host:$remote/
rm -rf $tmp
timeout 120 ssh -o BatchMode=yes $host "cd $remote && tar xf $name.tar && rm $name.tar && echo $rev > source_rev && \
  cp \${KRB5CCNAME#FILE:} /tmp/krb5cc_fc_$name && \
  { env KRB5CCNAME=FILE:/tmp/krb5cc_fc_$name HOME=$remote OUT=$remote/build $pass setsid nohup krenew -K 30 -- \
    bash pl/synth/full_card/build.sh > build.log 2>&1 < /dev/null & } ; echo launched $name"
