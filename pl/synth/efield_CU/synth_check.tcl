# C-synthesis check for efield_CU (tier 2, #45), at the 250 MHz link clock. Expected II=1 in load_steps, send_beats,
# recv_beats and write_beats, 8 fdiv cores in unpack_band, and the band DATAFLOW overlapping the four (interval
# ~2,048 cycles per band, 4,096 on the scaling passes).
# Run from pl/synth/efield_CU/:  vitis_hls -f synth_check.tcl   (source Vitis settings64.sh first). Meow.
open_project synth_check_prj
set_top efield_CU_top
add_files efield_CU_top.cpp -cflags "-I../../src -std=c++14"
open_solution sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 4.0 -name default
csynth_design
exit
