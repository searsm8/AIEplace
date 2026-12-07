#!/usr/bin/env bash
# fetch.sh <kit dir> <hw dir in kit> <local dest> <xclbin in kit> <summary>... -- run in WSL. Copies from FILES_HOST
# (default build; same NFS home as vck) the summaries (relative to <hw>, or absolute), the newest runs/<timestamp>/,
# and every file those summaries name, into <dest>/mirror/<their absolute path>. The summaries hold absolute server
# paths, so the local copies are rewritten to point into the mirror; that is what lets vitis_analyzer open them here
# instead of over X forwarding. Prints the local summary paths, one per line, for the Makefile to hand to
# vitis_analyzer. Meow.
set -euo pipefail
kit=$1 hw=$2 dest=$(realpath -m "$3") xclbin=$4; shift 4
mirror=$dest/mirror
mkdir -p "$mirror"
remote() { ssh -o BatchMode=yes "${FILES_HOST:-build}" bash --noprofile --norc -s -- "$@"; }

# The remote side lists the files; rsync then copies only what changed (Geert's AIE guidance alone is ~90 MB). Meow.
remote "$kit" "$hw" "$@" > "$dest/files.txt" <<'REMOTE'
set -euo pipefail
kit=$1 hw=$2; shift 2
cd "$kit"
summaries=()
for s in "$@"; do [[ $s == /* ]] && summaries+=("$s") || summaries+=("$PWD/$hw/$s"); done
newest_run=$(ls -d "$PWD"/runs/*/ 2>/dev/null | tail -1 || true)
[[ -n $newest_run ]] && for s in "$newest_run"*summary; do [[ -f $s ]] && summaries+=("$s"); done
{
    printf '%s\n' "${summaries[@]}"
    [[ -n $newest_run ]] && find "$newest_run" -maxdepth 1 -type f
    ls "$PWD/$hw"/reports/link/imp/*_util_routed.rpt 2>/dev/null || true   # read by report.py. Meow.
    # Files the summaries name. Skipped: directories (some are whole Vivado runs) and build products such as the .xsa
    # and libadf.a (tens of MB each, which the analyzer does not open). Meow.
    grep -oh '"/[^"]*"' "${summaries[@]}" | tr -d '"' | sort -u | while read -r path; do
        if [[ -f $path && ! $path =~ \.(a|xsa|xo|xclbin|ltx)$ ]]; then echo "$path"; fi
    done
} | sort -u
REMOTE
rsync -a --files-from="$dest/files.txt" -e "ssh -o BatchMode=yes" "${FILES_HOST:-build}:/" "$mirror/"

# Undo first so summaries rewritten by an earlier fetch are not prefixed twice. Meow.
find "$mirror" -name '*summary' -exec sed -i -E "s#\"$mirror/#\"/#g; s#\"/(home|pub|opt)/#\"$mirror/\\1/#g" {} +

# Without v++ --save-temps the link deletes _x/link/int, and with it the System Diagram's JSON. The xclbin's
# SYSTEM_METADATA section stands in for both files: on density_kernel, which kept int, it matched
# systemDiagramModelSlrBaseAddress.json to 4 lines and carries the routed resources. Meow.
grep -ohE "\"$mirror/[^\"]*systemDiagramModel(SlrBaseAddress)?.json\"" -r "$mirror" --include='*summary' | tr -d '"' |
    sort -u |
while read -r diagram; do
    [[ -s $diagram ]] && continue
    mkdir -p "$(dirname "$diagram")"
    remote "$kit/$xclbin" > "$diagram" <<'REMOTE'
source /tools/Xilinx/Vitis/2022.2/settings64.sh > /dev/null 2>&1
tmp=$(mktemp -u).json
xclbinutil --input "$1" --dump-section SYSTEM_METADATA:RAW:"$tmp" > /dev/null && cat "$tmp" && rm -f "$tmp"
REMOTE
done

for s in "$@"; do [[ $s == /* ]] && echo "$mirror$s" || echo "$mirror$kit/$hw/$s"; done
newest_run=$(ls -d "$mirror$kit"/runs/*/ 2>/dev/null | tail -1 || true)
[[ -n $newest_run ]] && ls "$newest_run"*summary 2>/dev/null || true
