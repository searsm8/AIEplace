# ooc.tcl -- C-synthesis + Vivado OOC synthesis (export_design -flow syn) of density_force_CU_top at 4 ns, from the
# module sources in SRC (a pl/src tree), into prj/<TAG>. Needs the VC1902 synthesis license (build server).
#   SRC=<pl/src> TAG=<name> vitis_hls -f ooc.tcl     (environment, not -tclargs; see hpwl_fixed/synth.tcl) Meow.
set src  [file normalize $::env(SRC)]
set tag  $::env(TAG)
set here [pwd]
file mkdir prj
cd prj
open_project -reset $tag
set_top density_force_CU_top
add_files $here/density_force_CU_top.cpp -cflags "-I$src -std=c++14"
open_solution -reset sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 4 -name default
csynth_design
export_design -flow syn -rtl verilog
exit
