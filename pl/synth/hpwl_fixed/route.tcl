# route.tcl -- place and route one variant's OOC synthesis checkpoint (export_design -flow syn) alone on
# the VC1902, at a given clock, and report what fixed point spends: utilization, timing, and congestion.
#   vivado -mode batch -source route.tcl -tclargs <synth_1 dir> <out dir> <period ns>
# The HLS IP checkpoint keeps no clock, so ap_clk is constrained here. Meow.
set run_dir [lindex $argv 0]
set out_dir [lindex $argv 1]
set period  [lindex $argv 2]
file mkdir $out_dir
open_checkpoint [lindex [glob $run_dir/*.dcp] 0]
if {[llength [get_clocks -quiet]] == 0} { create_clock -period $period -name ap_clk [get_ports ap_clk] }
opt_design
place_design
report_design_analysis -congestion -file $out_dir/congestion_placed.rpt
phys_opt_design
route_design
write_checkpoint -force $out_dir/routed.dcp
report_utilization -file $out_dir/util_routed.rpt
report_utilization -hierarchical -hierarchical_depth 6 -file $out_dir/util_hier_routed.rpt
report_timing_summary -max_paths 20 -file $out_dir/timing_routed.rpt
report_design_analysis -congestion -complexity -file $out_dir/congestion_routed.rpt
report_route_status -file $out_dir/route_status.rpt
