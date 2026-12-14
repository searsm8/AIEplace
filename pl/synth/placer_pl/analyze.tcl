# analyze.tcl <routed.dcp> <out_dir>: the placer_pl xclbin's routed numbers, per kernel (density_kernel/analyze.tcl for
# four kernels): setup slack of the paths ending in each kernel whatever its clock, failing and near endpoints, hold,
# utilization flat and by hierarchy; then the clocks, the device utilization, the Pblocks and congestion. Meow.
lassign $argv dcp out
open_checkpoint $dcp
report_clocks -file ${out}/clocks.rpt
foreach name {update_CU_1 hpwl_gradient_pl_1 density_CU_top_1 efield_CU_top_1} {
    set k [lindex [get_cells -hier -filter "NAME =~ *${name} && IS_PRIMITIVE == 0"] 0]
    set to [get_cells -hier -filter "NAME =~ $k/*"]
    set th [open ${out}/${name}.txt w]
    puts $th "kernel cell: $k"
    set worst [get_timing_paths -setup -max_paths 1 -to $to]
    if {[llength $worst]} {
        puts $th "WNS [get_property SLACK $worst] clock [get_property ENDPOINT_CLOCK $worst] requirement [get_property REQUIREMENT $worst]"
        puts $th "worst: [get_property STARTPOINT_PIN $worst] -> [get_property ENDPOINT_PIN $worst]"
        puts $th "levels [get_property LOGIC_LEVELS $worst] datapath [get_property DATAPATH_DELAY $worst] net [get_property DATAPATH_NET_DELAY $worst]"
    }
    set fail [get_timing_paths -setup -max_paths 100000 -nworst 1 -slack_lesser_than 0 -to $to]
    set near [get_timing_paths -setup -max_paths 100000 -nworst 1 -slack_lesser_than 0.1 -to $to]
    puts $th "failing endpoints [llength $fail]  near (<0.1 ns) [llength $near]"
    set hold [get_timing_paths -hold -max_paths 1 -to $to]
    if {[llength $hold]} { puts $th "WHS [get_property SLACK $hold]" }
    close $th
    report_utilization -cells $k -file ${out}/${name}.util
    report_utilization -cells $k -hierarchical -hierarchical_depth 4 -file ${out}/${name}.hier
}
report_timing_summary -max_paths 5 -file ${out}/timing.rpt
report_utilization -file ${out}/device_util.rpt
report_utilization -pblocks [get_pblocks] -file ${out}/pblocks_util.rpt
report_design_analysis -congestion -file ${out}/congestion.rpt
