# capacity.tcl <dcp>: the sites of pblocks.tcl's kernel Pblocks, per type, on any checkpoint of the VCK5000 platform (a
# routed density_kernel or full-top link), and per clock region of the dynamic region; to size the boxes before a
# link. vivado -mode batch -source capacity.tcl -tclargs <dcp>. Meow.
lassign $argv dcp
open_checkpoint $dcp
set parent [get_pblocks -quiet pblock_dynamic_region]
array set avail {}
foreach s [get_sites -of_objects $parent] {
    set t [get_property SITE_TYPE $s]
    # A DSP58_CPLX site pairs two DSP sites and holds no DSP58 / DSPFP32 of its own. Meow.
    if {$t eq "DSP58_CPLX" || ![regexp {^(SLICE|DSP|RAMB36|URAM)} $t -> kind]} continue
    set key "[get_property CLOCK_REGION $s],$kind"
    if {[info exists avail($key)]} { incr avail($key) } else { set avail($key) 1 }
}
foreach key [lsort [array names avail]] { puts "region $key $avail($key)" }
set ::CAPACITY_ONLY 1
source [file join [file dirname [info script]] pblocks.tcl]
