# ooc.tcl -- C-synthesis, then Vivado out-of-context synthesis, of one full_card kernel, to price a cut before a
# 2-3 h full_card placement. Everything comes from the environment (ooc.sh sets it):
#   PL=<pl dir>  KERNEL=update_CU | density_CU_top | efield_aie_CU_top  TAG=<name>
#   HLS_PERIOD=<ns the schedule is made for>  DEFINES=<-D flags>  PART=<part, default the VCK5000's>
# KERNEL also takes the PL-only kernels hpwl_gradient_pl and efield_CU_top (U55C areas, PLAN_45_u55c_migration).
# Vivado synthesizes at the same period; area is what is read here, timing belongs to the full link. Meow.
set pl      [file normalize $::env(PL)]
set kernel  $::env(KERNEL)
set defines [expr {[info exists ::env(DEFINES)] ? $::env(DEFINES) : ""}]
set part    [expr {[info exists ::env(PART)] ? $::env(PART) : "xcvc1902-vsvd1760-2MP-e-S"}]
array set source_of {
    hpwl_gradient_pl  src/hpwl_gradient_pl.cpp
    efield_CU_top     synth/efield_CU/efield_CU_top.cpp
    update_CU         src/update_CU.cpp
    density_CU_top    synth/density_CU/density_CU_top.cpp
    efield_aie_CU_top synth/efield_aie_CU/efield_aie_CU_top.cpp
}
open_project -reset $::env(TAG)
set_top $kernel
add_files $pl/$source_of($kernel) -cflags "-I$pl/src -std=c++14 $defines"
open_solution -reset sol1 -flow_target vitis
set_part $part
create_clock -period $::env(HLS_PERIOD) -name default
if {$kernel in {update_CU hpwl_gradient_pl}} { source $pl/synth/placer_pl/placer_hls_pre.tcl }
csynth_design
export_design -flow syn -rtl verilog
exit
