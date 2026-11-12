# synth.tcl -- C-synthesis (and optionally Vivado out-of-context synthesis) of one beat-loop variant.
#   VARIANT=<variant> PERIOD=<ns> [EXPORT=syn] vitis_hls -f synth.tcl
# (environment, not -tclargs: vitis_hls 2022.2 hands the script its own command line as argv.)
# variant: flt | fx24 | fx26t | fx26 | fx26s | fx32 (WaCfg in wa_fixed_hw.hpp) | r24 | r22 (GammaCfg, wa_gamma_hw.hpp). EXPORT=syn adds
# export_design -flow syn: Vivado synthesis OOC, which needs the VC1902 synthesis license (build server).
# Slot capacity 128 K (4 K rows per bank, one URAM each) for both float and fixed: the arrays' depth
# is not what this compares, and the full 1 M only multiplies URAM count and run time. Meow.
set variant $::env(VARIANT)
set period  $::env(PERIOD)
set export  [expr {[info exists ::env(EXPORT)] && $::env(EXPORT) eq "syn"}]
set tag     [string map {. p} $period]
set cflags  "-I[file normalize ../../src] -std=c++14 -DPL_SLOT_CAPACITY=131072"
set here    [pwd]
file mkdir prj
cd prj
switch -- $variant {
    flt   { set top wa_float_top; set src float_top.cpp }
    fx24  { set top wa_fixed_top; set src fixed_top.cpp; append cflags " -DWA_V=24" }
    fx26t { set top wa_fixed_top; set src fixed_top.cpp; append cflags " -DWA_V=26 -DWA_AMUL=23" }
    fx26  { set top wa_fixed_top; set src fixed_top.cpp; append cflags " -DWA_V=26" }
    fx26s { set top wa_fixed_top; set src fixed_top.cpp; append cflags " -DWA_V=26 -DWA_SPLIT=1" }
    fx32  { set top wa_fixed_top; set src fixed_top.cpp; append cflags " -DWA_V=32" }
    r24   { set top wa_gamma_top; set src gamma_top.cpp; append cflags " -DWA_W=24" }
    r22   { set top wa_gamma_top; set src gamma_top.cpp; append cflags " -DWA_W=22" }
    default { puts "unknown variant $variant"; exit 1 }
}
open_project -reset ${variant}_${tag}
set_top $top
add_files $here/$src -cflags $cflags
open_solution -reset sol1 -flow_target vitis
set_part {xcvc1902-vsvd1760-2MP-e-S}
create_clock -period $period -name default
csynth_design
if {$export} { export_design -flow syn -rtl verilog }
exit
