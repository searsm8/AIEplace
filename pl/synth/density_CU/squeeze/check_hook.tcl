# check_hook.tcl <dcp> <hook.tcl>: source a squeeze Pblock hook on an existing checkpoint of density_CU_top and run the
# Pblock DRCs, minutes instead of a link (HDPR-23: a range outside the dynamic region). Meow.
lassign $argv dcp hook
open_checkpoint $dcp
# The checkpoint's own build may have made bank-column Pblocks already. Meow.
foreach pb [get_pblocks -quiet pblock_bank_cols_*] { delete_pblocks $pb }
foreach pb [get_pblocks -quiet pblock_density_squeeze] { delete_pblocks $pb }
source $hook
report_drc -checks [get_drc_checks {HDPR-* UTLZ-*}] -file [file rootname $hook]_drc.txt
puts "check_hook.tcl: done"
