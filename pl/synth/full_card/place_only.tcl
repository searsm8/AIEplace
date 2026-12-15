# place_only.tcl -- PLACE_DESIGN.TCL.POST hook for build.sh PLACE_ONLY=1: save the placed design and Vivado's congestion
# reports, then stop the run before routing. full_card_1 died in the router at congestion level 6 and left no checkpoint,
# so nothing said which kernel filled the hot windows. The deliberate error ends impl_1 here. Meow.
set out_dir [file normalize [pwd]]
write_checkpoint -force $out_dir/placed_for_congestion.dcp
report_design_analysis -congestion -file $out_dir/congestion_placed.rpt
report_design_analysis -complexity -hierarchical_depth 3 -file $out_dir/complexity_placed.rpt
foreach pb [get_pblocks] { report_utilization -pblocks $pb -append -file $out_dir/pblock_util_placed.rpt }
puts "place_only.tcl: wrote placed_for_congestion.dcp and reports to $out_dir"
error "place_only.tcl: stopping after placement on purpose (PLACE_ONLY=1)"
