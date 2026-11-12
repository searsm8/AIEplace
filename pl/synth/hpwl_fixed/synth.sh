#!/usr/bin/env bash
# synth.sh -- C-synthesis of every variant at 3.33 and 4.0 ns, JOBS at a time (default 4).
#   synth.sh [variant ...]        default: flt fx24 fx26t fx26 fx26s fx32 r24 r22
# Output: prj/<variant>_<period>/ and prj/<variant>_<period>.out; a run already done is skipped. Meow.
set -uo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")"
source /tools/Xilinx/Vitis/2022.2/settings64.sh > /dev/null 2>&1 || true
VARIANTS=("$@")
[[ ${#VARIANTS[@]} -eq 0 ]] && VARIANTS=(flt fx24 fx26t fx26 fx26s fx32 r24 r22)
JOBS=${JOBS:-4}
mkdir -p prj
for variant in "${VARIANTS[@]}"; do
    for period in 3.33 4.0; do
        tag=${variant}_${period/./p}
        [[ -f prj/$tag/sol1/syn/report/csynth.rpt ]] && continue
        while (( $(jobs -rp | wc -l) >= JOBS )); do wait -n; done
        VARIANT=$variant PERIOD=$period vitis_hls -f synth.tcl > prj/$tag.out 2>&1 &
    done
done
wait
