# C-synthesis + Vivado out-of-context place and route of fft_CU for the Alveo U55C at 300 MHz (u55c branch).
# Run from pl/synth/fft_CU/ with Vitis 2022.2 sourced:   LOG2N=10 vitis_hls -f synth_check.tcl
# Expected: every stage_samples and reorder_samples loop at II=1, a DATAFLOW interval of about frames * N cycles.
# Reports: prj_<LOG2N>/sol1/syn/report/fft_CU_top_csynth.rpt; Vivado synthesis utilization in
# prj_<LOG2N>/sol1/impl/verilog/report/fft_CU_top_utilization_synth.rpt. On this WSL box the U55C part has no timing
# data ("Cannot run timing on a non-timing device"): export stops after synthesis, so place and route and Fmax need
# the build server. Meow.
set log2n $::env(LOG2N)
open_project -reset prj_$log2n
set_top fft_CU_top
add_files fft_CU_top.cpp -cflags "-I../../src -std=c++14 -DFFT_LOG2N=$log2n"
open_solution sol1 -flow_target vitis
set_part {xcu55c-fsvh2892-2L-e}
create_clock -period 3.333 -name default
csynth_design
export_design -flow impl -rtl verilog -format ip_catalog
exit
