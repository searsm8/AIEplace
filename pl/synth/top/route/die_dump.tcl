# die_dump.tcl <dcp> <out_dir> <windows.txt> [num_paths]: one checkpoint open for the full top's die view
# (die_view.py). Writes to <out_dir>:
#   place.csv    every placed kernel primitive: RPM x, y, primitive group, cell
#   windows.csv  the congestion windows of windows.txt as tile GRID_POINTs
#   calib.csv    a sample of kernel cells with both RPM and GRID_POINT, to map windows onto RPM
#   paths.csv    the worst num_paths setup paths (one per endpoint): slack, start/end RPM, logic levels, route delay
# The windows/calib part is window_tiles.tcl's (bin_density_CU/route), here for kernel top_1. Meow.
lassign $argv dcp out_dir windows num_paths
if {$num_paths eq ""} { set num_paths 5000 }
open_checkpoint $dcp
set kernel top_i/ulp/top_1/inst

set fh [open $out_dir/place.csv w]
puts $fh "x,y,type,cell"
foreach c [get_cells -hier -filter "IS_PRIMITIVE && NAME =~ ${kernel}/*"] {
    set site [get_sites -quiet -of_objects $c]
    if {$site eq ""} continue
    puts $fh "[get_property RPM_X $site],[get_property RPM_Y $site],[get_property PRIMITIVE_GROUP $c],$c"
}
close $fh

set fw [open $out_dir/windows.csv w]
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

set fc [open $out_dir/calib.csv w]
puts $fc "rpm_x,rpm_y,grid_x,grid_y"
set cells [get_cells -hier -filter "IS_PRIMITIVE && NAME =~ ${kernel}/*"]
set step [expr {max(1, [llength $cells] / 4000)}]
for {set i 0} {$i < [llength $cells]} {incr i $step} {
    set site [get_sites -quiet -of_objects [lindex $cells $i]]
    if {$site eq ""} continue
    set tile [get_tiles -of_objects $site]
    puts $fc "[get_property RPM_X $site],[get_property RPM_Y $site],[get_property GRID_POINT_X $tile],[get_property GRID_POINT_Y $tile]"
}
close $fc

# Start and end coordinates of the worst paths: how far a failing path travels, and between which CUs. Meow.
set fp [open $out_dir/paths.csv w]
puts $fp "slack,levels,datapath_delay,route_delay,sx,sy,ex,ey,start,end"
foreach p [get_timing_paths -setup -max_paths $num_paths -nworst 1 -slack_lesser_than 0 -group [get_clocks -of_objects [get_pins ${kernel}/ap_clk]]] {
    set sp [get_cells -quiet -of_objects [get_property STARTPOINT_PIN $p]]
    set ep [get_cells -quiet -of_objects [get_property ENDPOINT_PIN $p]]
    set ss [get_sites -quiet -of_objects $sp]; set es [get_sites -quiet -of_objects $ep]
    if {$ss eq "" || $es eq ""} continue
    puts $fp "[get_property SLACK $p],[get_property LOGIC_LEVELS $p],[get_property DATAPATH_DELAY $p],[get_property DATAPATH_NET_DELAY $p],[get_property RPM_X $ss],[get_property RPM_Y $ss],[get_property RPM_X $es],[get_property RPM_Y $es],$sp,$ep"
}
close $fp
