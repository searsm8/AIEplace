#!/bin/bash
# die_dump.sh <run_dir>: on the build server, after build.sh: list the congestion windows of worst.txt.congestion by
# corner tile (window_map.sh's awk) and run die_dump.tcl on the routed checkpoint into <run_dir>/die/. Copy this script
# and die_dump.tcl next to each other; launch under krenew. Output feeds die_view.py. Meow.
run=$1; here=$(cd $(dirname $0) && pwd)
cd $run || exit 1
export HOME=$run
mkdir -p die
awk -F'|' '
  /Placer Final Level/ { stage = "placer" }
  /Router Initial/     { stage = "router" }
  NF > 10 && $4 ~ /[0-9]/ {
    dir = $2; type = $3; lvl = $4; win = $5
    gsub(/ /, "", dir); gsub(/ /, "", type); gsub(/ /, "", lvl); gsub(/[ ()]/, "", win)
    split(win, c, ",")
    print stage "-" dir "-" type, lvl, c[1], c[2]
  }' worst.txt.congestion > die/windows.txt
source /tools/Xilinx/Vitis/2022.2/settings64.sh
impl=pl/build/hw_full_top/_x/link/vivado/vpl/prj/prj.runs/impl_1
dcp=$(ls $impl/*_postroute_physopt.dcp $impl/*_routed.dcp 2>/dev/null | head -1)
vivado -mode batch -nojournal -log die/die_dump.vlog -source $here/die_dump.tcl -tclargs $dcp $run/die die/windows.txt 5000 > /dev/null 2>&1
echo $? > die/done
