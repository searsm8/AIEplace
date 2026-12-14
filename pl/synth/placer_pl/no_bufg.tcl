# no_bufg.tcl -- pre-opt_design hook for the placer_pl link: the density kernel's no_bufg.tcl for all four kernels.
# The dynamic-region Pblock has no BUFG range, so a high-fanout enable that opt_design promotes to a BUFG fails
# placement (DRC HDPR-18). Meow.
foreach kernel {update_CU_1 hpwl_gradient_pl_1 density_CU_top_1 efield_CU_top_1} {
    set kernel_nets [get_nets -hierarchical -quiet -filter "NAME =~ top_i/ulp/${kernel}/* && TYPE == SIGNAL && FLAT_PIN_COUNT > 1000"]
    if {[llength $kernel_nets]} { set_property CLOCK_BUFFER_TYPE NONE $kernel_nets }
    puts "no_bufg.tcl: CLOCK_BUFFER_TYPE NONE on [llength $kernel_nets] $kernel nets"
}
