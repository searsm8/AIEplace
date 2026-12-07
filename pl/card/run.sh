#!/usr/bin/env bash
# run.sh <kit dir> <run_card.sh path in kit> <runs> <profile 0|1> <loop seconds> [xclbin] -- runs on vck, inside <kit dir>.
# Makes runs/<timestamp>/, writes an xrt.ini there when profile=1 (XRT then leaves xrt.run_summary and the host-side
# trace CSVs in that directory), and runs the design's run_card.sh with run.log beside them. Exits with its verdict.
# With loop seconds > 0 the host adds its [bench] loop (host/sw_flat/test/card_bench.hpp), and power.txt gets the
# card's power sensors, sampled with xbutil from before the host starts until it exits; pl/card/report.py reads both.
# The Makefile runs this either directly (on vck) or as `ssh vck bash -s -- ... < run.sh`. Meow.
set -uo pipefail
# The body is one function so bash reads all of it before running any of it: over ssh the script arrives on stdin,
# which a command inside could otherwise read from. Meow.
main() {
kit=$1 card_script=$2 runs=$3 profile=$4 loop_s=$5 xclbin=${6:-}
bdf=${XRT_DEVICE_BDF:-0000:c1:00.1}
xbutil=${XILINX_XRT:-/opt/xilinx/xrt}/bin/xbutil
cd "$kit" || { echo "no $kit on $(hostname); stage it first (pl/synth/<design>/stage.sh)"; exit 1; }
run_dir=runs/$(date +%Y%m%d_%H%M%S)
mkdir -p "$run_dir" && cd "$run_dir"
if [[ $profile == 1 ]]; then
    printf '[Debug]\nnative_xrt_trace=true\n' > xrt.ini
    export XRT_INI_PATH=$PWD/xrt.ini
fi
echo "== $(hostname): $kit/$run_dir"

sampler=
if [[ $loop_s != 0 ]]; then
    # One full electrical report kept for reference, then "<epoch ms>|<power and rail lines>" per sample; report.py
    # parses them. Meow.
    "$xbutil" examine -d "$bdf" -r electrical > power_examine.txt 2>&1
    while :; do
        sample=$("$xbutil" examine -d "$bdf" -r electrical 2>&1 | grep -iE 'power|12v|3v3' | tr '\n' ';')
        echo "$(date +%s%3N)|$sample"
    done > power.txt &
    sampler=$!
    sleep 2
fi

LOOP_S=$loop_s RUNS=$runs bash "$kit/$card_script" ${xclbin:+"$xclbin"} 2>&1 | tee run.log
status=${PIPESTATUS[0]}
[[ -n $sampler ]] && kill "$sampler"
echo "== exit $status, output in $kit/$run_dir: $(ls | tr '\n' ' ')"
exit "$status"
}
main "$@"
