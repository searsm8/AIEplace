# One pump process alone (part_check.cpp), HLS at 400 MHz as build_route.sh. TOP picks it. Meow.
set top receiver_check_top
if {[info exists ::env(TOP)]} { set top $::env(TOP) }
open_project ${top}_prj
set_top $top
add_files part_check.cpp -cflags "-I../../src -std=c++14 -DPL_AIE_TILES_PER_PLIO=28"
open_solution sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 2.5 -name default
csynth_design
exit
