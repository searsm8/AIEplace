# RTL co-simulation of efield_CU_top with deadlock detection (#45: the card hang). cosim_tb.cpp drives it with the
# float AIE stand-in. Run from pl/synth/efield_CU/:  vitis_hls -f cosim.tcl   (Vitis settings64.sh first). Meow.
open_project -reset cosim_prj
set_top efield_CU_top
add_files efield_CU_top.cpp -cflags "-I../../src -std=c++14"
add_files -tb cosim_tb.cpp -cflags "-I../../src -I../../test -std=c++14 -Wno-unknown-pragmas"
open_solution sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 3.333 -name default
csim_design
csynth_design
cosim_design -rtl verilog -trace_level none
exit
