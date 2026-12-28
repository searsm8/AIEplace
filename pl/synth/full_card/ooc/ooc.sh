#!/usr/bin/env bash
# ooc.sh <variants file> <pl dir>: on the build server, one ooc.tcl run per line of the file, 4 at a time, in the
# current directory. A line is: TAG KERNEL HLS_PERIOD [DEFINES...]. Reports land in reports/<TAG>_{csynth,hier}.rpt and
# one summary line per TAG in reports/summary.tsv; a run that already has its hier report is skipped. Meow.
set -uo pipefail
VARIANTS=$(realpath "$1"); export PL=$(realpath "$2")
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
export XILINXD_LICENSE_FILE=${XILINXD_LICENSE_FILE:-2100@hacc-lic-01.inf.ethz.ch}
set +u; source /tools/Xilinx/Vitis/2022.2/settings64.sh; set -u
mkdir -p reports

cat > hier.tcl <<'TCL'
lassign $argv run_dir out
open_checkpoint [lindex [glob $run_dir/*.dcp] 0]
report_utilization -hierarchical -hierarchical_depth 7 -file $out
TCL

run_one() {
    local TAG KERNEL HLS_PERIOD DEFINES
    read -r TAG KERNEL HLS_PERIOD DEFINES <<< "$1"
    [[ -s reports/${TAG}_hier.rpt ]] && return
    export TAG KERNEL HLS_PERIOD DEFINES
    vitis_hls -f "$HERE/ooc.tcl" > "reports/$TAG.log" 2>&1
    cp "$TAG/sol1/syn/report/${KERNEL}_csynth.rpt" "reports/${TAG}_csynth.rpt" 2>/dev/null
    local run
    run=$(ls -d "$TAG"/sol1/impl/verilog/project.runs/bd_0_hls_inst_0_synth_1 2>/dev/null)
    [[ -n $run ]] || { echo -e "$TAG\tFAILED (reports/$TAG.log)" >> reports/summary.tsv; return; }
    vivado -mode batch -nojournal -nolog -source hier.tcl -tclargs "$run" "reports/${TAG}_hier.rpt" >> "reports/$TAG.log" 2>&1
    # Row 1 of the hierarchy table: Total LUTs, Logic LUTs, LUTRAMs, SRLs, FFs, RAMB36, RAMB18, URAM, DSP. Meow.
    awk -F'|' -v tag="$TAG" '/bd_0_hls_inst_0|\(top\)/ && NF > 10 { gsub(/ /, ""); print tag "\t" $0; exit }' \
        "reports/${TAG}_hier.rpt" >> reports/summary.tsv
}
export -f run_one
export HERE
grep -vE '^\s*(#|$)' "$VARIANTS" | xargs -d '\n' -P "${PARALLEL:-4}" -I{} bash -c 'run_one "$1"' _ {}
echo "ooc.sh done $(date)" >> reports/summary.tsv
