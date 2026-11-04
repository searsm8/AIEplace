# Vivado synthesis (out of context) of iteration_update_CU: real LUT/FF/BRAM and the post-synth period, which csynth
# only estimates. Same HLS setup as synth_check.tcl. Run on the build server (no Vivado synth license for the VC1902
# here) from any scratch folder; sources are found relative to this script:
#   vitis_hls -f ~/AIEplace/pl/synth/iteration_update_CU/impl_check.tcl   (source Vitis 2022.2 settings64.sh first)
# Result: impl_prj/sol1/impl/report/verilog/export_syn.rpt; timing paths in impl_prj/sol1/impl/verilog/report/. Meow.
set here [file dirname [file normalize [info script]]]
set beat_ii [expr {[info exists ::env(BEAT_II)] ? $::env(BEAT_II) : 2}]
open_project impl_prj
set_top iteration_update_CU_top
add_files $here/iteration_update_CU_top.cpp -cflags "-I$here/../../src -std=c++14 -DPL_UPDATE_BEAT_II=$beat_ii"
open_solution sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 2.5 -name default
csynth_design
export_design -flow syn -rtl verilog -format ip_catalog
exit
