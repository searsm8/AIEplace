#!/bin/bash
# build_route.sh <run_dir> [tiles_per_plio] [kernel_freq_hz] -- standalone routed link of hpwl_gradient_aie_CU_top with
# the wa_group graph, on build02, from a source tree already extracted in <run_dir> (pl/, aie/): aiecompiler -> libadf.a;
# v++ -c (HLS at 400 MHz, as pl/Makefile); v++ -l at the kernel clock with the float/R24 CU's link options (no_bufg,
# NoC QoS, no frequency scaling); then analyze.tcl on the routed dcp:
#   worst.txt      WNS / WHS / failing / near (<0.1 ns) on the kernel clock, congestion lines, kernel utilization
#   near.csv       every endpoint with slack < 0.1 ns
# LINK_EXTRA (environment) adds v++ -l options, e.g. post-route phys_opt (route 11). Meow.
# Steps leave <step>.done (exit code). Launch detached:
#   ssh build02 '{ setsid nohup bash <run_dir>/pl/synth/hpwl_gradient_aie_CU/build_route.sh <run_dir> > <run_dir>/route.out 2>&1 < /dev/null & }'
# Meow.
dir=$1
tiles=${2:-28}
freq=${3:-250000000}
cd $dir || exit 1
export HOME=$dir
export XILINXD_LICENSE_FILE=${XILINXD_LICENSE_FILE:-2100@hacc-lic-01.inf.ethz.ch}
source /tools/Xilinx/Vitis/2022.2/settings64.sh
here=$dir/pl/synth/hpwl_gradient_aie_CU
PLATFORM=/opt/xilinx/platforms/xilinx_vck5000_gen4x8_qdma_2_202220_1/xilinx_vck5000_gen4x8_qdma_2_202220_1.xpfm
VPP="v++ -t hw --platform $PLATFORM --temp_dir $dir/_x --log_dir $dir/logs --report_dir $dir/reports"
mhz=$((freq / 1000000))

if [ ! -f aie.done ]; then
    (cd aie/wa_group && aiecompiler --target=hw --platform=$PLATFORM --include=$dir/aie/wa_group --include=src --include=$dir/pl/src \
        --include=$XILINX_VITIS/aietools/include --stacksize=4096 --pl-freq=$mhz --Xpreproc=-DWA_TILES_PER_PLIO=$tiles \
        --workdir=./Work src/graph_hw.cpp --output-archive $dir/libadf.a) > aie.log 2>&1   # Work under aie/wa_group: the per-tile
                                                                                     # sources include src/ relative to it
    echo $? > aie.done
fi
if [ ! -f xo.done ]; then
    $VPP -c -k hpwl_gradient_aie_CU_top -I$dir/pl/src -DPL_AIE_TILES_PER_PLIO=$tiles --hls.clock 400000000:hpwl_gradient_aie_CU_top \
        $here/hpwl_gradient_aie_CU_top.cpp -o $dir/hpwl_gradient_aie_CU_top.xo > xo.log 2>&1
    echo $? > xo.done
fi
if [ ! -f link.done ]; then
    $VPP -l --save-temps --vivado.impl.jobs 8 --vivado.synth.jobs 8 --config $here/link.ini \
        --clock.freqHz $freq:hpwl_gradient_aie_CU_top_1 \
        --vivado.prop run.impl_1.STEPS.OPT_DESIGN.TCL.PRE=$here/no_bufg.tcl \
        --advanced.param compiler.userPostSysLinkOverlayTcl=$here/noc_qos.tcl \
        --advanced.param compiler.skipTimingCheckAndFrequencyScaling=1 $LINK_EXTRA \
        $dir/hpwl_gradient_aie_CU_top.xo $dir/libadf.a -o $dir/wa_aie.xsa > link.log 2>&1
    echo $? > link.done
fi
impl=$dir/_x/link/vivado/vpl/prj/prj.runs/impl_1
dcp=$(ls $impl/*_postroute_physopt.dcp $impl/*_routed.dcp 2>/dev/null | head -1)   # the last one written, if phys_opt ran. Meow.
[ -n "$dcp" ] || { echo nodcp > analysis.done; exit 1; }
vivado -mode batch -nojournal -log analysis.vlog -source $here/analyze.tcl -tclargs $dcp $dir/near.csv 0.1 $dir/worst.txt > /dev/null 2>&1
{
  echo "== congestion (runme.log)"; grep -E "Route 35-448|Route 35-581|preventing the router|highly congested" $impl/runme.log | sort | uniq -c | head -20
  echo "== kernel utilization"; f=$(find $dir/_x -name "kernel_util_routed.rpt" | head -1); [ -n "$f" ] && sed -n 1,60p $f
} >> worst.txt
echo done > analysis.done
