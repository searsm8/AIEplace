# RTL co-simulation of the combined density_CU_top (one density_region for both modes), with the deposit bench or the
# gather bench (their goldens unchanged, through deposit_view_tb.cpp / gather_view_tb.cpp). Run from this directory:
#   VIEW=deposit LIBRARY_PATH=/usr/lib/x86_64-linux-gnu vitis_hls -f cosim.tcl     (VIEW=gather for the gather)
# PL_DENSITY_GRID_MAX shrinks the grid to 64 so the RTL memories simulate fast; the pipeline is identical. Meow.
set view $::env(VIEW)
set inc "-I../../../../src -DPL_DENSITY_GRID_MAX=64 -DPL_WA_FIXED"
open_project -reset cosim_prj_$view
set_top density_CU_top
add_files combined_cosim_top.cpp -cflags "$inc -std=c++14"
add_files -tb ${view}_view_tb.cpp -cflags "$inc -std=c++14"
open_solution sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 3.33 -name default
csim_design
if {[info exists ::env(COSIM_ONLY_CSIM)]} { exit }
csynth_design
cosim_design
exit
