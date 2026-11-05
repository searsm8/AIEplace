# csim + csynth of two_port_records_top (minutes). NO_CSIM=1 skips csim (it fails to link in WSL; use g++, README). COSIM=1 adds RTL co-simulation. Meow.
open_project prj
set_top two_port_records_top
add_files two_port_records_top.cpp
add_files -tb two_port_records_tb.cpp
open_solution sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 3.333
if {![info exists ::env(NO_CSIM)]} { csim_design }
csynth_design
if {[info exists ::env(COSIM)]} { cosim_design -rtl verilog }
exit
