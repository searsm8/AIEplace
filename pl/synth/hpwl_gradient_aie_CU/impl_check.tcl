# Kernel-only (out-of-context) place and route of hpwl_gradient_aie_CU_top, HLS at 400 MHz as build_route.sh:
# about an hour against the full link's ~4 h, for paths inside the kernel. The platform's own congestion is
# absent, so it is a lower bound on the routed WNS. vitis_hls -f impl_check.tcl. Meow.
open_project impl_check_prj
set_top hpwl_gradient_aie_CU_top
add_files hpwl_gradient_aie_CU_top.cpp -cflags "-I../../src -std=c++14 -DPL_AIE_TILES_PER_PLIO=28"
open_solution sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 2.5 -name default
csynth_design
export_design -flow impl -format ip_catalog
exit
