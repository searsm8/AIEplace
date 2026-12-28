# window_cells.tcl <placed.dcp> <congestion.rpt> <out.txt>: who sits in each of report_design_analysis's congestion
# windows (post_place.tcl's placed_congestion.rpt). Per window: its clock regions, then its placed primitives counted
# by kernel and by the kernel's top-level module (top_i/ulp/<kernel>/inst/<module>). The router names no place when it
# gives up (Route 35-3), so the placer's windows over the placed checkpoint are where to look. Meow.
lassign $argv dcp rpt out
open_checkpoint $dcp
set fo [open $out w]
set fin [open $rpt r]
set stage ""
while {[gets $fin line] >= 0} {
    if {[string match "*Placer Final Level*" $line]} { set stage placer }
    if {[string match "*Router Initial*" $line]} { set stage router }
    set f [split $line |]
    if {[llength $f] < 10 || ![regexp {^\s*(\d+)\s*$} [lindex $f 3] -> level]} continue
    if {![regexp {\(([^,]+),([^)]+)\)} [lindex $f 4] -> a b]} continue
    set dir [string trim [lindex $f 1]]
    set type [string trim [lindex $f 2]]
    set ta [get_tiles $a]
    set tb [get_tiles $b]
    set x0 [expr {min([get_property GRID_POINT_X $ta], [get_property GRID_POINT_X $tb])}]
    set x1 [expr {max([get_property GRID_POINT_X $ta], [get_property GRID_POINT_X $tb])}]
    set y0 [expr {min([get_property GRID_POINT_Y $ta], [get_property GRID_POINT_Y $tb])}]
    set y1 [expr {max([get_property GRID_POINT_Y $ta], [get_property GRID_POINT_Y $tb])}]
    set tiles [get_tiles -filter "GRID_POINT_X >= $x0 && GRID_POINT_X <= $x1 && GRID_POINT_Y >= $y0 && GRID_POINT_Y <= $y1"]
    set regions [lsort -unique [get_property NAME [get_clock_regions -quiet -of_objects $tiles]]]
    set cells [get_cells -quiet -of_objects [get_sites -quiet -of_objects $tiles] -filter IS_PRIMITIVE]
    array unset by_kernel
    array unset by_module
    foreach name [get_property NAME $cells] {
        set parts [split $name /]
        set kernel [expr {[lindex $parts 1] eq "ulp" ? [lindex $parts 2] : "[lindex $parts 1] (platform)"}]
        incr by_kernel($kernel)
        if {[lindex $parts 3] eq "inst" && [llength $parts] > 5} { incr by_module($kernel/[lindex $parts 4]) }
    }
    puts $fo "== $stage $dir $type level $level  ($a, $b)  regions: $regions  primitives: [llength $cells]"
    # Vivado's own lsort wrapper rejects -stride, so the counts are sorted as {name count} pairs. Meow.
    set pairs {}
    foreach k [array names by_kernel] { lappend pairs [list $k $by_kernel($k)] }
    foreach p [lrange [lsort -index 1 -integer -decreasing $pairs] 0 5] { puts $fo [format "   %-40s %8d" {*}$p] }
    set pairs {}
    foreach m [array names by_module] { lappend pairs [list $m $by_module($m)] }
    foreach p [lrange [lsort -index 1 -integer -decreasing $pairs] 0 7] { puts $fo [format "      %-60s %8d" {*}$p] }
    flush $fo
}
close $fin
close $fo
