#!/bin/bash
# build.sh <run_dir> [kernel_freq_hz] [hls_freq_hz]: on the build server, from a source tree extracted in <run_dir>
# by send.sh: (1) C-synthesis + Vivado out-of-context synthesis of efield_aie_CU_top at 250 MHz (impl_check.tcl), then
# (2) one routed hw link of efield_aie_CU_top ALONE, its 16 AIE streams looped back (loopback.ini; *.cfg is gitignored), then the kernel-clock
# analysis of the routed dcp (ef.txt, ef.util/.hier/.congestion; worst.txt the runme congestion). Adapted from
# synth/density_CU/route/build.sh. Writes ooc.done, build.done (make's exit code) and analysis.done. Meow.
dir=$1
freq=${2:-250000000}
hls_freq=${3:-300000000}
cd $dir || exit 1
export HOME=$dir
export PLATFORM_REPO_PATHS=/opt/xilinx/platforms
export XILINXD_LICENSE_FILE=${XILINXD_LICENSE_FILE:-2100@hacc-lic-01.inf.ethz.ch}
source /tools/Xilinx/Vitis/2022.2/settings64.sh
[ -f /opt/xilinx/xrt/setup.sh ] && source /opt/xilinx/xrt/setup.sh
syn=$dir/pl/synth/efield_aie_CU

[ "${SKIP_OOC:-0}" = 1 ] || (cd $syn && vitis_hls -f impl_check.tcl > $dir/ooc.log 2>&1; echo $? > $dir/ooc.done)
cp $syn/impl_prj/sol1/syn/report/efield_aie_CU_top_csynth.rpt $dir/ 2>/dev/null
cp $syn/impl_prj/sol1/impl/report/verilog/export_syn.rpt $dir/ 2>/dev/null
[ "${OOC_ONLY:-0}" = 1 ] && exit 0

link_opts="--config $syn/loopback.ini --vivado.prop run.impl_1.STEPS.OPT_DESIGN.TCL.PRE=$syn/no_bufg.tcl"
link_opts="$link_opts --advanced.param compiler.skipTimingCheckAndFrequencyScaling=1"
hw=build/hw_efield_aie
# pl/Makefile's link takes one .xo, and this one needs field_loopback too: make builds efield's .xo, the rest is by
# hand with the Makefile's flags. No package step: the routed dcp is the result. Meow.
platform=xilinx_vck5000_gen4x8_qdma_2_202220_1
vpp="v++ -t hw --platform $platform --temp_dir pl/$hw/_x --log_dir pl/$hw/logs --report_dir pl/$hw/reports --save-temps"
{ make -C pl $hw/efield_aie_CU_top.xo TARGET=hw SAVE_TEMPS=1 KERNEL=efield_aie_CU_top \
       KERNEL_SRC=synth/efield_aie_CU/efield_aie_CU_top.cpp HW_DIR=$hw HLS_FREQ_HZ=$hls_freq \
  && $vpp -c -k field_loopback -Ipl/src --hls.clock $hls_freq:field_loopback $syn/field_loopback.cpp -o pl/$hw/field_loopback.xo \
  && $vpp -l $link_opts --clock.freqHz $freq:efield_aie_CU_top_1 --clock.freqHz $freq:field_loopback_1 \
          pl/$hw/efield_aie_CU_top.xo pl/$hw/field_loopback.xo -o pl/$hw/efield_aie_CU_top.xsa ; } > build.log 2>&1
echo $? > build.done
impl=$dir/pl/$hw/_x/link/vivado/vpl/prj/prj.runs/impl_1
dcp=$(ls $impl/*_postroute_physopt.dcp $impl/*_routed.dcp 2>/dev/null | head -1)
[ -f "$dcp" ] || { echo nodcp > analysis.done; exit 1; }
# ef.txt (WNS, failing, near), ef.util/.hier/.timing/.congestion. bin_density's analyze.tcl filters on a *clkout1*
# clock this two-kernel link does not have. Meow.
vivado -mode batch -nojournal -log analysis.vlog -source $syn/route/analyze_efield.tcl -tclargs $dcp $dir/ef > /dev/null 2>&1
{
  echo "== congestion (runme.log)"
  grep -E "Route 35-448|Route 35-581|preventing the router|highly congested" $impl/runme.log | sort | uniq -c | head -20
  grep -A12 "Global Congestion" $impl/runme.log | head -40
} >> worst.txt
cp $impl/runme.log $dir/impl_runme.log
cp $dir/pl/$hw/_x/efield_aie_CU_top/efield_aie_CU_top/efield_aie_CU_top/solution/syn/report/efield_aie_CU_top_csynth.rpt $dir/route_csynth.rpt 2>/dev/null
echo done > analysis.done
