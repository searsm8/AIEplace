# no_bufg.tcl -- pre-opt_design hook for the top's v++ link, as synth/hpwl_gradient_CU/no_bufg.tcl does for the
# standalone CU: the dynamic-region Pblock has no BUFG range, so a high-fanout enable that opt_design promotes to a
# BUFG fails placement (DRC HDPR-18). Only the kernel instance name differs. Meow.
set kernel_nets [get_nets -hierarchical -quiet -filter {NAME =~ top_i/ulp/top_1/* && TYPE == SIGNAL && FLAT_PIN_COUNT > 1000}]
if {[llength $kernel_nets]} { set_property CLOCK_BUFFER_TYPE NONE $kernel_nets }
puts "no_bufg.tcl: CLOCK_BUFFER_TYPE NONE on [llength $kernel_nets] kernel nets"
