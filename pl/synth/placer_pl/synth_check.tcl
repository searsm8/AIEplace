# C-synthesis check for the placer_pl xclbin's HLS kernels that changed for it: update_CU (pl/src/update_CU.cpp) and
# hpwl_gradient_pl (pl/src/hpwl_gradient_pl.cpp, R24n36 gradient CU) at the full top's HLS clock, and density_CU_top
# (gather at the slots, excess in DDR) at the density kernel's. Every loop's II and the m_axi bundles are in each
# solution's csynth report. Sources are found relative to this script, so it runs from any scratch folder:
#   vitis_hls -f <repo>/pl/synth/placer_pl/synth_check.tcl   (source Vitis 2022.2 settings64.sh first)
# KERNEL=update_CU, hpwl_gradient_pl or density_CU_top runs only that one. Meow.
set here [file dirname [file normalize [info script]]]
set src $here/../../src
set which [expr {[info exists ::env(KERNEL)] ? $::env(KERNEL) : "all"}]
foreach {kernel file} {update_CU update_CU.cpp hpwl_gradient_pl hpwl_gradient_pl.cpp} {
    if {$which ne "all" && $which ne $kernel} continue
    open_project ${kernel}_prj
    set_top $kernel
    add_files $src/$file -cflags "-I$src -std=c++14 -DPL_WA_FIXED"
    open_solution sol1 -flow_target vitis
    set_part {xcvc1902-vsvd1760-2MP-e-S}
    create_clock -period 2.5 -name default
    source $here/placer_hls_pre.tcl
    csynth_design
    close_project
}
if {$which eq "all" || $which eq "density_CU_top"} {
    open_project density_prj
    set_top density_CU_top
    add_files $here/../density_CU/density_CU_top.cpp -cflags "-I$src -std=c++14"
    open_solution sol1 -flow_target vitis
    set_part {xcvc1902-vsvd1760-2MP-e-S}
    create_clock -period 3.333 -name default
    csynth_design
    close_project
}
exit
