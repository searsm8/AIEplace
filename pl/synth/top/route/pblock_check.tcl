# pblock_check.tcl <opt.dcp> <pblocks.tcl> <out.rpt>: source a Pblock script on a pre-placement checkpoint and report each
# Pblock's utilization against its sites, so a floorplan that cannot hold its CU fails in minutes, not after a 13 h
# link. Meow.
lassign $argv dcp script out
open_checkpoint $dcp
# A routed checkpoint already holds the Pblocks its own link made; drop them so the script under test starts clean. Meow.
set old [get_pblocks -quiet -regexp {pblock_(cu|bank).*}]
if {[llength $old]} { delete_pblocks $old }
source $script
file delete -force $out
foreach pb [get_pblocks -regexp {pblock_(cu|bank).*}] { report_utilization -pblocks $pb -file $out -append }
# A Pblock must range every primitive type of its cells (HDPR-18); utilization alone missed this in ft_cu. Meow.
report_drc -name drc_hdpr18 -checks {HDPR-18} -file $out -append
set violations [llength [get_drc_violations -quiet -name drc_hdpr18]]
puts "pblock_check: HDPR-18 violations: $violations"
if {$violations} { exit 1 }
