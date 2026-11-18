#!/bin/bash
# build.sh <run_dir> [kernel_freq_hz] [hls_freq_hz]: one routed hw link of the full top (pl/src/top.cpp, R24n36
# gradient CU unless FLOAT=1), from a source tree already extracted in <run_dir> (by send.sh), then the kernel-clock
# analysis of the routed (or post-route phys_opt) dcp with bin_density_CU's analyze.tcl:
#   worst.txt (+ .util, .hier, .congestion), near.csv (every kernel endpoint under 0.1 ns)
# PBLOCKS=1 holds the density banks' URAMs to clock regions (synth/top/pblocks.tcl); PBLOCKS=cu adds one Pblock per CU
# (synth/top/pblocks_cu.tcl); POST_PHYS_OPT=1 adds post-route
# phys_opt; PLACE_DIRECTIVE=<name> sets place_design's directive (e.g. AltSpreadLogic_high). Writes build.done (make's exit code) and analysis.done. Adapted from synth/bin_density_CU/route/build.sh. Meow.
dir=$1
freq=${2:-250000000}
hls_freq=${3:-400000000}
cd $dir || exit 1
export HOME=$dir
export PLATFORM_REPO_PATHS=/opt/xilinx/platforms
export XILINXD_LICENSE_FILE=${XILINXD_LICENSE_FILE:-2100@hacc-lic-01.inf.ethz.ch}
source /tools/Xilinx/Vitis/2022.2/settings64.sh
[ -f /opt/xilinx/xrt/setup.sh ] && source /opt/xilinx/xrt/setup.sh
syn=$dir/pl/synth/top
link_opts="--vivado.prop run.impl_1.STEPS.OPT_DESIGN.TCL.PRE=$syn/no_bufg.tcl"
link_opts="$link_opts --advanced.param compiler.skipTimingCheckAndFrequencyScaling=1"
[ "${PBLOCKS:-0}" = 1 ] && link_opts="$link_opts --vivado.prop run.impl_1.STEPS.PLACE_DESIGN.TCL.PRE=$syn/pblocks.tcl"
[ "${PBLOCKS:-0}" = cu ] && link_opts="$link_opts --vivado.prop run.impl_1.STEPS.PLACE_DESIGN.TCL.PRE=$syn/pblocks_cu.tcl"
[ "${POST_PHYS_OPT:-0}" = 1 ] && link_opts="$link_opts --vivado.prop run.impl_1.STEPS.POST_ROUTE_PHYS_OPT_DESIGN.IS_ENABLED=true --vivado.prop run.impl_1.STEPS.POST_ROUTE_PHYS_OPT_DESIGN.ARGS.DIRECTIVE=AggressiveExplore"
[ -n "${PLACE_DIRECTIVE:-}" ] && link_opts="$link_opts --vivado.prop run.impl_1.STEPS.PLACE_DESIGN.ARGS.DIRECTIVE=$PLACE_DIRECTIVE"
hw=build/hw_full_top
fixed=$([ "${FLOAT:-0}" = 1 ] || echo 1)
make -C pl xclbin TARGET=hw SAVE_TEMPS=1 KERNEL=top WA_FIXED=$fixed HW_DIR=$hw      KERNEL_FREQ_HZ=$freq HLS_FREQ_HZ=$hls_freq "LINK_OPTS_hw=$link_opts" > build.log 2>&1
echo $? > build.done
impl=$dir/pl/$hw/_x/link/vivado/vpl/prj/prj.runs/impl_1
dcp=$(ls $impl/*_postroute_physopt.dcp $impl/*_routed.dcp 2>/dev/null | head -1)
[ -f "$dcp" ] || { echo nodcp > analysis.done; exit 1; }
vivado -mode batch -nojournal -log analysis.vlog -source $dir/pl/synth/bin_density_CU/route/analyze.tcl        -tclargs $dcp $dir/near.csv 0.1 $dir/worst.txt top_1 > /dev/null 2>&1
{
  echo "== congestion (runme.log)"
  grep -E "Route 35-448|Route 35-581|Route 35-447|preventing the router|highly congested" $impl/runme.log | sort | uniq -c | head -20
  grep -A12 "Global Congestion" $impl/runme.log | head -40
} >> worst.txt
cp $impl/runme.log $dir/impl_runme.log
cp $dir/pl/$hw/_x/top/top/top/solution/syn/report/top_csynth.rpt $dir/ 2>/dev/null
echo done > analysis.done
