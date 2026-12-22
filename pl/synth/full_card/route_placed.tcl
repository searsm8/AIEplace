# route_placed.tcl <placed.dcp> <out_dir>: route a PLACE_ONLY run's checkpoint without repeating the link and the
# placement (~3 h). Answers whether it routes and meets timing; the xclbin still needs a full build.sh run. The
# checkpoint and reports are saved before post-route phys_opt, so a failed route leaves its evidence. Meow.
lassign $argv placed_dcp out_dir
file mkdir $out_dir
set_param general.maxThreads 8
open_checkpoint $placed_dcp
proc save_reports {out_dir stage} {
    write_checkpoint -force $out_dir/$stage.dcp
    report_route_status -file $out_dir/${stage}_route_status.rpt
    report_timing_summary -max_paths 10 -file $out_dir/${stage}_timing.rpt
    report_design_analysis -congestion -file $out_dir/${stage}_congestion.rpt
}
set route_failed [catch {route_design} route_message]
puts "route_placed.tcl: route_design failed=$route_failed $route_message"
save_reports $out_dir routed
if {!$route_failed} {
    phys_opt_design -directive AggressiveExplore
    save_reports $out_dir routed_physopt
}
puts "route_placed.tcl: done"
