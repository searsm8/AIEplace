#!/usr/bin/env bash
# run_route.sh -- C-synth + OOC synthesis at 4.0 ns, then route.tcl, for each variant in parallel. Meow.
cd "$(dirname "${BASH_SOURCE[0]}")"
source /tools/Xilinx/Vitis/2022.2/settings64.sh > /dev/null 2>&1
mkdir -p routed
for variant in ${VARIANTS:-r24 flt}; do
    (
        VARIANT=$variant PERIOD=4.0 EXPORT=syn vitis_hls -f synth.tcl > prj/${variant}_4p0.out 2>&1
        run=$(ls -d prj/${variant}_4p0/sol1/impl/verilog/project.runs/bd_0_hls_inst_0_synth_1 2>/dev/null)
        [[ -n $run ]] && vivado -mode batch -nojournal -log routed/$variant.vivado.log -source route.tcl -tclargs "$run" routed/$variant 4.0 > /dev/null 2>&1
        echo "$variant finished $(date)"
    ) &
done
wait
touch routed.done
