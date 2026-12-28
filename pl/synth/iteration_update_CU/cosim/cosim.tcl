# RTL co-simulation of iteration_update_CU_top on tier 1's chunked fixture. Run from pl/synth/iteration_update_CU/cosim/:
#   g++ -std=c++2a -O2 -I../../../src -I../../../test -I../../../../host/sw_flat/packer -I../../../../host/sw_flat make_vectors.cpp -o /tmp/make_vectors && /tmp/make_vectors update_vectors.bin
#   LIBRARY_PATH=/usr/lib/x86_64-linux-gnu vitis_hls -f cosim.tcl   (source settings64.sh first)
# cosim_top.cpp is the kernel top with an m_axi depth added, which only co-sim reads. Meow.
set cosim_depth 8192
exec sed "s/offset=slave/offset=slave depth=$cosim_depth/" ../iteration_update_CU_top.cpp > cosim_top.cpp
# DEFINES (-DPL_UPDATE_BEAT_II=4, ...) and HLS_PERIOD select the variant full_card builds. Meow.
set defines [expr {[info exists ::env(DEFINES)] ? $::env(DEFINES) : ""}]
set hls_period [expr {[info exists ::env(HLS_PERIOD)] ? $::env(HLS_PERIOD) : 2.5}]
set flags "-I../../../src -std=c++14 -DCOSIM_DEPTH=$cosim_depth $defines"
open_project cosim_prj
set_top iteration_update_CU_top
add_files cosim_top.cpp -cflags $flags
add_files -tb cosim_tb.cpp -cflags $flags
add_files -tb update_vectors.bin
open_solution sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period $hls_period -name default
# REUSE=1 keeps the last csynth, for a testbench change. Meow.
if {![info exists ::env(REUSE)]} { csim_design; csynth_design }
cosim_design -rtl verilog
exit
