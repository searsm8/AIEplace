# The 7-port layout: csim, csynth, RTL co-simulation. Run from pl/synth/update_ports/ with Vitis sourced:
#   BLOCK=16 LIBRARY_PATH=/usr/lib/x86_64-linux-gnu vitis_hls -f cosim.tcl
# Meow.
set block [expr {[info exists ::env(BLOCK)] ? $::env(BLOCK) : 16}]
set divisor [expr {[info exists ::env(DIVISOR)] ? $::env(DIVISOR) : 1}]
open_project infer_b${block}_d$divisor
set_top update_ports_top
add_files update_ports_top.cpp -cflags "-std=c++14 -DPORT_BLOCK_BEATS=$block"
add_files -tb update_ports_tb.cpp -cflags "-std=c++14 -DPORT_BLOCK_BEATS=$block -DTB_DIVISOR=$divisor"
open_solution sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 2.5
csim_design
csynth_design
cosim_design -rtl verilog
exit
