# C-synthesis check for iteration_update_CU (tier 2): merge_beats must report Final II = 1, combine_beats and
# step_beats PL_UPDATE_BEAT_II.
# Run from pl/synth/iteration_update_CU/:  vitis_hls -f synth_check.tcl   (source Vitis settings64.sh first)
# Clock: pl/Makefile's HLS_FREQ_HZ (400 MHz, 2.5 ns), the schedule the kernel build uses. Meow.
# BEAT_II=1 vitis_hls -f synth_check.tcl  measures another PL_UPDATE_BEAT_II in its own project. Meow.
set beat_ii [expr {[info exists ::env(BEAT_II)] ? $::env(BEAT_II) : 2}]
open_project synth_check_ii${beat_ii}_prj
set_top iteration_update_CU_top
add_files iteration_update_CU_top.cpp -cflags "-I../../src -std=c++14 -DPL_UPDATE_BEAT_II=$beat_ii"
open_solution sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 2.5 -name default
csynth_design
exit
