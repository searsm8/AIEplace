#!/usr/bin/env bash
# stage_host.sh -- run in WSL from the worktree root, once build02 is open. No card. Copies what the card host needs to
# build02:~/full_card_host (vck shares that home): this working tree's sources, the gradient mover's sources at its
# commit (the stage has no git history), HLS's ap_int headers, and full_card.xclbin, its sha256 checked before and after
# the copy. Then prints what the xclbin says of itself: each kernel's clock and arguments, to hold against
# placer_pl_loop.cpp's binding tables. GIT_DIR: WSL git cannot follow the worktree's Windows-path .git file.
# From placer_pl/stage.sh. Meow.
set -euo pipefail
host=${DEST_HOST:-build02}
dest=full_card_host
XCLBIN_SOURCE=${XCLBIN_SOURCE:-/pub/scratch/msears/full_card_12/build/full_card.xclbin}
source pl/synth/full_card/xclbin.sha256.sh
wt=$(basename "$PWD")
export GIT_DIR=${GIT_DIR:-/home/msears/phd/AIEplace/.git/worktrees/$wt} GIT_WORK_TREE=$PWD
make -C host/sw_flat build/wa_mover_model.o > /dev/null   # exports build/wa_mover_src. Meow.
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
git ls-files -co --exclude-standard pl host/sw_flat host/src third_party/tabulate/include vck5000/tools \
    vck5000/test/regress/configs | grep -v '/build/' | tar cf "$tmp/stage.tar" -T -
tar rf "$tmp/stage.tar" host/sw_flat/build/wa_mover_src
timeout 300 scp -o BatchMode=yes -q "$tmp/stage.tar" "$host:/tmp/$dest.tar"
timeout 110 ssh -o BatchMode=yes "$host" bash --norc -s <<REMOTE
set -euo pipefail
mkdir -p ~/$dest/host/benchmarks && cd ~/$dest && tar xf /tmp/$dest.tar && rm /tmp/$dest.tar
echo "$(git rev-parse HEAD) + working tree" > STAGED_FROM
for s in ispd2005 ispd2015; do ln -sfn ~/AIEplace/host/benchmarks/\$s host/benchmarks/\$s; done
for d in ispd2015/mgc_fft_a ispd2005/adaptec1 ispd2005/bigblue4; do test -d host/benchmarks/\$d/ || { echo "missing benchmark \$d"; exit 1; }; done
[[ -d hls_include ]] || cp -r /tools/Xilinx/Vitis_HLS/2022.2/include hls_include
echo "$XCLBIN_SHA256  $XCLBIN_SOURCE" | sha256sum -c -
[[ -f full_card.xclbin ]] || cp "$XCLBIN_SOURCE" full_card.xclbin
echo "$XCLBIN_SHA256  full_card.xclbin" | sha256sum -c -
XCLBINUTIL=\$(ls /opt/xilinx/xrt/bin/xclbinutil /tools/Xilinx/Vitis/2022.2/bin/xclbinutil 2>/dev/null | head -1)
\$XCLBINUTIL --info --input full_card.xclbin > xclbin_info.txt
grep -E '^ *(Kernel|Clock|Frequency|Name|Definition|Signature|Argument|Memory):' xclbin_info.txt
REMOTE
echo "staged to $host:~/$dest"
