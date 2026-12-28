#!/bin/bash
# run_footprints.sh: footprint.tcl on the three checkpoints the squeeze footprint is read from (placer_pl try 10
# placed, the run-8 combined AIE link, density_CU_top routed alone on 12-04), in parallel, on build02 under krenew.
# Writes /pub/scratch/msears/squeeze/fp_<name>.txt and fp_<name>.done. Meow.
cd /pub/scratch/msears/squeeze || exit 1
export XILINXD_LICENSE_FILE=${XILINXD_LICENSE_FILE:-2100@hacc-lic-01.inf.ethz.ch}
source /tools/Xilinx/Vitis/2022.2/settings64.sh
impl=_x/link/vivado/vpl/prj/prj.runs/impl_1
declare -A dcps=(
  [try10]=/pub/scratch/msears/placer_pl_try10/$impl/top_wrapper_placed.dcp
  [run8]=/pub/scratch/msears/aie_card_1/build/combined_card/scratch/$impl/top_wrapper_postroute_physopt.dcp
  [alone]=/pub/scratch/msears/gather_int_after_20261204/pl/build/hw_bin_density/$impl/top_wrapper_postroute_physopt.dcp
)
for name in "${!dcps[@]}"; do
  ( vivado -mode batch -nojournal -log fp_$name.vlog -source footprint.tcl -tclargs ${dcps[$name]} fp_$name.txt \
      > /dev/null 2>&1; echo $? > fp_$name.done ) &
done
wait
