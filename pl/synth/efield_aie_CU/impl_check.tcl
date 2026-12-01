# C-synthesis and Vivado out-of-context synthesis of efield_aie_CU at the 250 MHz link clock (#45): real LUT/FF/DSP/BRAM
# and the post-synth period, which csynth only estimates. Run on the build server, from pl/synth/efield_aie_CU/:
#   vitis_hls -f impl_check.tcl   (source Vitis 2022.2 settings64.sh first)
# Results: impl_prj/sol1/syn/report/efield_aie_CU_top_csynth.rpt and impl_prj/sol1/impl/report/verilog/export_syn.rpt. Meow.
open_project impl_prj
set_top efield_aie_CU_top
add_files efield_aie_CU_top.cpp -cflags "-I../../src -std=c++14"
open_solution sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 4.0 -name default
csynth_design
export_design -flow syn -rtl verilog -format ip_catalog
exit
