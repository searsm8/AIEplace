# pblocks.tcl -- pre-place_design hook for the full top's link (synth/top/route/build.sh, PBLOCKS=1): the density
# banks' URAMs held to clock regions, one bank column per region (two where the region has two URAM columns), as
# synth/bin_density_CU/pblocks.tcl does for the density kernel alone (bd_gather_pb4 closed with it; unconstrained,
# Vivado scattered every bank column along the die-height URAM columns). Only the density CU's 128 URAMs are
# constrained; the gradient CU's 256 and all logic are left to the placer. Same regions as the standalone. Meow.
set kernel top_i/ulp/top_1/inst
set groups {
    X1Y3 {0 1}
    X1Y2 {2 3}
    X3Y2 {4}
    X3Y3 {5}
    X3Y1 {6}
    X1Y1 {7}
}
# The HLS instance of bank b in the full top (C-synth of a00cb53, Vitis HLS 2022.2): the standalone kernel's scheme with
# another offset -- bank 0 rho_URAM_U, 1..9 rho_URAM_39_U..rho_URAM_47_U, 10..63 the static's mangled name -- read off the
# bin_density module's port order in top.v. The count check below stops the build if v++'s HLS names them otherwise. Meow.
proc bank_instance {b} {
    if {$b == 0} { return rho_URAM_U }
    if {$b < 10} { return rho_URAM_[expr {38 + $b}]_U }
    return p_ZZ3topE8rho_URAM_${b}_U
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
