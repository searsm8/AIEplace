# RTL co-sim of SlotReducer alone on COMBINE's recorded terms. Run from pl/synth/iteration_update_CU/reduce_cosim/:
#   mkdir -p /tmp/term_dump/modules && sed 's/^\( *\)grad_sum.add_beat(grad_terms);/\1if (term_log) { fwrite(grad_terms, 4, 16, term_log); fwrite(gwl_terms, 4, 16, term_log); fwrite(gden_terms, 4, 16, term_log); }\n&/' ../../../src/modules/iteration_update_CU.hpp > /tmp/term_dump/modules/iteration_update_CU.hpp
#   g++ -std=c++2a -O2 -I/tmp/term_dump -I../../../src -I../../../test -I../../../../host/sw_flat/packer -I../../../../host/sw_flat dump_terms.cpp -o /tmp/dump_terms && /tmp/dump_terms norm_terms.bin
#   LIBRARY_PATH=/usr/lib/x86_64-linux-gnu vitis_hls -f reduce_cosim.tcl   (source settings64.sh first)
# Meow.
set cosim_depth 8192
exec sed "s/offset=slave/offset=slave depth=$cosim_depth/" reduce_top.cpp > cosim_top.cpp
set flags "-I../../../src -std=c++14 -DCOSIM_DEPTH=$cosim_depth"
open_project reduce_prj
set_top slot_reduce_top
add_files cosim_top.cpp -cflags $flags
add_files -tb reduce_tb.cpp -cflags $flags
add_files -tb norm_terms.bin
open_solution sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 2.5 -name default
csim_design
csynth_design
cosim_design -rtl verilog
exit
