#!/bin/bash
# build.sh <run_dir> [kernel_freq_hz] [hls_freq_hz]: one routed hw link of density_CU_top alone, from a source
# tree already extracted in <run_dir> (by send.sh), then the kernel-clock analysis of the routed dcp:
#   worst.txt        WNS / WHS / failing / near (<0.1 ns) endpoints, congestion lines (Route 35-448 / 35-581)
#   worst.txt.util   kernel utilization; worst.txt.hier by hierarchy
#   near.csv         every kernel-clock endpoint under 0.1 ns (group_near.py folds it by start/end)
# Adapted from the gradient CU's hcu_build.sh. HOME points at scratch (home quota). Writes build.done (make's exit
# code) and analysis.done. send.sh launches it under krenew, detached. Meow.
dir=$1
freq=${2:-250000000}
hls_freq=${3:-300000000}
cd $dir || exit 1
export HOME=$dir
export PLATFORM_REPO_PATHS=/opt/xilinx/platforms
# /etc/profile.d/vivado.sh's value: a non-login ssh shell does not read it, and bd_units' link died on
# "no license for Synthesis" (2026-11-13). Meow.
export XILINXD_LICENSE_FILE=${XILINXD_LICENSE_FILE:-2100@hacc-lic-01.inf.ethz.ch}
source /tools/Xilinx/Vitis/2022.2/settings64.sh
[ -f /opt/xilinx/xrt/setup.sh ] && source /opt/xilinx/xrt/setup.sh
syn=$dir/pl/synth/density_CU
# skipTimingCheck: report the routed WNS as it is, rather than let v++ rescale the kernel clock. Meow.
link_opts="--vivado.prop run.impl_1.STEPS.OPT_DESIGN.TCL.PRE=$syn/no_bufg.tcl"
link_opts="$link_opts --advanced.param compiler.skipTimingCheckAndFrequencyScaling=1"
# PBLOCKS=1: bank columns held to clock regions before placement (pblocks.tcl). Meow.
[ "${PBLOCKS:-0}" = 1 ] && link_opts="$link_opts --vivado.prop run.impl_1.STEPS.PLACE_DESIGN.TCL.PRE=$syn/pblocks.tcl"
# PLACE_PRE=<path under pl/synth/density_CU>: another pre-place hook instead, e.g. squeeze/pblocks_squeeze.tcl (its
# SQUEEZE_BOX / SQUEEZE_BANKS come through the environment). Meow.
[ -n "${PLACE_PRE:-}" ] && link_opts="$link_opts --vivado.prop run.impl_1.STEPS.PLACE_DESIGN.TCL.PRE=$syn/$PLACE_PRE"
# POST_PHYS_OPT=1: phys_opt_design after route_design too (the flow runs it only before). bd_gather_pb3's last 71
# failing endpoints (-0.011 ns) all fan out from one SRL-delayed register, 86 % route delay: its kind of path. Meow.
[ "${POST_PHYS_OPT:-0}" = 1 ] && link_opts="$link_opts --vivado.prop run.impl_1.STEPS.POST_ROUTE_PHYS_OPT_DESIGN.IS_ENABLED=true --vivado.prop run.impl_1.STEPS.POST_ROUTE_PHYS_OPT_DESIGN.ARGS.DIRECTIVE=AggressiveExplore"
hw=build/hw_bin_density
make -C pl xclbin TARGET=hw SAVE_TEMPS=1 KERNEL=density_CU_top \
     KERNEL_SRC=synth/density_CU/density_CU_top.cpp HW_DIR=$hw \
     KERNEL_FREQ_HZ=$freq HLS_FREQ_HZ=$hls_freq "LINK_OPTS_hw=$link_opts" > build.log 2>&1
echo $? > build.done
impl=$dir/pl/$hw/_x/link/vivado/vpl/prj/prj.runs/impl_1
dcp=$(ls $impl/*_postroute_physopt.dcp $impl/*_routed.dcp 2>/dev/null | head -1)   # after post-route phys_opt, if it ran. Meow.
[ -f "$dcp" ] || { echo nodcp > analysis.done; exit 1; }
vivado -mode batch -nojournal -log analysis.vlog -source $syn/route/analyze.tcl \
       -tclargs $dcp $dir/near.csv 0.1 $dir/worst.txt density_CU_top_1 > /dev/null 2>&1
{
  echo "== congestion (runme.log)"
  grep -E "Route 35-448|Route 35-581|preventing the router|highly congested" $impl/runme.log | sort | uniq -c | head -20
  grep -A12 "Global Congestion" $impl/runme.log | head -40
} >> worst.txt
cp $impl/runme.log $dir/impl_runme.log
cp $dir/pl/$hw/_x/density_CU_top/density_CU_top/density_CU_top/solution/syn/report/density_CU_top_csynth.rpt $dir/ 2>/dev/null
echo done > analysis.done
