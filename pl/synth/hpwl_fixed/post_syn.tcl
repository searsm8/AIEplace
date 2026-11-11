# post_syn.tcl -- reports from export_design -flow syn's checkpoint (Vivado OOC synthesis).
#   vivado -mode batch -source post_syn.tcl -tclargs <synth_1 dir> <out dir>
# Writes util.rpt, util_hier.rpt, timing.rpt, and dsp_cells.tsv: one line per DSP slice with the HLS
# operator instance it belongs to and how it is configured (pre-adder use, multiplier input selects,
# whether it takes a cascade from another DSP, i.e. is the second half of a split multiply). Meow.
set run_dir [lindex $argv 0]
set out_dir [lindex $argv 1]
file mkdir $out_dir
open_checkpoint [lindex [glob $run_dir/*.dcp] 0]
# The HLS IP's OOC checkpoint keeps no clock: constrain ap_clk at the C-synthesis period. Meow.
if {[llength [get_clocks -quiet]] == 0} { create_clock -period 3.33 -name ap_clk [get_ports ap_clk] }
report_utilization -file $out_dir/util.rpt
report_utilization -hierarchical -hierarchical_depth 6 -file $out_dir/util_hier.rpt
report_timing_summary -max_paths 20 -file $out_dir/timing.rpt
report_timing -max_paths 50 -nworst 1 -file $out_dir/timing_paths.rpt

set fh [open $out_dir/dsp_cells.tsv w]
puts $fh "cell\tref\tAMULTSEL\tBMULTSEL\tPREADDINSEL\tUSE_MULT\tcascade_in\tcascade_out\tC_used"
foreach cell [get_cells -hierarchical -filter {PRIMITIVE_GROUP == ARITHMETIC}] {
    set ref [get_property REF_NAME $cell]
    set props {}
    foreach p {AMULTSEL BMULTSEL PREADDINSEL USE_MULT} {
        set v [get_property -quiet $p $cell]
        lappend props [expr {$v eq "" ? "-" : $v}]
    }
    set cin  [llength [get_nets -quiet -of [get_pins -quiet $cell/PCIN[0]] -filter {TYPE != GROUND && TYPE != POWER}]]
    set cout [llength [get_nets -quiet -of [get_pins -quiet $cell/PCOUT[0]]]]
    set cnet [get_nets -quiet -of [get_pins -quiet $cell/C[0]]]
    set c_used [expr {[llength $cnet] && [get_property -quiet TYPE $cnet] ne "GROUND" && [get_property -quiet TYPE $cnet] ne "POWER"}]
    puts $fh "$cell\t$ref\t[join $props \t]\t$cin\t$cout\t$c_used"
}
close $fh
