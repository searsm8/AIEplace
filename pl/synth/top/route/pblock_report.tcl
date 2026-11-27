# pblock_report.tcl <dcp> <out.rpt>: each CU / bank Pblock's utilization and the congestion analysis of a placed or
# routed checkpoint, so a failed route (ft_cu2: router refused, global congestion level 6) can be read per Pblock. Meow.
lassign $argv dcp out
open_checkpoint $dcp
file delete -force $out
foreach pb [get_pblocks -regexp {pblock_(cu|bank).*}] { report_utilization -pblocks $pb -file $out -append }
report_design_analysis -congestion -file $out.congestion
