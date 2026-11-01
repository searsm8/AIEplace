# COMBINE alone (combine_top.cpp): bounds a run to the loops that once never finished scheduling.
# Run from pl/synth/iteration_update_CU/:  vitis_hls -f combine_check.tcl   Meow.
open_project combine_check_prj
set_top combine_top
add_files combine_top.cpp -cflags "-I../../src -std=c++14"
open_solution sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 2.5 -name default
csynth_design
exit
