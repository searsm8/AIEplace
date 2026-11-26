# window_tiles.tcl <routed.dcp> <windows.txt> <out_windows.csv> <out_calib.csv> <kernel_inst>: congestion windows
# (windows.txt: "label level tileA tileB" per line, from report_design_analysis) as tile GRID_POINTs, plus a sample of
# kernel cells with both their site's RPM and their tile's GRID_POINT, so place_map.py can draw the windows over
# place_dump.tcl's RPM coordinates. Meow.
lassign $argv dcp windows out_windows out_calib kernel_inst
open_checkpoint $dcp
set fw [open $out_windows w]
puts $fw "label,level,gx0,gy0,gx1,gy1"
set fin [open $windows r]
while {[gets $fin line] >= 0} {
    lassign $line label level a b
    set ta [get_tiles -quiet $a]; set tb [get_tiles -quiet $b]
    if {$ta eq "" || $tb eq ""} continue
    puts $fw "$label,$level,[get_property GRID_POINT_X $ta],[get_property GRID_POINT_Y $ta],[get_property GRID_POINT_X $tb],[get_property GRID_POINT_Y $tb]"
}
close $fin
close $fw
set fc [open $out_calib w]
puts $fc "rpm_x,rpm_y,grid_x,grid_y"
set cells [get_cells -hier -filter "IS_PRIMITIVE && NAME =~ top_i/ulp/${kernel_inst}/*"]
set step [expr {max(1, [llength $cells] / 4000)}]
for {set i 0} {$i < [llength $cells]} {incr i $step} {
    set site [get_sites -quiet -of_objects [lindex $cells $i]]
    if {$site eq ""} continue
    set tile [get_tiles -of_objects $site]
    puts $fc "[get_property RPM_X $site],[get_property RPM_Y $site],[get_property GRID_POINT_X $tile],[get_property GRID_POINT_Y $tile]"
}
close $fc
