# RTL co-simulation of efield_aie_CU with an in-kernel loopback (loop_top.cpp), deadlock detection on, checked word for
# word against the same code in C (loop_tb.cpp). Run from pl/synth/efield_aie_CU/:
#   vitis_hls -f cosim_loop.tcl   (Vitis settings64.sh first)
# Meow.
open_project -reset cosim_loop_prj
set_top efield_aie_loop_top
add_files loop_top.cpp -cflags "-I../../src -std=c++14 -DEFIELD_PLAIN_BEAT"
add_files -tb loop_tb.cpp -cflags "-I../../src -std=c++14 -DEFIELD_PLAIN_BEAT"
open_solution sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 4.0 -name default
csim_design
if {[info exists ::env(COSIM_ONLY_CSIM)]} { exit }
csynth_design
cosim_design -rtl verilog -trace_level none
exit
