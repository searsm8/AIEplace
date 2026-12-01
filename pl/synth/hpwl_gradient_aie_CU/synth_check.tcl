# C-synthesis check for hpwl_gradient_aie_CU (tier 2): the pump loop and the serializers must report
# Final II = 1. Run from pl/synth/hpwl_gradient_aie_CU/:  vitis_hls -f synth_check.tcl
# (source Vitis settings64.sh first). 4.0 ns = the 250 MHz the routed comparison runs at. Meow.
open_project synth_check_prj
set_top hpwl_gradient_aie_CU_top
add_files hpwl_gradient_aie_CU_top.cpp -cflags "-I../../src -std=c++14"
open_solution sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 4.0 -name default
csynth_design
export_design -format xo -output hpwl_gradient_aie_CU_top.xo
exit
