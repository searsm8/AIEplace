# place_reports.tcl -- PLACE_DESIGN.TCL.POST hook of every full_card run: save the placed design and Vivado's congestion
# reports before routing. full_card_1 died in the router at congestion level 6 and left no checkpoint, so nothing said
# which kernel filled the hot windows. place_only.tcl sources this and then stops the run. Meow.
set out_dir [file normalize [pwd]]
write_checkpoint -force $out_dir/placed_for_congestion.dcp
report_design_analysis -congestion -file $out_dir/congestion_placed.rpt
report_design_analysis -complexity -hierarchical_depth 3 -file $out_dir/complexity_placed.rpt
report_timing_summary -max_paths 10 -file $out_dir/timing_placed.rpt
foreach pb [get_pblocks] { report_utilization -pblocks $pb -append -file $out_dir/pblock_util_placed.rpt }
puts "place_reports.tcl: wrote placed_for_congestion.dcp and reports to $out_dir"
