#!/bin/bash
# window_map.sh <run_dir> <script_dir>: on the build server, after build.sh and place_dump.tcl: reduce place.csv by
# structure, list the congestion windows (worst.txt.congestion) by corner tile, and map them to tile grid points
# with a calibration sample (window_tiles.tcl). Outputs place_reduced.csv, windows_grid.csv, calib.csv for
# place_map.py plot. Launch under krenew. Meow.
run=$1; scripts=$2
cd $run || exit 1
export HOME=$run
python3 $scripts/place_map.py reduce place.csv place_reduced.csv
# "label level tileA tileB" per congestion row; label = placer|router-Direction-Type. Meow.
awk -F'|' '
  /Placer Final Level/ { stage = "placer" }
  /Router Initial/     { stage = "router" }
  NF > 10 && $4 ~ /[0-9]/ {
    dir = $2; type = $3; lvl = $4; win = $5
    gsub(/ /, "", dir); gsub(/ /, "", type); gsub(/ /, "", lvl); gsub(/[ ()]/, "", win)
    split(win, c, ",")
    print stage "-" dir "-" type, lvl, c[1], c[2]
  }' worst.txt.congestion > windows.txt
source /tools/Xilinx/Vitis/2022.2/settings64.sh
dcp=$(ls pl/build/hw_bin_density/_x/link/vivado/vpl/prj/prj.runs/impl_1/*_routed.dcp | head -1)
vivado -mode batch -nojournal -log window_tiles.vlog -source $scripts/window_tiles.tcl \
       -tclargs $dcp windows.txt windows_grid.csv calib.csv bin_density_CU_top_1 > /dev/null 2>&1
echo $? > win.done
