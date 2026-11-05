#!/usr/bin/env bash
# Builds two_port_records_top on the build server: one .xo, then three links of it in parallel, each in its own
# directory with its own xclbin:
#   link_default/  v++ picks each port's INI (read it in reports/link/automation_summary.txt)
#   link_same/     both read ports pinned to M00_INI (same_ini.tcl overlay)
#   link_diff/     read ports pinned to M00_INI and M01_INI (diff_ini.tcl overlay)
# Run from a copy of this directory in /pub/scratch with HOME exported there. --save-temps keeps .local/dr.bd.tcl.
# "BUILD_DONE <variant> <exit>" lines land in build.done. Meow.
set -e
source /tools/Xilinx/Vitis/2022.2/settings64.sh
[ -f /opt/xilinx/xrt/setup.sh ] && source /opt/xilinx/xrt/setup.sh
PLATFORM=xilinx_vck5000_gen4x8_qdma_2_202220_1
KERNEL=two_port_records_top
HERE=$(pwd)
v++ -c -t hw --platform $PLATFORM --temp_dir _x --log_dir logs --report_dir reports \
    -k $KERNEL --hls.clock 300000000:$KERNEL $KERNEL.cpp -o $KERNEL.xo
echo "BUILD_DONE xo 0" >> build.done
link() {
    local variant=$1; shift
    mkdir -p link_$variant && cd link_$variant
    set +e
    v++ -l -t hw --platform $PLATFORM --save-temps --temp_dir _x --log_dir logs --report_dir reports \
        --clock.freqHz 250000000:${KERNEL}_1 "$@" ../$KERNEL.xo -o $KERNEL.xsa > link.log 2>&1 \
      && v++ -p -t hw --platform $PLATFORM --temp_dir _x --log_dir logs --report_dir reports \
        --package.out_dir . $KERNEL.xsa -o $KERNEL.xclbin > package.log 2>&1
    echo "BUILD_DONE $variant $?" >> $HERE/build.done
}
(link default) &
(link same --advanced.param compiler.userPostSysLinkOverlayTcl=$HERE/same_ini.tcl) &
(link diff --advanced.param compiler.userPostSysLinkOverlayTcl=$HERE/diff_ini.tcl) &
wait
echo BUILD_DONE all
