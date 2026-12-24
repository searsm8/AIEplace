# analyze.tcl <routed.dcp> <out_dir>: the U55C link's routed numbers. The verdict (nets routed, WNS, WHS, failing
# endpoints), each kernel's worst path, the area per kernel and per die, and the wires that cross between dies. Meow.
lassign $argv dcp out
open_checkpoint $dcp
report_route_status -file $out/route_status.rpt
report_timing_summary -max_paths 20 -file $out/timing.rpt
report_clocks -file $out/clocks.rpt
report_utilization -file $out/device_util.rpt
report_utilization -slr -file $out/slr_util.rpt
report_design_analysis -congestion -file $out/congestion.rpt
set th [open $out/kernels.txt w]
foreach name {update_CU_1 hpwl_gradient_pl_1 density_CU_top_1 efield_CU_top_1 fft_loopback_1} {
    set k [lindex [get_cells -hier -filter "NAME =~ *${name} && IS_PRIMITIVE == 0"] 0]
    set to [get_cells -hier -filter "NAME =~ $k/*"]
    set worst [get_timing_paths -setup -max_paths 1 -to $to]
    set fail [get_timing_paths -setup -max_paths 100000 -nworst 1 -slack_lesser_than 0 -to $to]
    puts $th "$name WNS [get_property SLACK $worst] ns of [get_property REQUIREMENT $worst], failing [llength $fail], levels [get_property LOGIC_LEVELS $worst], net delay [get_property DATAPATH_NET_DELAY $worst]"
    puts $th "    [get_property STARTPOINT_PIN $worst] -> [get_property ENDPOINT_PIN $worst]"
    report_utilization -cells $k -file $out/${name}.util
}
close $th
