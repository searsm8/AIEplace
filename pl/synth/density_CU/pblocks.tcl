# pblocks.tcl -- pre-place_design hook (build.sh, PBLOCKS=1): one Pblock per clock region holding whole bank
# columns of the density kernel, so a bank column's 8 banks (16 URAMs) sit together
# instead of scattered along the die-height URAM columns (bd_gather, 2026-11-15: bank column 3's banks landed at
# Y16, Y24-29 and Y65-67). Regions: a compact 2 x 3 block of clock regions; X1Y2 and X1Y3 also hold URAM column 0,
# so they take two bank columns each (36 and 48 URAM sites). Only the URAMs: the logic is left to the placer, which
# pulls it after its banks. Adding the deposit units too failed placement (bd_gather_pb2: opt_design merged their
# FIFOs' shift registers into carry chains that straddle a Pblock edge, Place 30-305 x 100, "failed to commit all
# instances"). Whole instances are added, and collections are never turned into Tcl lists (Vivado truncates those
# at 500). Meow.
set kernel top_i/ulp/density_CU_top_1/inst
set groups {
    X1Y3 {0 1}
    X1Y2 {2 3}
    X3Y2 {4}
    X3Y3 {5}
    X3Y1 {6}
    X1Y1 {7}
}
# The HLS instance of bank b (bd_gather, ac96348): banks 0..9 keep the plain name, numbered oddly (0 -> rho_URAM_U,
# 1..9 -> rho_URAM_<k+1>_U..rho_URAM_<k+9>_U), banks 10..63 the static's mangled one. Read off the order of the banks'
# ports on load_field in the HLS Verilog; an inference, which only placement depends on (a wrong bank in a Pblock is
# slower, never wrong). The offset k moves whenever HLS numbers other arrays first (27 before bc4eace, 30 after its
# four slow lists), so it is read from the netlist: the lowest plain number is bank 1. The count check below stops the
# build if a rebuild renames them some other way. Meow.
set plain_bank_lowest 1000
foreach name [get_property NAME [get_cells -quiet $kernel/rho_URAM_*_U]] {
    if {[regexp {rho_URAM_(\d+)_U$} $name -> n] && $n < $plain_bank_lowest} { set plain_bank_lowest $n }
}
proc bank_instance {b} {
    global plain_bank_lowest
    if {$b == 0} { return rho_URAM_U }
    if {$b < 10} { return rho_URAM_[expr {$plain_bank_lowest - 1 + $b}]_U }
    return p_ZZ14density_CU_topE8rho_URAM_${b}_U
}
# A nested Pblock must lie inside the dynamic region's Pblock (HDPR-23), and a whole clock region does not (the
# static shell owns some of its sites). So each child is the parent's own ranges cut to the clock region's box, per
# site type: a range "TYPE_XaYb:TYPE_XcYd" and the region's TYPE sites' bounding box, intersected. Meow.
proc site_xy {site} {
    regexp {^(.*)_X(\d+)Y(\d+)$} $site -> type x y
    return [list $type $x $y]
}
proc region_ranges {parent region} {
    array set lo_x {}; array set hi_x {}; array set lo_y {}; array set hi_y {}
    foreach site [get_sites -of_objects [get_clock_regions $region]] {
        lassign [site_xy $site] type x y
        if {![info exists lo_x($type)]} { set lo_x($type) $x; set hi_x($type) $x; set lo_y($type) $y; set hi_y($type) $y; continue }
        if {$x < $lo_x($type)} { set lo_x($type) $x }
        if {$x > $hi_x($type)} { set hi_x($type) $x }
        if {$y < $lo_y($type)} { set lo_y($type) $y }
        if {$y > $hi_y($type)} { set hi_y($type) $y }
    }
    set ranges {}
    foreach range [get_property GRID_RANGES $parent] {
        if {![regexp {^(.*)_X(\d+)Y(\d+):(.*)_X(\d+)Y(\d+)$} $range -> type x0 y0 type1 x1 y1]} continue
        if {![info exists lo_x($type)]} continue
        set ax [expr {max($x0, $lo_x($type))}]; set bx [expr {min($x1, $hi_x($type))}]
        set ay [expr {max($y0, $lo_y($type))}]; set by [expr {min($y1, $hi_y($type))}]
        if {$ax <= $bx && $ay <= $by} { lappend ranges ${type}_X${ax}Y${ay}:${type}_X${bx}Y${by} }
    }
    return $ranges
}
set parent [get_pblocks -quiet pblock_dynamic_region]
foreach {region bank_cols} $groups {
    set pb [create_pblock pblock_bank_cols_$region]
    set ranges [region_ranges $parent $region]
    resize_pblock $pb -add $ranges
    set_property PARENT $parent $pb
    puts "pblocks.tcl: $pb: [llength $ranges] site ranges from the dynamic region inside clock region $region"
    set urams 0
    foreach u $bank_cols {
        for {set r 0} {$r < 8} {incr r} {
            set b [expr {8 * $u + $r}]
            set uram [get_cells -quiet $kernel/[bank_instance $b]]
            if {[llength $uram]} { add_cells_to_pblock $pb $uram; incr urams }
        }
    }
    puts "pblocks.tcl: $pb (bank columns $bank_cols): $urams banks"
    if {$urams != 8 * [llength $bank_cols]} {
        error "pblocks.tcl: $pb found $urams banks, want [expr {8 * [llength $bank_cols]}]: the HLS names moved"
    }
}
