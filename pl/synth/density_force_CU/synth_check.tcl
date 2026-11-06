# C-synthesis check for density_force_CU (tier 2, #48 step 4): 2 gather lanes over the 64 URAM banks.
# Expected II=1 in load_field_beats and walk_steps; slow_tiles at its add latency. Read them in the report. Meow.
# Run from pl/synth/density_force_CU/:  vitis_hls -f synth_check.tcl   (source Vitis settings64.sh first)
open_project synth_check_prj
set_top density_force_CU_top
add_files density_force_CU_top.cpp -cflags "-I../../src -std=c++14"
open_solution sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 3.33 -name default
csynth_design
exit
