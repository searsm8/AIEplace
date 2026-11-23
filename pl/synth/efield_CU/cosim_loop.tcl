# RTL co-simulation of efield_CU with an in-kernel loopback on short FIFOs (loop_top.cpp), deadlock detection on.
# Run from pl/synth/efield_CU/:  vitis_hls -f cosim_loop.tcl   (Vitis settings64.sh first). Meow.
open_project -reset cosim_loop_prj
set_top efield_loop_top
add_files loop_top.cpp -cflags "-I../../src -std=c++14 -DEFIELD_PLAIN_BEAT"
add_files -tb loop_tb.cpp -cflags "-I../../src -std=c++14 -DEFIELD_PLAIN_BEAT"
open_solution sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 3.333 -name default
csim_design
csynth_design
cosim_design -rtl verilog -trace_level none
exit
