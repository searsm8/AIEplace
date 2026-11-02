# Vivado synthesis (out of context) of the 7-port layout: real LUT/FF and the post-synth period, which csynth only
# estimates. Run on the build server (no Vivado synth license for the VC1902 here), from a copy of this folder:
#   vitis_hls -f impl_check.tcl   (source Vitis 2022.2 settings64.sh first)
# Result: impl_prj/sol1/impl/report/verilog/export_syn.rpt. Meow.
open_project impl_prj
set_top update_ports_top
add_files update_ports_top.cpp -cflags "-std=c++14 -DPORT_BLOCK_BEATS=16"
open_solution sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 2.5 -name default
csynth_design
export_design -flow syn -rtl verilog -format ip_catalog
exit
