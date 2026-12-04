# no_bufg.tcl -- pre-opt_design hook for the combined link: both kernels' no_bufg.tcl in one, since the link takes one
# OPT_DESIGN.TCL.PRE. The dynamic-region Pblock has no BUFG range, so a high-fanout enable promoted to a BUFG fails
# placement (HDPR-18). Meow.
set kernel_nets [get_nets -hierarchical -quiet -filter {(NAME =~ top_i/ulp/efield_aie_CU_top_1/* || NAME =~ top_i/ulp/hpwl_gradient_aie_CU_top_1/*) && TYPE == SIGNAL && FLAT_PIN_COUNT > 1000}]
if {[llength $kernel_nets]} { set_property CLOCK_BUFFER_TYPE NONE $kernel_nets }
puts "no_bufg.tcl: CLOCK_BUFFER_TYPE NONE on [llength $kernel_nets] kernel nets"

# efield_aie_CU's send address (load_and_send's word) reaches all 128 rows_BRAM banks, because b & 7 picks the bank at
# run time. Beside the WA mover those banks spread and the net missed by 1.381 ns with 0 logic levels (aie_card_1,
# 2026-12-04). FORCE_MAX_FANOUT makes place_design's physopt replicate the register, a copy per lane's 16 banks.
# Synthesis merges equal registers, so the replication cannot be written in the HLS source. Meow.
set send_addr_nets [get_nets -quiet -of_objects [get_pins -quiet -filter {DIRECTION == OUT} -of_objects \
    [get_cells -hierarchical -quiet -filter {NAME =~ top_i/ulp/efield_aie_CU_top_1/*load_and_send*band_steps*/word_reg_*_reg* && IS_SEQUENTIAL}]]]
set send_addr_nets [filter -quiet $send_addr_nets {FLAT_PIN_COUNT > 32}]
if {[llength $send_addr_nets]} { set_property FORCE_MAX_FANOUT 16 $send_addr_nets }
puts "no_bufg.tcl: FORCE_MAX_FANOUT 16 on [llength $send_addr_nets] efield send-address nets"

# Replication alone moved the miss to the next wide nets (reset, FSM -> BRAM enables; -1.490 ns, aie_card_1 run 2): the
# placer had spread the field kernel's 160 BRAMs over clock regions X0..X5 of Y3..Y4. This pblock holds it to X0Y3:X3Y4,
# next to its shim columns. Its ranges are those clock regions clipped to pblock_dynamic_region's (a clock-region range
# takes static sites, HDPR-23); 0 DRC violations and 95 of 178 BRAM tiles on aie_card_1's routed checkpoint. With both
# fixes (run 3) field is -0.835 ns: load_and_send's FSM and counters still reach all 128 banks over ~4.2 ns of wire. Meow.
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
