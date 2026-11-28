# pblocks.tcl -- pre-place_design hook for the placer_pl link (build.sh, PBLOCKS=1): one Pblock per kernel, each
# holding the WHOLE kernel instance, so its m_axi adapters and control sit inside its own region (in the one-kernel top
# the floating adapters and control were half of ft_cu2's worst paths, HANDOFF_45_full_top_20261117.md 4.5); and,
# nested inside the density kernel's, density_CU/pblocks.tcl's bank-column Pblocks (the routed density_kernel recipe).
#
# Each Pblock is a list of pieces {clock-region box, site-type pattern}, cut to the dynamic region (HDPR-23): the
# gradient's 256 URAMs need every right-side URAM column (X5/X7/X9: 249) plus a few more, so placer_pl also takes the
# URAM sites of REGIONS(placer_uram_extra), which nothing else uses. Before placement the hook checks every Pblock
# can hold its kernel, per site type, and stops the build (error) with the table if not: a place that cannot fit
# fails hours later (ft_cu: HDPR-18 after 4.5 h). Collections are never turned into Tcl lists (Vivado truncates
# those at 500). Meow.
set ulp top_i/ulp
set parent [get_pblocks -quiet pblock_dynamic_region]

set LOGIC  {^(SLICE|DSP|RAMB)}
set URAM   {^URAM}
set ALL    {^(SLICE|DSP|RAMB|URAM)}
# Kernel -> pieces. Placed by where each one's neighbours are: efield_CU_top at the top (the AIE array's PL interface
# is the die's north edge), density on the left with its bank columns (X1/X3, Y1..Y3, as in density_kernel), placer_pl
# on the right with the URAM columns its gradient CU needs. Sized with capacity.tcl on density_kernel's routed
# checkpoint (2026-11-27): the Y4 row is half height (66 DSP a column), so efield's 280 DSP need X4Y3 too (X0Y4:X4Y4
# alone: 198); the gradient's 256 URAM are 256 of the 260 in X5..X9 plus X3Y4. The first link's synthesis
# (2026-11-27) put placer_pl at 480 RAMB36 and efield at 95, against 502 and 93; density uses 126 of its 372, so the
# block RAM of its X4 column went to its neighbours, and efield took X3Y3's DSP column (a DSP pair's DSP58_CPLX site
# holds no DSPFP32: efield's box had 228 DSP sites, not 342). That link placed but did not route (try 3: congestion
# level 6-7, worst where efield's lent sites sat inside density, X3..X5 Y2..Y3). So each kernel now owns whole clock
# regions, the one exception being placer_pl's URAM beyond X5..X9 (the die's limit): efield takes X3Y3 and X4Y3 whole,
# density its X4 column back, and placer_pl no X4Y1 block RAM since its m_axi buffers moved to LUTRAM
# (placer_hls_pre.tcl, ~200 RAMB36 fewer). Capacities, sites: see the "capacity" lines of capacity.tcl. Meow.
set kernel_pieces {
    placer_pl_1      {X5Y1:X9Y4 ALL X3Y4:X3Y4 URAM}
    density_CU_top_1 {X0Y1:X4Y2 ALL X0Y3:X2Y3 ALL}
    efield_CU_top_1  {X0Y4:X4Y4 LOGIC X0Y4:X2Y4 URAM X3Y3:X4Y3 ALL}
}
# Headroom per site type: a Pblock fuller than this is reported as not fitting. Slices are the binding resource on
# this die (ft_pb: 88.9 % of slices at 53 % LUT), so they get the most room; URAM only needs its sites, not routing
# room, and the gradient's 256 of 260 is the die's own limit. Block RAM is the same kind of limit: placer_pl's 480 of
# 526 (91 %) is the most RAMB its side of the die has without reaching into density's bank columns. Meow.
array set FILL_MAX {SLICE 0.80 DSP 0.90 RAMB 0.95 URAM 0.99}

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
proc make_pblock {name parent pieces} {
    set pb [create_pblock $name]
    set ranges {}
    foreach {box kind} $pieces {
        set pattern [set ::$kind]
        foreach region [regions_in $box] { set ranges [concat $ranges [region_ranges $parent $region $pattern]] }
    }
    resize_pblock $pb -add $ranges
    set_property PARENT $parent $pb
    puts "pblocks.tcl: $name: [llength $ranges] site ranges"
    return $pb
}
# What a site counts as in the fit check; RAMB18 sites are halves of the RAMB36 ones, so they are not counted. Meow.
proc site_kind {site_type} {
    switch -glob -- $site_type {
        SLICE* { return SLICE }  DSP58_CPLX { return "" }  DSP* { return DSP }  RAMB36* { return RAMB }  URAM* { return URAM }
        default { return "" }
    }
}

# capacity.tcl sets CAPACITY_ONLY: the Pblocks' sites per type on any checkpoint of this platform, no cells. Meow.
if {[info exists ::CAPACITY_ONLY]} {
    foreach {kernel pieces} $kernel_pieces {
        set pb [make_pblock pblock_k_$kernel $parent $pieces]
        array unset have
        foreach kind {SLICE DSP RAMB URAM} { set have($kind) 0 }
        foreach site [get_sites -quiet -of_objects $pb] {
            set kind [site_kind [get_property SITE_TYPE $site]]
            if {$kind ne ""} { incr have($kind) }
        }
        puts [format "capacity %-17s SLICE %6d (LUT %7d)  DSP %5d  RAMB36 %4d  URAM %4d" $kernel $have(SLICE) [expr {8 * $have(SLICE)}] $have(DSP) $have(RAMB) $have(URAM)]
    }
    return
}

set kernel_pb [dict create]
foreach {kernel pieces} $kernel_pieces {
    set pb [make_pblock pblock_k_$kernel $parent $pieces]
    add_cells_to_pblock $pb [get_cells $ulp/$kernel]
    dict set kernel_pb $kernel $pb
}

# density_CU/pblocks.tcl's bank columns, nested in the density kernel's Pblock (their own regions' sites, all types).
# A bank column is 8 banks of 2 URAM, 16 of a region's 24. Bank column 5 left X3Y3 (now efield's) and is split
# between X3Y2 and X3Y1, the only density regions beside it with 8 URAM spare: "5:0-3" is banks 0..3 of column 5
# (all of it in one region was try 4's UTLZ-1, 32 URAM in X3Y2's 24). Meow.
set dkernel $ulp/density_CU_top_1/inst
set dparent [dict get $kernel_pb density_CU_top_1]
set bank_groups {
    X1Y3 {0 1}
    X1Y2 {2 3}
    X3Y2 {4 5:0-3}
    X3Y1 {6 5:4-7}
    X1Y1 {7}
}
set plain_bank_lowest 1000
foreach name [get_property NAME [get_cells -quiet $dkernel/rho_URAM_*_U]] {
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
    resize_pblock $pb -add [region_ranges $dparent $region $ALL]
    set_property PARENT $dparent $pb
    set urams 0
    set want 0
    foreach u $bank_cols {
        set lo 0
        set hi 7
        regexp {^(\d+):(\d+)-(\d+)$} $u -> u lo hi
        incr want [expr {$hi - $lo + 1}]
        for {set r $lo} {$r <= $hi} {incr r} {
            set uram [get_cells -quiet $dkernel/[bank_instance [expr {8 * $u + $r}]]]
            if {[llength $uram]} { add_cells_to_pblock $pb $uram; incr urams }
        }
    }
    puts "pblocks.tcl: $pb (bank columns $bank_cols): $urams banks"
    if {$urams != $want} {
        error "pblocks.tcl: $pb found $urams banks, want $want: the HLS names moved"
    }
}

# The fit check: per kernel Pblock and site type, the kernel's primitives against the Pblock's sites (the nested bank
# Pblocks lie inside the density kernel's, so its sites already count them). A SLICE holds 8 LUTs and 16 registers;
# the kernel needs the tighter of the two. LUTRAM / SRL and the DSP cascades are not modelled: the margins in FILL_MAX
# are for them. Meow.
set misfit {}
foreach {kernel pieces} $kernel_pieces {
    set pb [dict get $kernel_pb $kernel]
    array unset have; array unset need
    foreach kind {SLICE DSP RAMB URAM} { set have($kind) 0; set need($kind) 0 }
    foreach site [get_sites -quiet -of_objects $pb] {
        set kind [site_kind [get_property SITE_TYPE $site]]
        if {$kind ne ""} { incr have($kind) }
    }
    # Versal: a DSP58 / DSPFP32 is a MACRO of ~10 INTERNAL primitives, and two LUT cells can share one LUT site, so
    # DSPs are counted as macros and LUTs from report_utilization (its "CLB LUTs" packs them; placer_pl 298 K against
    # 417 K LUT cells). Meow.
    set cells [get_cells -quiet -hierarchical -filter "IS_PRIMITIVE && NAME =~ $ulp/$kernel/*"]
    set luts 0
    if {![regexp {\|\s*CLB LUTs\*?\s*\|\s*(\d+)} [report_utilization -cells [get_cells $ulp/$kernel] -return_string] -> luts]} {
        error "pblocks.tcl: no CLB LUTs line in report_utilization for $kernel"
    }
    set regs [llength [filter -quiet $cells {PRIMITIVE_GROUP == REGISTER}]]
    set need(SLICE) [expr {max(($luts + 7) / 8, ($regs + 15) / 16)}]
    set need(DSP) [llength [get_cells -quiet -hierarchical -filter "REF_NAME =~ DSP* && PRIMITIVE_LEVEL == MACRO && NAME =~ $ulp/$kernel/*"]]
    set need(URAM) [llength [filter -quiet $cells {PRIMITIVE_TYPE =~ BLOCKRAM.URAM.*}]]
    set ramb18 [llength [filter -quiet $cells {PRIMITIVE_TYPE =~ BLOCKRAM.BRAM.RAMB18*}]]
    set need(RAMB) [expr {[llength [filter -quiet $cells {PRIMITIVE_TYPE =~ BLOCKRAM.BRAM.RAMB36*}]] + ($ramb18 + 1) / 2}]
    foreach kind {SLICE DSP RAMB URAM} {
        set fill [expr {$have($kind) ? double($need($kind)) / $have($kind) : ($need($kind) ? 99.0 : 0.0)}]
        set flag [expr {$fill > $FILL_MAX($kind) ? "MISFIT" : "ok"}]
        puts [format "pblocks.tcl: fit %-17s %-6s need %7d  have %7d  %5.1f %%  %s" $kernel $kind $need($kind) $have($kind) [expr {100 * $fill}] $flag]
        if {$flag eq "MISFIT"} { lappend misfit "$kernel $kind $need($kind)/$have($kind)" }
    }
    puts "pblocks.tcl: fit $kernel: $luts LUT, $regs registers"
}
if {[llength $misfit]} {
    if {[info exists ::env(PBLOCK_FIT_WARN_ONLY)]} { puts "pblocks.tcl: WARNING, not fitting: $misfit" } else {
        error "pblocks.tcl: Pblocks too small: $misfit (set PBLOCK_FIT_WARN_ONLY to place anyway)"
    }
}
