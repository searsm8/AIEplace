#!/usr/bin/env bash
# wa_fixed_check.sh -- the fixed-point WA model (placer/wa_fixed.cpp) against a double reference, on the
# same positions, in wa_arith = "compare" (REPORT_45_wa_fixed_quality_20261110.md). Asserts:
#   [1] at 32-bit words the model meets the double to < 1e-6 rel_rms in BOTH frames. A frame shift
#       applied to C but not to (x - wa) is off by O(1) (#15's trap), so this is what catches it.
#   [2] the recommended width set (wa_fixed_quality.py RECOMMENDED, what C1 implements) stays at or below
#       float's error: median rel_rms over the samples <= float's, and no sample above 2x float's.
#   [3] a fixed-mode run of RECOMMENDED overflows no intermediate (the run exits 1 if one does).
# mgc_fft_a, D6 config with the device-arithmetic switches, 60 iterations. ~1 min. Meow.
set -uo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
SW_FLAT=${SW_FLAT:-$HERE/../build/sw_flat_place}
WORK=$(realpath -m "${WORK:-$HERE/../build/wa_fixed_check}")
RECOMMENDED=$(python3 -c "import sys; sys.path.insert(0, '$HERE'); import wa_fixed_quality as q; print(q.RECOMMENDED)" 2>/dev/null)
[[ -x "$SW_FLAT" ]] || { echo "FAIL: no $SW_FLAT (make placer)"; exit 1; }
[[ -n "$RECOMMENDED" ]] || { echo "FAIL: no RECOMMENDED in wa_fixed_quality.py"; exit 1; }
rm -rf "$WORK" && mkdir -p "$WORK"

python3 - "$HERE" "$WORK" "$RECOMMENDED" <<'EOF' 2>/dev/null || { echo "FAIL: config"; exit 1; }
import sys
from pathlib import Path
sys.path.insert(0, sys.argv[1])
import wa_fixed_quality as q
work, recommended = Path(sys.argv[2]), sys.argv[3]
wide = "exp_frac=32,sum_frac=32,mul_frac=32,recip_bits=32,idx_frac=24,gamma_bits=32,pos_bits=32"
compare = {"wa_arith": "compare", "wa_compare_every": 20,
           "wa_compare": [f"name=die32,{wide}", f"name=gamma32,{wide},frame=gamma", recommended]}
(work / "compare.toml").write_text(q.config_text("ispd2015/mgc_fft_a", work / "compare", compare, max_iterations=60, grid=None))
(work / "fixed.toml").write_text(q.config_text("ispd2015/mgc_fft_a", work / "fixed", {"wa_arith": "fixed", "wa_widths": recommended},
                                               max_iterations=60, grid=None))
EOF

"$SW_FLAT" "$WORK/compare.toml" "$WORK/compare" > "$WORK/compare.stdout" 2>&1 || { echo "FAIL: compare run exited non-zero ($WORK/compare.stdout)"; exit 1; }
"$SW_FLAT" "$WORK/fixed.toml" "$WORK/fixed" > "$WORK/fixed.stdout" 2>&1 \
    || { echo "FAIL [3]: fixed run of the recommended widths exited non-zero:"; grep 'needs' "$WORK/fixed.stdout" | head -3; exit 1; }
echo "PASS [3] fixed run: no intermediate overflowed ($(awk -F, 'NR > 1 && ($6 < m || m == "") {m = $6; q = $3} END {print "least headroom " m " bits, " q}' "$WORK/fixed/wa_fixed_headroom.csv"))"

python3 - "$WORK/compare/wa_fixed_compare.csv" "$(python3 -c "print('$RECOMMENDED'.split(',')[0].split('=')[1])")" <<'EOF'
import csv, sys
rows = list(csv.DictReader(open(sys.argv[1])))
recommended = sys.argv[2]
worst = lambda r: max(float(r["rel_rms_x"]), float(r["rel_rms_y"]))
by = {}
for r in rows:
    by.setdefault(r["iteration"], {})[r["arith"]] = r
failed = False
ratios = []
for it, arith in sorted(by.items(), key=lambda kv: int(kv[0])):
    for name in ("die32", "gamma32"):
        if worst(arith[name]) >= 1e-6:
            print(f"FAIL [1] iteration {it}: {name} rel_rms {worst(arith[name]):.2e} >= 1e-6 (a frame or order bug)")
            failed = True
    ratio = worst(arith[recommended]) / worst(arith["float"])
    ratios.append(ratio)
    if ratio > 2.0:
        print(f"FAIL [2] iteration {it}: {recommended} rel_rms {worst(arith[recommended]):.2e} is {ratio:.2f}x float's")
        failed = True
    print(f"  iteration {it}: float {worst(arith['float']):.2e}  die32 {worst(arith['die32']):.2e}  "
          f"gamma32 {worst(arith['gamma32']):.2e}  {recommended} {worst(arith[recommended]):.2e} ({ratio:.2f}x float)")
median = sorted(ratios)[len(ratios) // 2]
if median > 1.0:
    print(f"FAIL [2] {recommended} median rel_rms is {median:.2f}x float's")
    failed = True
if failed:
    sys.exit(1)
print(f"PASS [1] 32-bit model meets the double in both frames; [2] {recommended} median {median:.2f}x float, every sample <= 2x")
EOF
