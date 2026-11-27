#!/usr/bin/env bash
# stage.sh -- run in WSL from the worktree root. Copies the working tree (tracked and untracked-not-ignored files, so
# uncommitted work goes too) of what the build and the card host need to DEST_HOST:~/DEST (default build02:
# ~/placer_pl; vck shares that home), links the benchmarks to ~/AIEplace's copy there (adding any of the three designs
# it lacks), and launches build.sh detached under krenew with Vivado's temps in /pub/scratch. LAUNCH=0 copies only;
# BUILD_ARGS are passed to build.sh's environment (e.g. "STOP_AFTER=xo_field PLACER_FREQ_HZ=230000000"). GIT_DIR /
# GIT_WORK_TREE: WSL git cannot follow this worktree's Windows-path .git file. From density_kernel/stage.sh. Meow.
set -euo pipefail
host=${DEST_HOST:-build02}
dest=${DEST:-placer_pl}
wt=$(basename "$PWD")
export GIT_DIR=${GIT_DIR:-/home/msears/phd/AIEplace/.git/worktrees/$wt} GIT_WORK_TREE=$PWD
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
git ls-files -co --exclude-standard pl host/sw_flat host/src third_party/tabulate/include vck5000/tools \
    vck5000/test/regress/configs | grep -v '/build/' | tar cf "$tmp/stage.tar" -T -
rev="$(git rev-parse --short HEAD) (+ uncommitted)"
echo "source: working tree of $wt at $rev"
timeout 300 scp -q "$tmp/stage.tar" "$host:/tmp/$dest.tar"
for design in ispd2005/adaptec1 ispd2005/bigblue4 ispd2015/mgc_fft_a; do
    timeout 60 ssh -o BatchMode=yes "$host" "test -d ~/AIEplace/host/benchmarks/$design" \
        || timeout 600 scp -rq "host/benchmarks/$design" "$host:AIEplace/host/benchmarks/$(dirname $design)/"
done
timeout 120 ssh -o BatchMode=yes "$host" "mkdir -p ~/$dest && cd ~/$dest && tar xf /tmp/$dest.tar && rm /tmp/$dest.tar \
  && echo '$rev' > STAGED_FROM && mkdir -p host/benchmarks && for s in ispd2005 ispd2015 mms; do ln -sfn ~/AIEplace/host/benchmarks/\$s host/benchmarks/\$s; done"
[[ ${LAUNCH:-1} == 1 ]] || { echo "staged to $host:~/$dest"; exit 0; }
timeout 120 ssh -o BatchMode=yes "$host" "cd ~/$dest && cp \${KRB5CCNAME#FILE:} /tmp/krb5cc_pp_$dest && \
  { KRB5CCNAME=FILE:/tmp/krb5cc_pp_$dest SCRATCH=/pub/scratch/msears/$dest ${BUILD_ARGS:-} setsid nohup krenew -K 30 -- \
    bash pl/synth/placer_pl/build.sh > build.log 2>&1 < /dev/null & } ; echo launched $dest on $host"
