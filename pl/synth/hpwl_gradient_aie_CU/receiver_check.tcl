# answer_receiver alone (receiver_check.cpp), clock as synth_check.tcl. Meow.
open_project receiver_check_prj
set_top receiver_check_top
add_files receiver_check.cpp -cflags "-I../../src -std=c++14 -DPL_AIE_TILES_PER_PLIO=28"
open_solution sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 4.0 -name default
csynth_design
exit
