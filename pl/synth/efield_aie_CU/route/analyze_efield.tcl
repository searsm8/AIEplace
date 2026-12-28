# analyze_efield.tcl <routed.dcp> <out_prefix>: efield_aie_CU routed numbers. bin_density_CU's analyze.tcl filters on a
# clock named *clkout1*, which this link (two kernels) does not have, so this one reports the setup slack of paths
# ending in efield_aie_CU_top_1, whatever the clock, plus its utilization (flat + by hierarchy) and the congestion. Meow.
lassign $argv dcp out
open_checkpoint $dcp
report_clocks -file ${out}.clocks
set cells [get_cells -hier -filter {NAME =~ *efield_aie_CU_top_1 && IS_PRIMITIVE == 0}]
set k [lindex $cells 0]
set th [open ${out}.txt w]
puts $th "kernel cell: $k"
set worst [get_timing_paths -setup -max_paths 1 -to [get_cells -hier -filter "NAME =~ $k/*"]]
if {[llength $worst]} {
    puts $th "WNS [get_property SLACK $worst] clock [get_property ENDPOINT_CLOCK $worst] requirement [get_property REQUIREMENT $worst]"
    puts $th "worst: [get_property STARTPOINT_PIN $worst] -> [get_property ENDPOINT_PIN $worst]"
    puts $th "levels [get_property LOGIC_LEVELS $worst] datapath [get_property DATAPATH_DELAY $worst] net [get_property DATAPATH_NET_DELAY $worst]"
}
set fail [get_timing_paths -setup -max_paths 100000 -nworst 1 -slack_lesser_than 0 -to [get_cells -hier -filter "NAME =~ $k/*"]]
set near [get_timing_paths -setup -max_paths 100000 -nworst 1 -slack_lesser_than 0.1 -to [get_cells -hier -filter "NAME =~ $k/*"]]
puts $th "failing endpoints [llength $fail]  near (<0.1 ns) [llength $near]"
set hold [get_timing_paths -hold -max_paths 1 -to [get_cells -hier -filter "NAME =~ $k/*"]]
if {[llength $hold]} { puts $th "WHS [get_property SLACK $hold]" }
close $th
report_timing_summary -max_paths 5 -file ${out}.timing
report_utilization -cells $k -file ${out}.util
report_utilization -cells $k -hierarchical -hierarchical_depth 4 -file ${out}.hier
report_utilization -file ${out}.device_util
report_design_analysis -congestion -file ${out}.congestion
