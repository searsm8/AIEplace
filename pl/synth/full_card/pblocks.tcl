# pblocks.tcl -- pre-place_design hook for the full link: every kernel in the footprint each routed alone in.
#   density_CU_top   density_CU/squeeze/try_relays.tcl (S6 whole bank columns, met 250 MHz alone, + gather relays),
#                    plus X0Y3's slices and DSPs and X4Y3..Y4
#   efield_aie       X0..X3 Y4 + X0Y3's block RAM and URAM + X2Y3's block RAM, next to its shim columns (combined_card took X0Y3:X3Y4,
#                    which overlaps density's X1..X3 Y3)
#   update_CU        X5..X6 without their URAM, and X7's slices (placer_pl/pblocks.tcl's had X4Y3..Y4's slices)
#   hpwl_gradient_aie X8..X9, plus X7's DSPs, block RAM and URAM, X5's and X3Y3's URAM
# A Pblock does not keep other cells out; each kernel instance goes in whole, its m_axi adapters included. Before
# placement every Pblock is checked to hold its kernel's URAM, DSP and block RAM, so a misfit stops the build here
# rather than hours later.
# X0Y3 is split by site type (Mark, 2026-12-16): density takes its slices and DSPs, the field mover keeps its block RAM and
# URAM. full_card_2 and _3 placed density's gather at level 6 in X0..X2 Y1..Y2 with either placer directive, and the
# field mover filled 3 % of X0Y3's slices. Meow.
# S8 (full_card_10): everything shifted right one step. full_card_9 left X8Y1 34 % and X9Y1 0 % of slices used while every
# region X0..X7 was 92-100 %, and density's level-6 window sat in its corner. Density gains X4Y3..Y4, update_CU takes X7's
# slices in their place, and the WA mover's logic goes to X8..X9, keeping X7's DSPs, block RAM and URAM (X8..X9 have
# no DSP; the WA mover needs 133, and update_CU's 281 fit X5..X6's). Meow.
set NOMEM {^(SLICE|DSP)}
set MEM   {^(RAMB|URAM)}
set box {X0Y1:X3Y2 ALL X1Y3:X1Y3 ALL X2Y3:X2Y3 NORAMB X3Y3:X3Y3 NOURAM X4Y1:X4Y4 ALL X0Y3:X0Y3 NOMEM}
source [file join [file dirname [file dirname [info script]]] density_CU squeeze try_relays.tcl]

set LOGIC {^(SLICE|DSP|RAMB)}
set SLICE {^SLICE}
set URAM  {^URAM}
set RAMB  {^RAMB}
set NOSLICE {^(DSP|RAMB|URAM)}
set kernel_pieces {
    efield_aie_CU_top_1        {X0Y4:X3Y4 ALL X0Y3:X0Y3 MEM X2Y3:X2Y3 RAMB}
    update_CU_1                {X5Y1:X6Y4 LOGIC X7Y1:X7Y4 SLICE}
    hpwl_gradient_aie_CU_top_1 {X8Y1:X9Y4 ALL X7Y1:X7Y4 NOSLICE X5Y1:X5Y4 URAM X3Y3:X3Y3 URAM}
}
set misfits {}
foreach {kernel pieces} $kernel_pieces {
    set pb [create_pblock pblock_k_$kernel]
    set ranges {}
    foreach {piece kind} $pieces {
        foreach region [regions_in $piece] { set ranges [concat $ranges [region_ranges $parent $region [set $kind]]] }
    }
    resize_pblock $pb -add $ranges
    set_property PARENT $parent $pb
    add_cells_to_pblock $pb [get_cells top_i/ulp/$kernel]
    array set have {DSP 0 RAMB36 0 URAM 0}
    foreach site [get_sites -quiet -of_objects $pb] {
        set t [get_property SITE_TYPE $site]
        if {$t eq "DSP58_CPLX"} continue
        if {[regexp {^(DSP|RAMB36|URAM)} $t -> k]} { incr have($k) }
    }
    set cells [get_cells -quiet -hierarchical -filter "IS_PRIMITIVE && NAME =~ top_i/ulp/$kernel/*"]
    set need(URAM) [llength [filter -quiet $cells {PRIMITIVE_TYPE =~ BLOCKRAM.URAM.*}]]
    set need(RAMB36) [expr {[llength [filter -quiet $cells {PRIMITIVE_TYPE =~ BLOCKRAM.BRAM.RAMB36*}]] +
                            ([llength [filter -quiet $cells {PRIMITIVE_TYPE =~ BLOCKRAM.BRAM.RAMB18*}]] + 1) / 2}]
    set need(DSP) [llength [get_cells -quiet -hierarchical -filter "REF_NAME =~ DSP* && PRIMITIVE_LEVEL == MACRO && NAME =~ top_i/ulp/$kernel/*"]]
    puts "pblocks.tcl: $pb ([llength $ranges] ranges): DSP $need(DSP)/$have(DSP) RAMB36 $need(RAMB36)/$have(RAMB36) URAM $need(URAM)/$have(URAM)"
    foreach k {DSP RAMB36 URAM} { if {$need($k) > $have($k)} { lappend misfits "$kernel $k $need($k) > $have($k)" } }
}
if {[llength $misfits]} { error "pblocks.tcl: kernels that do not fit their Pblock: [join $misfits {; }]" }
