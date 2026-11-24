# cosim_loop.tcl rerun with deadlock detection OFF: the detector sees only top-level processes and false-alarms at
# 3.6 us on any structure, so this run is the verdict. Needs cosim_loop_prj from cosim_loop.tcl first. Meow.
open_project cosim_loop_prj
set_top efield_loop_top
add_files loop_top.cpp -cflags "-I../../src -std=c++14 -DEFIELD_PLAIN_BEAT"
add_files -tb loop_tb.cpp -cflags "-I../../src -std=c++14 -DEFIELD_PLAIN_BEAT"
open_solution sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 3.333 -name default
# csim_design
# csynth_design (kept from cosim_loop_prj)
cosim_design -rtl verilog -trace_level none -disable_deadlock_detection
exit
