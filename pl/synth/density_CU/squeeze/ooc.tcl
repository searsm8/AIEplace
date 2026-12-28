# ooc.tcl -- C-synthesis + Vivado OOC synthesis (export_design -flow syn) of density_CU_top at 4 ns, from a source
# tree SRC holding src/ (a pl/src) and density_CU_top.cpp, into prj/<TAG>. As density_force_CU/ooc.tcl, for the
# combined kernel. SRC=<tree> TAG=<name> vitis_hls -f ooc.tcl  (environment, not -tclargs) Meow.
set src  [file normalize $::env(SRC)]
set tag  $::env(TAG)
file mkdir prj
cd prj
open_project -reset $tag
set_top density_CU_top
add_files $src/density_CU_top.cpp -cflags "-I$src/src -std=c++14 -DPL_WA_FIXED"
open_solution -reset sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 4 -name default
csynth_design
export_design -flow syn -rtl verilog
exit
