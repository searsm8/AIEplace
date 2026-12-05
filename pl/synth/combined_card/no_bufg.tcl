# no_bufg.tcl -- pre-opt_design hook for the combined link: both kernels' no_bufg.tcl in one, since the link takes one
# OPT_DESIGN.TCL.PRE. The dynamic-region Pblock has no BUFG range, so a high-fanout enable promoted to a BUFG fails
# placement (HDPR-18). Meow.
set kernel_nets [get_nets -hierarchical -quiet -filter {(NAME =~ top_i/ulp/efield_aie_CU_top_1/* || NAME =~ top_i/ulp/hpwl_gradient_aie_CU_top_1/*) && TYPE == SIGNAL && FLAT_PIN_COUNT > 1000}]
if {[llength $kernel_nets]} { set_property CLOCK_BUFFER_TYPE NONE $kernel_nets }
puts "no_bufg.tcl: CLOCK_BUFFER_TYPE NONE on [llength $kernel_nets] kernel nets"

# Beside the WA mover the placer spread the field kernel's 160 BRAMs over clock regions X0..X5 of Y3..Y4 and its
# BRAM address and enable nets missed on wire alone (-1.381 ns, aie_card_1, 2026-12-04). This pblock holds it to
# X0Y3:X3Y4, next to its shim columns: -0.835 ns, and with load_and_send split per lane (efield_aie_CU.hpp) -0.878 ns
# on 159 endpoints, down from 2,310. Its ranges are those clock regions clipped to pblock_dynamic_region's (a
# clock-region range takes static sites, HDPR-23); 95 of its 178 BRAM tiles. Meow.
set efield_cell [get_cells -quiet top_i/ulp/efield_aie_CU_top_1]
if {[llength $efield_cell]} {
    set efield_pblock [create_pblock pblock_efield]
    set_property PARENT pblock_dynamic_region $efield_pblock
    resize_pblock $efield_pblock -add {SLICE_X40Y188:SLICE_X147Y327 SLICE_X20Y188:SLICE_X39Y327 SLICE_X0Y264:SLICE_X19Y327
        RAMB36_X0Y48:RAMB36_X0Y82 RAMB36_X1Y48:RAMB36_X1Y83 RAMB36_X2Y48:RAMB36_X2Y82 RAMB36_X3Y48:RAMB36_X4Y83
        RAMB18_X0Y96:RAMB18_X0Y165 RAMB18_X1Y96:RAMB18_X1Y167 RAMB18_X2Y96:RAMB18_X2Y165 RAMB18_X3Y96:RAMB18_X4Y167
        URAM288_X0Y48:URAM288_X0Y82 URAM288_X1Y48:URAM288_X1Y83 URAM288_X2Y48:URAM288_X2Y82 DSP_X0Y94:DSP_X3Y163}
    add_cells_to_pblock $efield_pblock $efield_cell
}
puts "no_bufg.tcl: pblock_efield on [llength $efield_cell] efield kernel"
