#!/bin/bash
# Builds the V80 bandwidth pilot on the build server: Coyote project + bitstream, then the host program.
# Usage: build.sh <build dir> <unified|block> <ACLK MHz>. Needs COYOTE=<Coyote checkout>. Run under
# nohup setsid: a dropped ssh session kills Vivado, and a clean build takes ~4.5 h. Meow.
BUILD_DIR=$1 HBM_IMPL=$2 ACLK=$3
SRC=$(cd "$(dirname "$0")" && pwd)
# Coyote's Tcl calls tput, which dies without a terminal and hides the real error. Meow.
export TERM=xterm
source /tools/Xilinx/2025.2/Vivado/settings64.sh
mkdir -p "$BUILD_DIR" && cd "$BUILD_DIR" || exit 1
rm -f status
cmake "$SRC/hw" -DFDEV_NAME=v80 -DCYT_DIR="$COYOTE" -DHBM_IMPL="$HBM_IMPL" -DACLK_F="$ACLK" > cmake.log 2>&1 || exit 1
# Coyote's make returns 0 after a Tcl error, so the logs are grepped too. Meow.
for step in project bitgen; do
    ( time make $step ) > $step.log 2>&1; rc=$?
    grep -q "CERR" $step.log && rc=99
    echo "$step rc=$rc $(date +%s)" >> status
    [ $rc -eq 0 ] || exit 1
done
mkdir -p sw && cd sw && cmake "$SRC/sw" -DCYT_DIR="$COYOTE" > cmake.log 2>&1 && make -j16 > make.log 2>&1
echo "sw rc=$? $(date +%s)" >> ../status
