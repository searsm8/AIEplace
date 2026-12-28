# no_bufg.tcl -- pre-opt_design hook for the full link: the four kernels' no_bufg.tcl in one. The dynamic-region Pblock
# has no BUFG range, so a high-fanout enable that opt_design promotes to a BUFG fails placement (HDPR-18). Meow.
foreach kernel {update_CU_1 density_CU_top_1 efield_aie_CU_top_1 hpwl_gradient_aie_CU_top_1} {
    set kernel_nets [get_nets -hierarchical -quiet -filter "NAME =~ top_i/ulp/${kernel}/* && TYPE == SIGNAL && FLAT_PIN_COUNT > 1000"]
    if {[llength $kernel_nets]} { set_property CLOCK_BUFFER_TYPE NONE $kernel_nets }
    puts "no_bufg.tcl: CLOCK_BUFFER_TYPE NONE on [llength $kernel_nets] $kernel nets"
}
