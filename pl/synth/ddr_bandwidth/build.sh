#!/usr/bin/env bash
# Builds ddr_bandwidth_top.xclbin in the current directory, on the build server. Meow.
set -e
source /tools/Xilinx/Vitis/2022.2/settings64.sh
[ -f /opt/xilinx/xrt/setup.sh ] && source /opt/xilinx/xrt/setup.sh
PLATFORM=xilinx_vck5000_gen4x8_qdma_2_202220_1
KERNEL=ddr_bandwidth_top
VPP="v++ -t hw --platform $PLATFORM --temp_dir _x --log_dir logs --report_dir reports"
$VPP -c -k $KERNEL --hls.clock 300000000:$KERNEL $KERNEL.cpp -o $KERNEL.xo
$VPP -l --clock.freqHz 250000000:${KERNEL}_1 $KERNEL.xo -o $KERNEL.xsa
$VPP -p --package.out_dir . $KERNEL.xsa -o $KERNEL.xclbin
echo BUILD_DONE
