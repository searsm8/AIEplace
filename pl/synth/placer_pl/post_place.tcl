# post_place.tcl -- post-place_design hook for the placer_pl link (build.sh): the placed checkpoint and the placer's
# congestion analysis, in the impl_1 run folder. v++ keeps no checkpoint before routing, so without this a link that
# places but does not route (try 3, 2026-11-27) leaves nothing to ask which cells sit in a congested region. Meow.
write_checkpoint -force top_wrapper_placed.dcp
report_design_analysis -congestion -file placed_congestion.rpt
