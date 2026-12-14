# probe.tcl -- C-synthesis of probe.cpp; the instance count of `region` is the answer (csynth.rpt). Meow.
open_project -reset prj
set_top probe_top
add_files probe.cpp
open_solution -reset sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period 4
csynth_design
exit
