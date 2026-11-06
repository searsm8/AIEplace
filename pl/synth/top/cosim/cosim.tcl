# RTL co-simulation of the partial top (pl/src/top.cpp) on iteration_update_CU_test's chunked fixture. From pl/synth/top/cosim/:
#   g++ -std=c++2a -O2 -w -I../../../src -I../../../test -I../../../../host/sw_flat/packer -I../../../../host/sw_flat make_vectors.cpp -o /tmp/make_top_vectors && /tmp/make_top_vectors top_vectors.bin
#   LIBRARY_PATH=/usr/lib/x86_64-linux-gnu vitis_hls -f cosim.tcl   (source settings64.sh first)
# cosim_top.cpp is the kernel top with an m_axi depth added, which only co-sim reads. Meow.
set cosim_depth 4096
exec sed "s/offset=slave/offset=slave depth=$cosim_depth/" ../../../src/top.cpp > cosim_top.cpp
set flags "-I../../../src -std=c++14 -DCOSIM_DEPTH=$cosim_depth"
open_project cosim_prj
set_top top
add_files cosim_top.cpp -cflags $flags
add_files -tb cosim_tb.cpp -cflags $flags
add_files -tb top_vectors.bin
open_solution sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 2.5 -name default
# REUSE=1 keeps the last csynth, for a testbench change. Meow.
if {![info exists ::env(REUSE)]} { csim_design; csynth_design }
cosim_design -rtl verilog
exit
