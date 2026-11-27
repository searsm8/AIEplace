# C-synthesis check for the full top (pl/src/top.cpp: hpwl_gradient_CU, bin_density_CU + density_force_CU,
# update_step_CU, update_combine_CU): one instance of each CU, the m_axi bundle count and the DSP total. IMPL=1 adds
# Vivado out-of-context synthesis (real LUT/FF/BRAM and the post-synth period). The gradient CU is R24n36 (-DPL_WA_FIXED)
# unless WA_FLOAT=1 (the float CU). Sources are found relative to this script, so it runs from any scratch folder:
#   vitis_hls -f <repo>/pl/synth/top/synth_check.tcl   (source Vitis 2022.2 settings64.sh first)
# Clock: pl/Makefile's HLS_FREQ_HZ (400 MHz, 2.5 ns), as the kernel build. Meow.
set here [file dirname [file normalize [info script]]]
set defs ""
if {![info exists ::env(WA_FLOAT)]} { set defs "-DPL_WA_FIXED" }
open_project top_prj
set_top top
add_files $here/../../src/top.cpp -cflags "-I$here/../../src -std=c++14 $defs"
open_solution sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 2.5 -name default
csynth_design
if {[info exists ::env(IMPL)]} { export_design -flow syn -rtl verilog -format ip_catalog }
exit
