# analyze.tcl (from r24_B_250 hcu_analyze.tcl, AIE pump kernel) <routed.dcp> <near.csv> <slack_ns> <worst.txt>: kernel-clock (clkout1) setup summary of a routed
# checkpoint plus every endpoint under <slack_ns> (as classify_paths.tcl), and the kernel's routed utilization. Meow.
lassign $argv dcp out_csv slack_limit out_txt
open_checkpoint $dcp
set fh [open $out_csv w]
puts $fh "slack,levels,route_frac,start,end"
set paths [get_timing_paths -setup -max_paths 400000 -nworst 1 -slack_lesser_than $slack_limit \
               -filter {GROUP =~ *clkout1*}]
set fail 0; set tns 0.0; set wns 1e9
foreach p $paths {
    set s [get_property SLACK $p]
    if {$s < $wns} { set wns $s }
    if {$s < 0} { incr fail; set tns [expr {$tns + $s}] }
    set sp [get_property STARTPOINT_PIN $p]
    set ep [get_property ENDPOINT_PIN $p]
    set dly [get_property DATAPATH_DELAY $p]
    set net [get_property DATAPATH_NET_DELAY $p]
    set frac [expr {$dly > 0 ? $net / $dly : 0}]
    puts $fh "$s,[get_property LOGIC_LEVELS $p],[format %.2f $frac],[get_property PARENT_CELL $sp],[get_property PARENT_CELL $ep]"
}
close $fh
set worst [get_timing_paths -setup -max_paths 1 -filter {GROUP =~ *clkout1*}]
set hold [get_timing_paths -hold -max_paths 1 -filter {GROUP =~ *clkout1*}]
set th [open $out_txt w]
puts $th "WNS [get_property SLACK $worst] (worst path: [get_property STARTPOINT_PIN $worst] -> [get_property ENDPOINT_PIN $worst])"
puts $th "WHS [get_property SLACK $hold]"
puts $th "failing $fail TNS [format %.3f $tns] near(<$slack_limit) [llength $paths]"
set k [get_cells -hier -filter {NAME =~ */inst && PARENT =~ *hpwl_gradient_aie_CU_top_1}]
if {[llength $k] == 0} { set k [get_cells -hier -filter {NAME =~ *hpwl_gradient_aie_CU_top_1}] }
puts $th "kernel cell: $k"
close $th
report_utilization -cells $k -file ${out_txt}.util
report_utilization -cells $k -hierarchical -hierarchical_depth 6 -file ${out_txt}.hier
