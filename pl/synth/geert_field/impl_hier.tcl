# Per-module utilization of the out-of-context synthesis impl_check.tcl ran: opens the synthesized checkpoint and
# writes a hierarchical utilization report, 4 levels deep. Run from the same scratch dir:
#   vivado -mode batch -source impl_hier.tcl. Meow.
# The kernel's own out-of-context run: synth_1's wrapper holds it as a black box. Meow.
set checkpoints [glob -nocomplain geert_impl_prj/sol1/impl/verilog/project.runs/bd_0_hls_inst_0_synth_1/*.dcp]
if {![llength $checkpoints]} { puts "ERROR: no synthesized checkpoint under geert_impl_prj/sol1/impl/verilog"; exit 1 }
open_checkpoint [lindex $checkpoints 0]
report_utilization -hierarchical -hierarchical_depth 7 -file geert_util_hier.rpt
report_utilization -file geert_util.rpt
exit
