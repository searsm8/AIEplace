# pblocks_cu.tcl -- pre-place_design hook for the full top's link (synth/top/route/build.sh, PBLOCKS=cu): one Pblock per
# CU, plus the density banks' URAM Pblocks of pblocks.tcl. In ft_pb (bank Pblocks only, WNS -0.551) every CU was spread
# over most of the die and 91 % of a failing path's delay was wire inside one CU (HANDOFF_45_full_top section 4.2).
#
# Site budget (ft_pb's checkpoint, synth/top/route/region_map.tcl): DSPs exist only in columns X2..X7; URAM in X1, X3,
# X5, X7, X9. The gradient's 256 URAMs and the 128 banks are 384 of 463, so the gradient must own every URAM column on
# the right (X5/X7/X9, all rows: 249) plus X3Y4 and X1Y4. Pblocks therefore split by site type: the banks own only their
# regions' URAM sites, the gradient owns the right side's URAM sites, and each CU owns the logic sites (SLICE, DSP,
# RAMB) of its own rectangle. No two Pblocks share a site.
#
#   CU (LUT in ft_pb)             logic regions (no URAM)          LUT capacity   DSP (need)
#   gradient (130 K) + its URAMs  X6Y2:X9Y2, X5Y3:X9Y4, X3Y4:X4Y4  ~326 K (40 %)  ~700 (288)
#   step (71 K)                   X5Y1:X9Y1                        ~127 K (56 %)  276 (160)
#   deposit (116 K)               X1Y1:X4Y1, X0Y2:X2Y2             175 K (66 %)   372 (238)
#   combine (36 K)                X3Y2:X5Y2                        ~80 K (45 %)   ~288 (120)
#   gather + slow + field load    X0Y3:X4Y3, X0Y4:X2Y4             173 K (41 %)   332 (238)
#     (71 K)
# Capacities from synth/top/route/pblock_check.tcl on ft_pb's checkpoint. The first cut had step at 67 % and combine
# at 64 % LUT, so each took one region of the gradient's logic (X9Y1, X5Y2); the gradient keeps every URAM column.
# The m_axi adapters, control and top-level float ops stay unconstrained, next to their NMUs. Meow.
set kernel top_i/ulp/top_1/inst
set parent [get_pblocks -quiet pblock_dynamic_region]

# Same regions and HLS names as pblocks.tcl. Meow.
set bank_groups {
    X1Y3 {0 1}
    X1Y2 {2 3}
    X3Y2 {4}
    X3Y3 {5}
    X3Y1 {6}
    X1Y1 {7}
}
proc bank_instance {b} {
    if {$b == 0} { return rho_URAM_U }
    if {$b < 10} { return rho_URAM_[expr {38 + $b}]_U }
    return p_ZZ3topE8rho_URAM_${b}_U
}

# The parent's ranges cut to one clock region's box, per site type, keeping the types that match type_pattern
# (pblocks.tcl's region_ranges with a type filter): a nested Pblock must lie inside the dynamic region (HDPR-23). Meow.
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
# Every clock region in the rectangle "XaYb:XcYd". Meow.
proc regions_in {box} {
    regexp {^X(\d+)Y(\d+):X(\d+)Y(\d+)$} $box -> x0 y0 x1 y1
    set out {}
    for {set y $y0} {$y <= $y1} {incr y} { for {set x $x0} {$x <= $x1} {incr x} { lappend out X${x}Y${y} } }
    return $out
}
set LOGIC {^(SLICE|DSP|RAMB)}
set URAM  {^URAM}

proc make_pblock {name parent pieces} {
    set pb [create_pblock $name]
    set ranges {}
    foreach {box pattern} $pieces {
        foreach region [regions_in $box] { set ranges [concat $ranges [region_ranges $parent $region $pattern]] }
    }
    resize_pblock $pb -add $ranges
    set_property PARENT $parent $pb
    puts "pblocks_cu.tcl: $name: [llength $ranges] site ranges"
    return $pb
}
# Each CU instance by its HLS name (grp_<function>_fu_<n>; n changes with any edit, so match by prefix), exactly one. Meow.
proc add_cu {pb kernel patterns} {
    foreach pattern $patterns {
        # Hierarchical instances only: registers named after the call (e.g. ..._fu_2865_ap_start_reg) also match a glob. Meow.
        set cells [get_cells -quiet -regexp -filter {!IS_PRIMITIVE} "$kernel/${pattern}_fu_\[0-9\]+"]
        if {[llength $cells] != 1} { error "pblocks_cu.tcl: $kernel/${pattern}_fu_<n> matched [llength $cells] instances ($cells), want 1" }
        add_cells_to_pblock $pb $cells
        puts "pblocks_cu.tcl: [get_property NAME $pb] <- $cells"
    }
}

foreach {region bank_cols} $bank_groups {
    set pb [make_pblock pblock_bank_cols_$region $parent [list ${region}:${region} $URAM]]
    set urams 0
    foreach u $bank_cols {
        for {set r 0} {$r < 8} {incr r} {
            # The URAM primitive only: the bank's HLS wrapper also holds address-mux LUTs, which a URAM-only Pblock
            # cannot range (HDPR-18 failed ft_cu's place after 4.5 h); those LUTs float. Meow.
            set uram [get_cells -quiet -hierarchical -filter "NAME =~ $kernel/[bank_instance [expr {8 * $u + $r}]]/* && PRIMITIVE_TYPE =~ BLOCKRAM.URAM.*"]
            if {[llength $uram]} { add_cells_to_pblock $pb $uram; incr urams }
        }
    }
    if {$urams != 8 * [llength $bank_cols]} { error "pblocks_cu.tcl: $pb found $urams banks, want [expr {8 * [llength $bank_cols]}]: the HLS names moved" }
}

set pb [make_pblock pblock_cu_gradient $parent [list \
    X6Y2:X9Y2 $LOGIC X5Y3:X9Y4 $LOGIC X3Y4:X4Y4 $LOGIC \
    X5Y1:X9Y4 $URAM X3Y4:X3Y4 $URAM X1Y4:X1Y4 $URAM]]
add_cu $pb $kernel {grp_hpwl_gradient_CU}

set pb [make_pblock pblock_cu_step $parent [list X5Y1:X9Y1 $LOGIC]]
add_cu $pb $kernel {grp_step_pass}

set pb [make_pblock pblock_cu_deposit $parent [list X1Y1:X4Y1 $LOGIC X0Y2:X2Y2 $LOGIC]]
add_cu $pb $kernel {grp_bin_density}

set pb [make_pblock pblock_cu_combine $parent [list X3Y2:X5Y2 $LOGIC]]
add_cu $pb $kernel {grp_combine_pass}

set pb [make_pblock pblock_cu_gather $parent [list X0Y3:X4Y3 $LOGIC X0Y4:X2Y4 $LOGIC]]
add_cu $pb $kernel {grp_gather_region_slots grp_slow_forces grp_load_field}
