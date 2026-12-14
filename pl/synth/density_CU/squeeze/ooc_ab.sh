#!/usr/bin/env bash
# ooc_ab.sh -- on the build server: OOC synthesis of density_CU_top for each tree under srcs/<tag>/ (src/ + density_CU_top.cpp),
# in parallel, then hierarchical reports into ooc/<tag>/ (hpwl_fixed's post_syn.tcl at 4 ns). Run from this directory
# under nohup -> ooc.done when finished. As density_force_CU/ooc_ab.sh. Meow.
set -uo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")"
source /tools/Xilinx/Vitis/2022.2/settings64.sh > /dev/null 2>&1
mkdir -p prj ooc
rm -f ooc.done
for src in srcs/*/; do
    tag=$(basename "$src")
    (
        SRC=$src TAG=$tag vitis_hls -f ooc.tcl > prj/$tag.out 2>&1
        run=$(ls -d prj/$tag/sol1/impl/verilog/project.runs/bd_0_hls_inst_0_synth_1 2>/dev/null)
        if [[ -n $run ]]; then
            sed 's/-period 3.33/-period 4/' ../../hpwl_fixed/post_syn.tcl > prj/post_syn_4ns.tcl
            vivado -mode batch -nojournal -log ooc/$tag.vivado.log -source prj/post_syn_4ns.tcl -tclargs "$run" ooc/$tag > /dev/null 2>&1
            cp prj/$tag/sol1/syn/report/density_CU_top_csynth.rpt ooc/$tag/ 2>/dev/null
        fi
        echo "$tag finished $(date)"
    ) &
done
wait
touch ooc.done
