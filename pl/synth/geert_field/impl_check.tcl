# C-synthesis and Vivado out-of-context synthesis of Geert's density_accelerator (origin/geert a36dce8, PL v4) at
# 300 MHz, the clock his card build ran at. The link deletes its run, so this is where the per-module breakdown comes
# from (impl_hier.tcl reads the checkpoint). Run on build02 from a scratch dir holding his PL dir as ./pl_v4:
#   vitis_hls -f impl_check.tcl   (source Vitis 2022.2 settings64.sh first). Meow.
open_project geert_impl_prj
set_top density_accelerator
foreach source {density_accelerator density_mm2s density_s2mm} {
    add_files pl_v4/src/$source.cpp -cflags "-Ipl_v4/include"
}
open_solution sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 3.333 -name default
csynth_design
export_design -flow syn -rtl verilog -format ip_catalog
exit
