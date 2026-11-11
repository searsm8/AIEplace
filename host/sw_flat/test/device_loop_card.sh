#!/usr/bin/env bash
# device_loop_card.sh -- the device-resident loop on a VCK5000 on `vck` (booked by Mark; run only under a booking).
# Run from WSL; everything below goes over ssh.
#
#   device_loop_card.sh stage [git-ref]   clean tree of <git-ref> (default: this branch) at vck:~/device_loop_card,
#                                         benchmarks and tabulate linked from ~/AIEplace, host binaries built there
#   device_loop_card.sh run               on card 0000:c1:00.1 with $XCLBIN (default: the split top that ran
#                                         bit-exact under top_xrt, 2026-11-10):
#     1. make check-device-loop TARGET=hw on mgc_fft_a, mms/adaptec1, bigblue4: 12 iterations from the initial
#        placement, trace + device state bit for bit vs the CPU, and the host mutants on fft_a
#     2. mgc_fft_a to the stop test (10,000 iterations, field off): sw_flat_device_xrt vs sw_flat_place, traces
#        compared as text; device_times.csv holds every launch (#44's numbers, one fft_a iteration included)
#     3. bigblue4, 30 iterations: the per-launch times at the large end
#   Logs: vck:~/device_loop_card/host/sw_flat/build/device_loop_runs/hw/ and .../card_runs/.
#
# A clean staged tree, not the shared ~/AIEplace: another session's uncommitted sw_flat edits would otherwise be
# in the golden. vck has fft_a, mms/adaptec1 and bigblue4 only. Meow.
set -euo pipefail
STAGE=device_loop_card
REPO=/home/msears/phd/AIEplace
XCLBIN=${XCLBIN:-/pub/scratch/msears/top_link_split_nofrp_ece777a/pl/build/top.xclbin}
SSH=(ssh -o BatchMode=yes -o ConnectTimeout=15 vck)

case ${1:-} in
stage)
    REF=${2:-claude/xrt-host-loop-988a33}
    "${SSH[@]}" "rm -rf ~/$STAGE && mkdir -p ~/$STAGE"
    git -C "$REPO" archive "$REF" host/sw_flat host/src pl/src pl/test vck5000/tools \
        vck5000/test/regress/configs | "${SSH[@]}" "tar -x -C ~/$STAGE"
    "${SSH[@]}" bash --noprofile --norc -s <<REMOTE
set -e
cd ~/$STAGE
ln -s ~/AIEplace/host/benchmarks host/benchmarks
mkdir -p third_party && ln -s ~/AIEplace/third_party/tabulate third_party/tabulate
source /opt/xilinx/xrt/setup.sh > /dev/null
cd host/sw_flat && make -j16 build/device_loop_check_xrt build/sw_flat_device_xrt build/sw_flat_place > build_card.log 2>&1
echo "staged $REF: \$(ls build/device_loop_check_xrt build/sw_flat_device_xrt build/sw_flat_place | wc -l)/3 binaries"
REMOTE
    ;;
run)
    "${SSH[@]}" bash --noprofile --norc -s <<REMOTE
source /opt/xilinx/xrt/setup.sh > /dev/null
export XRT_DEVICE_BDF=0000:c1:00.1
cd ~/$STAGE/host/sw_flat
echo "=== 1. check-device-loop on the card"
BACKEND=xrt TARGET=hw XCLBIN=$XCLBIN bash test/device_loop_check.sh ispd2015/mgc_fft_a mms/adaptec1 ispd2005/bigblue4
echo "check rc=\$?"

W=build/card_runs && mkdir -p \$W
cp build/device_loop_runs/hw/ispd2015_mgc_fft_a.toml build/device_loop_runs/hw/ispd2005_bigblue4.toml \$W/
echo "=== 2. mgc_fft_a to the stop test: card vs CPU trace"
build/sw_flat_place \$W/ispd2015_mgc_fft_a.toml \$W/fft_a_cpu > \$W/fft_a_cpu.log 2>&1
build/sw_flat_device_xrt \$W/ispd2015_mgc_fft_a.toml \$W/fft_a_card --xclbin $XCLBIN > \$W/fft_a_card.log 2>&1
grep -v '^\[sw_flat\]\|^sw_flat\|Kernel Name' \$W/fft_a_card.log | tail -3
cmp \$W/fft_a_cpu/schedule_trace.csv \$W/fft_a_card/schedule_trace.csv && echo "fft_a trace IDENTICAL, \$(wc -l < \$W/fft_a_card/schedule_trace.csv) lines" || echo "FAIL fft_a trace differs"

echo "=== 3. bigblue4, 30 iterations on the card"
build/sw_flat_device_xrt \$W/ispd2005_bigblue4.toml \$W/bigblue4_card --xclbin $XCLBIN --iterations 30 > \$W/bigblue4_card.log 2>&1
grep -v '^\[sw_flat\]\|^sw_flat\|Kernel Name' \$W/bigblue4_card.log | tail -3
REMOTE
    ;;
*)
    sed -n '2,20p' "$0"; exit 2 ;;
esac
