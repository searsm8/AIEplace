# place_dump.tcl <routed.dcp> <out.csv> <kernel_inst>: every placed primitive of the kernel with its site's RPM grid
# position, for place_map.py's hierarchy-coloured die view (#48 congestion). Meow.
lassign $argv dcp out_csv kernel_inst
open_checkpoint $dcp
set fh [open $out_csv w]
puts $fh "x,y,type,cell"
foreach c [get_cells -hier -filter "IS_PRIMITIVE && NAME =~ top_i/ulp/${kernel_inst}/*"] {
    set site [get_sites -quiet -of_objects $c]
    if {$site eq ""} continue
    puts $fh "[get_property RPM_X $site],[get_property RPM_Y $site],[get_property PRIMITIVE_GROUP $c],$c"
}
close $fh
