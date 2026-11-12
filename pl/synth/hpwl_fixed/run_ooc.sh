#!/usr/bin/env bash
# run_ooc.sh -- on the build server: C-synthesis + Vivado OOC synthesis (export_design -flow syn) of
# every variant at 3.33 ns, all in parallel, then post_syn.tcl's reports into ooc/<variant>/.
# Run from pl/synth/hpwl_fixed inside a git-archive copy under /pub/scratch, under nohup:
#   nohup bash run_ooc.sh > ooc.log 2>&1 &      -> ooc.done when finished. Meow.
set -uo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")"
source /tools/Xilinx/Vitis/2022.2/settings64.sh > /dev/null 2>&1
mkdir -p prj ooc
for variant in ${VARIANTS:-flt fx24 fx26t fx26 fx26s fx32}; do
    (
        VARIANT=$variant PERIOD=3.33 EXPORT=syn vitis_hls -f synth.tcl > prj/${variant}_3p33.out 2>&1
        run=$(ls -d prj/${variant}_3p33/sol1/impl/verilog/project.runs/bd_0_hls_inst_0_synth_1 2>/dev/null)
        if [[ -n $run ]]; then
            vivado -mode batch -nojournal -log ooc/$variant.vivado.log -source post_syn.tcl -tclargs "$run" ooc/$variant > /dev/null 2>&1
            cp prj/${variant}_3p33/sol1/syn/report/csynth.rpt ooc/$variant/ 2>/dev/null
            cp -r prj/${variant}_3p33/sol1/impl/report ooc/$variant/hls_impl_report 2>/dev/null
        fi
        echo "$variant finished $(date)"
    ) &
done
wait
touch ooc.done
