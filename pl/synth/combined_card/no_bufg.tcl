# no_bufg.tcl -- pre-opt_design hook for the combined link: both kernels' no_bufg.tcl in one, since the link takes one
# OPT_DESIGN.TCL.PRE. The dynamic-region Pblock has no BUFG range, so a high-fanout enable promoted to a BUFG fails
# placement (HDPR-18). Meow.
set kernel_nets [get_nets -hierarchical -quiet -filter {(NAME =~ top_i/ulp/efield_aie_CU_top_1/* || NAME =~ top_i/ulp/hpwl_gradient_aie_CU_top_1/*) && TYPE == SIGNAL && FLAT_PIN_COUNT > 1000}]
if {[llength $kernel_nets]} { set_property CLOCK_BUFFER_TYPE NONE $kernel_nets }
puts "no_bufg.tcl: CLOCK_BUFFER_TYPE NONE on [llength $kernel_nets] kernel nets"
