# RTL co-simulation of the bank-column force gather (gather_cosim_top.cpp, bench gather_cosim_tb.cpp). Run from
# pl/synth/density_force_CU/cosim/ with Vitis sourced:
#   LIBRARY_PATH=/usr/lib/x86_64-linux-gnu vitis_hls -f gather_cosim.tcl
# PL_DENSITY_GRID_MAX shrinks the grid to 64 so the RTL memories simulate fast; the pipeline is identical.
# COSIM_ONLY_CSIM=1 stops after C simulation (the bench against the C model). Meow.
set project [expr {[info exists ::env(COSIM_PROJECT)] ? $::env(COSIM_PROJECT) : "cosim_prj_gather"}]
set inc "-I../../../src -DPL_DENSITY_GRID_MAX=64"
open_project $project
set_top gather_cosim_top
add_files gather_cosim_top.cpp -cflags "$inc -std=c++14"
add_files -tb gather_cosim_tb.cpp -cflags "$inc -std=c++14"
open_solution sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 3.33 -name default
csim_design
if {[info exists ::env(COSIM_ONLY_CSIM)]} { exit }
csynth_design
cosim_design
exit
