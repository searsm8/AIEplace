# pblocks_squeeze.tcl -- pre-place_design hook for the standalone density_CU_top link (route/build.sh, PLACE_PRE): the
# kernel boxed into the footprint it gets in the full placement design, with its bank-column Pblocks nested inside.
# The footprint comes from placer_pl try 10 (density took X0..X3 Y1..Y4 + part of X4Y1..Y2) and the run-8 AIE link,
# with the target design's neighbours where the integration plan puts them: the field mover in the Y4 row X0..X3 plus X0Y3,
# update_CU in X4Y3..Y4 + X5..X6, the WA mover on X7..X9 + X5's URAM (squeeze/footprint.tcl, fp_table.py; report
# REPORT_45_density_squeeze). Ranges are clock regions cut to pblock_dynamic_region's own (HDPR-23). A variant is a
# small hook that sets `box` and/or `bank_groups`, then sources this file (squeeze/try_*.tcl). Meow.
set kernel top_i/ulp/density_CU_top_1
set parent [get_pblocks -quiet pblock_dynamic_region]

set ALL {^(SLICE|DSP|RAMB|URAM)}
set NOURAM {^(SLICE|DSP|RAMB)}
set NORAMB {^(SLICE|DSP|URAM)}
# The field mover gets X0Y3 and X2Y3's block RAM: Y4 alone has 58 RAMB36 sites against its ~95 (field session,
# run-8 probe), and density placed no block RAM in X2Y3 alone or in try 10 (it uses ~50 of the box's ~370).
# X3Y3's 24 URAM are the WA mover's. Meow.
if {![info exists box]} { set box {X0Y1:X3Y2 ALL X1Y3:X1Y3 ALL X2Y3:X2Y3 NORAMB X3Y3:X3Y3 NOURAM X4Y1:X4Y2 ALL} }
# Bank columns per region; "5:0-3" is banks 0..3 of bank column 5. The default is try 10's layout. Meow.
if {![info exists bank_groups]} {
    set bank_groups {
        X1Y3 {0 1}
        X1Y2 {2 3}
        X3Y2 {4 5:0-3}
        X3Y1 {6 5:4-7}
        X1Y1 {7}
    }
}

proc region_ranges {parent region type_pattern} {
    array set lo_x {}; array set hi_x {}; array set lo_y {}; array set hi_y {}
    foreach site [get_sites -of_objects [get_clock_regions $region]] {
        regexp {^(.*)_X(\d+)Y(\d+)$} $site -> type x y
        if {![info exists lo_x($type)]} { set lo_x($type) $x; set hi_x($type) $x; set lo_y($type) $y; set hi_y($type) $y; continue }
        if {$x < $lo_x($type)} { set lo_x($type) $x }
        if {$x > $hi_x($type)} { set hi_x($type) $x }
        if {$y < $lo_y($type)} { set lo_y($type) $y }
        if {$y > $hi_y($type)} { set hi_y($type) $y }
    }
    set ranges {}
    foreach range [get_property GRID_RANGES $parent] {
        if {![regexp {^(.*)_X(\d+)Y(\d+):(.*)_X(\d+)Y(\d+)$} $range -> type x0 y0 type1 x1 y1]} continue
        if {![regexp $type_pattern $type]} continue
        if {![info exists lo_x($type)]} continue
        set ax [expr {max($x0, $lo_x($type))}]; set bx [expr {min($x1, $hi_x($type))}]
        set ay [expr {max($y0, $lo_y($type))}]; set by [expr {min($y1, $hi_y($type))}]
        if {$ax <= $bx && $ay <= $by} { lappend ranges ${type}_X${ax}Y${ay}:${type}_X${bx}Y${by} }
    }
    return $ranges
}
proc regions_in {box} {
    regexp {^X(\d+)Y(\d+):X(\d+)Y(\d+)$} $box -> x0 y0 x1 y1
    set out {}
    for {set y $y0} {$y <= $y1} {incr y} { for {set x $x0} {$x <= $x1} {incr x} { lappend out X${x}Y${y} } }
    return $out
}

set squeeze [create_pblock pblock_density_squeeze]
set ranges {}
foreach {piece kind} $box {
    foreach region [regions_in $piece] { set ranges [concat $ranges [region_ranges $parent $region [set $kind]]] }
}
resize_pblock $squeeze -add $ranges
set_property PARENT $parent $squeeze
add_cells_to_pblock $squeeze [get_cells $kernel]
puts "pblocks_squeeze.tcl: $squeeze = $box, [llength $ranges] site ranges"

# The HLS instance of bank b: as density_CU/pblocks.tcl (offset read from the netlist). The banks sit in the top
# (bin_density + density_force_slots) or one level down, in density_CU's instance (one density_region): bank 0 says
# which. Meow.
set bank0 [get_cells -quiet -hierarchical -filter "NAME =~ $kernel/inst/* && NAME =~ */rho_URAM_U"]
if {[llength $bank0] != 1} { error "pblocks_squeeze.tcl: [llength $bank0] cells named rho_URAM_U under $kernel/inst" }
set bank_parent [string range $bank0 0 [expr {[string last / $bank0] - 1}]]
set plain_bank_lowest 1000
foreach name [get_property NAME [get_cells -quiet $bank_parent/rho_URAM_*_U]] {
    if {[regexp {rho_URAM_(\d+)_U$} $name -> n] && $n < $plain_bank_lowest} { set plain_bank_lowest $n }
}
proc bank_instance {b} {
    global plain_bank_lowest
    if {$b == 0} { return rho_URAM_U }
    if {$b < 10} { return rho_URAM_[expr {$plain_bank_lowest - 1 + $b}]_U }
    return p_ZZ14density_CU_topE8rho_URAM_${b}_U
}
foreach {region bank_cols} $bank_groups {
    set pb [create_pblock pblock_bank_cols_$region]
    resize_pblock $pb -add [region_ranges $squeeze $region $ALL]
    set_property PARENT $squeeze $pb
    set urams 0
    set want 0
    foreach u $bank_cols {
        set lo 0
        set hi 7
        regexp {^(\d+):(\d+)-(\d+)$} $u -> u lo hi
        incr want [expr {$hi - $lo + 1}]
        for {set r $lo} {$r <= $hi} {incr r} {
            set uram [get_cells -quiet $bank_parent/[bank_instance [expr {8 * $u + $r}]]]
            if {[llength $uram]} { add_cells_to_pblock $pb $uram; incr urams }
        }
    }
    puts "pblocks_squeeze.tcl: $pb (bank columns $bank_cols): $urams banks"
    if {$urams != $want} { error "pblocks_squeeze.tcl: $pb found $urams banks, want $want: the HLS names moved" }
}

# `relays` {region {fifo ...} ...}: the gather's quad_relay FIFOs (density_force_CU.hpp: the route into a relay and its
# copies out) join the Pblock of the region whose columns they feed, so the one long copy ends there and the short ones
# stay local. The relay itself is only wires after synthesis; the FIFOs hold the 706-bit quads. Meow.
if {[info exists relays]} {
    foreach {region fifos} $relays {
        set cells {}
        foreach fifo $fifos {
            set cells [concat $cells [get_cells -quiet -hierarchical -filter "NAME =~ $kernel/inst/*/${fifo}_U && !IS_PRIMITIVE"]]
        }
        if {[llength $cells] != [llength $fifos]} { error "pblocks_squeeze.tcl: found {$cells} for FIFOs {$fifos}" }
        add_cells_to_pblock [get_pblocks pblock_bank_cols_$region] $cells
        puts "pblocks_squeeze.tcl: $fifos -> pblock_bank_cols_$region"
    }
}

# Sites the box offers per type, against the kernel's need: printed for the report, and an error if a type is short. Meow.
array set have {SLICE 0 DSP 0 RAMB36 0 URAM 0}
foreach site [get_sites -quiet -of_objects $squeeze] {
    set t [get_property SITE_TYPE $site]
    if {$t eq "DSP58_CPLX"} continue
    if {[regexp {^(SLICE|DSP|RAMB36|URAM)} $t -> kind]} { incr have($kind) }
}
set cells [get_cells -quiet -hierarchical -filter "IS_PRIMITIVE && NAME =~ $kernel/*"]
set need(URAM) [llength [filter -quiet $cells {PRIMITIVE_TYPE =~ BLOCKRAM.URAM.*}]]
set need(DSP) [llength [get_cells -quiet -hierarchical -filter "REF_NAME =~ DSP* && PRIMITIVE_LEVEL == MACRO && NAME =~ $kernel/*"]]
puts "pblocks_squeeze.tcl: box sites SLICE $have(SLICE) DSP $have(DSP) RAMB36 $have(RAMB36) URAM $have(URAM); kernel URAM $need(URAM) DSP $need(DSP)"
foreach kind {URAM DSP} {
    if {$need($kind) > $have($kind)} { error "pblocks_squeeze.tcl: box has $have($kind) $kind, kernel needs $need($kind)" }
}
