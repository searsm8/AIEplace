# Port sharing probe: csim, csynth, RTL co-simulation. Run from pl/synth/port_pair/. BLOCK=16|32|64. Meow.
set block [expr {[info exists ::env(BLOCK)] ? $::env(BLOCK) : 64}]
set blocks [expr {[info exists ::env(BLOCKS)] ? $::env(BLOCKS) : 32}]
open_project prj_b${block}_n$blocks
set_top port_pair_top
add_files port_pair_top.cpp -cflags "-I../../src -std=c++14 -DPORT_BLOCK_BEATS=$block"
add_files -tb port_pair_tb.cpp -cflags "-I../../src -std=c++14 -DPORT_BLOCK_BEATS=$block -DPORT_TB_BLOCKS=$blocks"
open_solution sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 4
#csim_design
csynth_design
cosim_design -rtl verilog
exit
