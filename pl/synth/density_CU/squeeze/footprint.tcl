# footprint.tcl <dcp> <out.txt>: per clock region of the dynamic region, the sites per type (SLICE, DSP, RAMB36, URAM)
# and how many of them each ulp kernel occupies, on a placed or routed checkpoint of the VCK5000 platform. Run it on
# placer_pl try 10 and on the run-8 combined link to read off where the other kernels sit, before boxing density in.
# vivado -mode batch -source footprint.tcl -tclargs <dcp> <out.txt>. Meow.
lassign $argv dcp out
open_checkpoint $dcp
set parent [get_pblocks -quiet pblock_dynamic_region]
proc kind_of {site_type} {
    # A DSP58_CPLX site pairs two DSP sites and holds nothing of its own; RAMB18 sites are halves of RAMB36. Meow.
    if {$site_type eq "DSP58_CPLX"} { return "" }
    if {[regexp {^(SLICE|DSP|RAMB36|URAM)} $site_type -> kind]} { return $kind }
    return ""
}
array set avail {}
foreach s [get_sites -of_objects $parent] {
    set kind [kind_of [get_property SITE_TYPE $s]]
    if {$kind eq ""} continue
    set key "[get_property CLOCK_REGION $s],$kind"
    if {[info exists avail($key)]} { incr avail($key) } else { set avail($key) 1 }
}
# A site is counted once per kernel, by its first ulp cell. Meow.
array set used {}
set kernels {}
foreach s [get_sites -quiet -filter IS_USED -of_objects $parent] {
    set kind [kind_of [get_property SITE_TYPE $s]]
    if {$kind eq ""} continue
    set cell [lindex [get_cells -quiet -of_objects $s] 0]
    if {$cell eq ""} continue
    set parts [split [get_property NAME $cell] /]
    set kernel [expr {[lindex $parts 1] eq "ulp" ? [lindex $parts 2] : "platform"}]
    if {[lsearch -exact $kernels $kernel] < 0} { lappend kernels $kernel }
    set key "[get_property CLOCK_REGION $s],$kind,$kernel"
    if {[info exists used($key)]} { incr used($key) } else { set used($key) 1 }
}
set fo [open $out w]
puts $fo "# $dcp"
puts $fo "# region kind avail [join $kernels { }]"
foreach key [lsort [array names avail]] {
    set row "[split $key ,] $avail($key)"
    foreach k $kernels { lappend row [expr {[info exists used($key,$k)] ? $used($key,$k) : 0}] }
    puts $fo $row
}
close $fo
