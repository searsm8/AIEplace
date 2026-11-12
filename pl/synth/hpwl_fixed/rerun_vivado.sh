source /tools/Xilinx/Vitis/2022.2/settings64.sh > /dev/null 2>&1
cd "$(dirname "$0")"
for v in fx24 r24 r22; do
    vivado -mode batch -nojournal -log ooc/$v.vivado.log -source post_syn.tcl -tclargs prj/${v}_3p33/sol1/impl/verilog/project.runs/bd_0_hls_inst_0_synth_1 ooc/$v > /dev/null 2>&1 &
done
for v in r24 flt; do
    vivado -mode batch -nojournal -log routed/$v.vivado.log -source route.tcl -tclargs prj/${v}_4p0/sol1/impl/verilog/project.runs/bd_0_hls_inst_0_synth_1 routed/$v 4.0 > /dev/null 2>&1 &
done
wait; touch rerun.done
