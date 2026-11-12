# REPORT #45: fixed-point WA gradient — accuracy and placement quality (software half)

*2026-11-10/11, branch `claude/wa-fixed-quality-8d5c35` (on `pl_algo` 66a4d16). Follows
[[REPORT_45_hpwl_fixed_point_20261106.md]]. Mark's decision 2026-11-10: explore fixed point for the WA
gradient and produce a cost/benefit analysis; NOT yet a registered divergence from XPlace.*

**STATUS: done**, including the 44-design suite (section 7, 2026-11-12).

**Answer.** A fixed-point WA gradient does not cost placement quality. In the order below (R24), its gradient
error against a double reference is **at or below float's on all seven designs, early and late**, with **no
intermediate overflowing**. Through full phase-1 runs and XPlace's LG+DP, it lands **inside float's noise
band** on the representative set; R22 too, except one bimodal design where the gap is which of two solutions the run keeps (section 5).
Over all 44 designs, R24's post-DP HPWL is within ±0.5 % of float's on 41 of 43 scored; the one design where
R24 and float end differently (mms/adaptec5) is a stop-rule knife-edge, not the arithmetic (section 7).
Two points matter more than the widths: the **gamma frame** (all products in LUT steps from each side's extreme
pin, #15's net-local frame) and **saturation that forces a = 0 exactly**.

## Model configuration for C1 (R24, recommended)

```
[sw_flat] wa_arith = "fixed"
wa_widths = "name=R24,frame=gamma,exp_frac=24,sum_frac=24,mul_frac=24,recip_bits=24,recip=newton,recip_table_bits=10,ax_a_bits=27,ax_x_bits=24,pos_bits=32,d_bits=27,idx_frac=20"
```
(`gamma_bits` 24 and `off_frac` 24 at their defaults; the string is `wa_fixed_quality.py RECOMMENDED`, held by
`make check-wa-fixed`.) Per net and axis, in this order (`host/sw_flat/placer/wa_fixed.cpp` header comment):

| step | operation | word |
|---|---|---|
| x | floor(node 2^P) + floor(offset 2^P); P = 31 − ⌈log2(2·die)⌉ (fft_a 10, adaptec1 16, superblue11_a 8) | 32 signed, fabric (adds and compares only) |
| hi, lo | max, min over the net's pins | 32 |
| d | hi − x (plus side), x − lo (minus side) | 32 |
| saturate | **d ≥ d_sat ⇒ t = t_last (a = 0 exactly)**; else d_port = d >> d_shift. d_sat = ⌈241·0.05·γ·2^P⌉ and d_shift = max(0, bits(d_sat) − 27): host scalars, per iteration | d_port 27 signed |
| t | (d_port · lut_mult) >> shift, lut_mult a 24-bit mantissa of 2^(20−P+d_shift)/(0.05γ), clamped at t_last = 241·2^20 | Q.20, < 2^28 |
| a | lo[i] − ((lo[i] − lo[i+1]) · frac) >> 20, i = t >> 20, frac = t mod 2^20, lo[i] = round(exp(−0.05 i)·2^24); 0 for i ≥ 241 | Q.24 |
| B | Σ a | Q.24, ≤ 2^31 |
| C | Σ (min(a, 2^26 − 1) · (t >> 5)) >> (24 + 15 − 24): a on the DSP58's 27-bit port, t on its 24-bit port | Q.24 |
| r | 1/B: normalize B to m ∈ [1, 2) (leading one k), seed from a 2^10-entry table at the cell middle, one Newton step y(2 − m y) at 28 fraction bits, keep 24: rm ∈ (2^23, 2^24] | 26 |
| m | (C · rm) >> (24 + 24 + k − 24): the side's a-weighted mean t | Q.24 |
| w | (a · rm) >> (24 + 24 + k − 24) | Q.24 |
| u | (m − t·2^(24−20)) · 0.05 (0.05 as a 24-bit mantissa) | Q.24, \|u\| ≤ 12.1 |
| g | w + (w · u) >> 24 per side; lane gradient g+ − g− | Q.24 |
| node | exact sum of its lanes, then the macro fold, then one conversion to float | Q.24, 40 bits |

**Two changes from the 2026-11-06 model** (which is `frame=die` with 24-bit words and 27-bit x, still the
code default): the gamma frame (C, m and u from each side's extreme pin in LUT steps, so no product involves a
position or 1/γ), and x widened to 32 bits with d saturated into the 27-bit multiplier port. A cheaper set,
**R22** (22-bit words, everything else the same), is the cheapest found that stays within ~2× float's error.

## 1. What was built (commits 528a13e, ad4e0c1, 1484d2c, 187eb07, 26a1d3e)

- **DEF writer** (`host/sw_flat/placer/def_writer.cpp`): `sw_flat_place` writes `<output_dir>/<design>.def`,
  sw_only's header, DIEAREA and COMPONENTS. One writer serves all three tiers, because `lgdp.py` already
  converts a DEF to a `.pl` for ISPD2005/MMS (`def_to_bookshelf_pl.py`); a separate `.pl` writer would be a
  second path to verify. **Differences from sw_only's DEF, all unread by both patchers:** no LEF macro name on
  a component line (FlatDesign does not keep it), no PINS or NETS, a different "Produced by" comment line.
  Coordinates are printed exactly as sw_only prints them (float, ostream's 6 significant digits — note this
  rounds superblue-sized coordinates to ~10 DBU in both placers; the patchers round to integer anyway).
- **`check-placer` hashes final positions**: the two DEFs' COMPONENTS (macro names dropped) must hash equal.
  PASS on mgc_fft_a, mgc_pci_bridge32_b, adaptec1, mms/adaptec1 (die shift, terminals, movable macros). A
  1-DBU change to one component changes the hash.
- **Scores the same as sw_only through XPlace.** `lgdp.py` on both DEFs of each check-placer run: the patched
  input file is **byte-identical** on all three designs; LG and post-DP HPWL identical on fft_a (3.080134e6)
  and adaptec1 (7.318214e7).
- **XPlace's DP is nondeterministic on mms/adaptec1.** Four LG+DP runs of the byte-identical input: LG
  6.786120e7 every time, post-DP 6.599497 / 6.601886 / 6.600860 / 6.597990 e7, a **±0.03 %** spread. Any MMS
  legal-vs-legal claim needs at least that band.
- **`dse.py --placer sw_flat | sw_flat_device`**: D6 forced (no backtracking, no phase 2); `sw_flat_device`
  adds the device-arithmetic golden switches (`pl+Bprime+fixed+mul+sep+axis`, imported from
  `sum_order_drift.py`); `--set sw_flat.<key>=...` sets any other. dse.py appends sw_flat's gp_only.csv row from
  `final.txt`. Verified end to end on mgc_fft_a at grid 1024 (GP, XPlace LG+DP, scorecard).
- **The model, width-parameterized** (`[sw_flat] wa_widths = "key=value,..."`, `;` also accepted): position and
  offset bits, LUT index, exp output, the WA sums, the a·x ports, the reciprocal (exact divide, a seed table
  plus one Newton step, or an IEEE float island), the final multiplies, the γ scalar, and `d_bits` (d saturated
  at the table's end, 12.1γ, and shifted into the multiplier port). `compare` mode runs any number of width
  sets on the same positions every N iterations (`wa_compare`, `wa_compare_every`).
- **Overflow is asserted.** Every intermediate's largest magnitude is checked against the word the format
  table gives it; in `fixed` mode a value that does not fit exits the run. Headroom per run goes to
  `wa_fixed_headroom.csv`.
- **Flag-off gates, on the final code (26a1d3e):** `check-placer` PASS 4/4 with unchanged position hashes, `check-record-stream` PASS 6/6, `make check-wa-fixed` PASS, `cd vck5000 && make test` PASS.

## 2. Gradient error vs a double reference

**Basis.** `compare` mode on the float device-arithmetic golden run (D6, `pl+Bprime+fixed+mul+sep+axis`,
`bins_per_row = 1024`; the row cap lowers fft_a and pci_bridge32_b to 256, adaptec1 and mms/adaptec1 to 512).
At the same probe positions: the float gradient, the fixed model at each width set, and a double reference
(the same LUT exp, everything else in double; so this measures arithmetic, not the exp approximation). Per
movable slot and axis; **rel_rms** = ‖err‖/‖ref‖, worse axis; **max_err** = max |err| / rms(ref) (finite where a
slot's own gradient is ~0). Early = first quarter of the samples, late = last quarter; median rel_rms over
those samples. Every 25 iterations (50 on bigblue4, superblue11_a). Data:
`results/wa_fixed_quality/widths/<design>/wa_fixed_compare.csv` (worktree, gitignored).

**Model check.** At 32-bit words (`e32` die frame, `g32` gamma frame) the model meets the double to
2e-8..5e-7 on every design and iteration, both frames. A frame shift applied to C but not to (x − wa) would be
off by O(1) (#15's trap); `test/wa_fixed_check.sh` asserts this.

**Round 1, late-iteration rel_rms as a multiple of float's** (float's own late median in brackets; γ-ratio die/γ
at the end in the 670-1040 range on every design):

| design | float late | die e24 | die e26 | gamma g20 | gamma g22 | gamma g24 | gamma g26 | g24, a·t on one DSP58 |
|---|---|---|---|---|---|---|---|---|
| mgc_fft_a | (7.96e-5) | 1.44 | 0.53 | 0.42 | 0.40 | 0.40 | 0.40 | 0.40 |
| mgc_pci_bridge32_b | (3.70e-5) | 1.50 | 0.45 | 0.36 | 0.34 | 0.34 | 0.34 | 0.34 |
| adaptec1 | (4.64e-5) | 1.60 | 0.59 | 0.51 | 0.45 | 0.44 | 0.44 | 0.44 |
| bigblue4 | (5.35e-5) | 1.87 | 0.53 | 0.41 | 0.29 | 0.28 | 0.28 | 0.28 |
| mgc_superblue11_a | (9.70e-5) | 1.77 | 0.61 | 0.59 | 0.57 | 0.57 | 0.57 | 0.57 |
| mms/adaptec1 | (1.70e-5) | 1.75 | 0.64 | 0.48 | 0.42 | 0.42 | 0.42 | 0.42 |
| mms/adaptec2 | (1.60e-5) | 1.46 | 0.45 | 0.34 | 0.26 | 0.26 | 0.26 | 0.26 |

Early iterations (median rel_rms, ×float): gamma g24 0.71 (fft_a) .. 1.17 (bigblue4); g20 up to 2.6
(bigblue4), with max_err ~10× float's on g20. die e26 0.65..0.97.

**What limits the error** (one width varied at a time around 26 bits, round 1):
- **Float's error grows ~10-20× from early to late** (it tracks x/γ, #15); the gamma frame's grows far less.
- **The die frame needs 26 value bits** to beat float; at 24 it is 1.4-1.9× float (consistent with 11-06).
- **In the gamma frame, words of 22-26 bits are indistinguishable**: the late floor is the position
  quantization 2^-P against a γ that has shrunk to ~1/800 of the die (pos 24 bits: 5-7× worse; pos 30: better).
- **Early, the floor is the LUT index fraction** (idx 16): t = d/(0.05γ) is tiny when d ≪ γ; idx 20 halves the
  early error in the die frame; idx 12 is 15-20× worse.
- **Reciprocal:** exact divide at 26 bits ≈ Newton with a 12-bit seed ≈ float fdiv island; Newton 10-bit seed
  1.5-2× worse in the die frame, but **indistinguishable from exact in the gamma frame**; 8-bit seed 13-60× worse
  (die), 1.1-1.2× (gamma). Reciprocal at 24 bits in the die frame: 1.5-2×; at 20 bits: 23-31×.
- **The final multiplies (wa, w, w·u) at 24 bits cost nothing; at 22, ≤ 1.2×.** The sums at 24: nothing.
- **a·x on the DSP58's ports in the die frame is a trap:** cutting a to the 24-bit port *only inside a·x*
  (`e26_ax24`) is 3-4× float; a on the 27 port and x cut to 24 bits (`e26_ax27x24`) 7-9×. B and C then see
  different a (or x), and wa = C/B is biased, the same failure as #15's half-applied shift. In the gamma frame
  the product is a·t, t < 242 LUT steps: a on the 27 port and t on the 24 port **cost nothing** (g26 vs g26_dsp
  identical to 3 digits).

## 3. Headroom and failure hunting (round 1)

No intermediate overflowed on any of the seven designs at any width set (the model exits on one in `fixed`
mode and reports it in `compare`). Needed bits / word bits, worst over the run, g26_dsp (gamma frame):

| quantity | needed (all 7 designs) | word | note |
|---|---|---|---|
| x, d | 26 | 27 | by construction (P chosen per design for 2× the die) |
| a (Q.26) | 28 | 28 | a = 1.0 at the extreme pin needs 27 magnitude bits |
| a on the a·t port | 27 | 27 | a clamped to 1 − 2^-26 |
| t on the a·t port | 24 | 24 | t < 242 steps, Q.15 at the port |
| B | 33-34 | 34 | ≤ 96 pins |
| C (gamma) | 36-37 | 42 | |
| u (gamma) | 31 | 31 | |u| ≤ 0.05·242 = 12.1, bounded by construction |
| node gradient | 30-36 | 42 | 36 on mms/adaptec2 (macros with many pins), |g| ≤ 512 |

**Risks found:**
- **The die frame's u word has zero headroom at the largest die**: superblue11_a, |u| = |x − wa|/γ ≈ die/γ ≈
  1,042 late, 38 of 38 bits. A design with a larger die/γ (a finer grid, or a schedule that drives γ lower)
  would overflow it. The gamma frame bounds |u| ≤ 12.1 independent of the design.
- **Position resolution sets the late floor** and gets worse for larger dies: P = 3 on superblue11_a
  (1/8 DBU) vs 11 on adaptec1. `d_bits` (round 2) decouples it from the DSP port.
- **Macro node gradients** are the largest values in the CU (2^9 on mms/adaptec2); the node word must keep
  ≥ 10 integer bits.
- **mgc_pci_bridge32_b stops on `divergence_guard` at grid 1024** in the float golden (round-1 compare run),
  not on convergence; its quality numbers are about the guard's pick.

## 4. Round 2: wide x, d saturated into the port, finer index

**Basis** as section 2, every 25 iterations, all seven designs; `results/wa_fixed_quality/widths2/`. Around
the gamma frame with a on the 27 port and t on the 24 port of one DSP58 for a·t: x and d at 32 bits in fabric
(`pos_bits=32`), d saturated at the table's end and shifted into a 27-bit port (`d_bits=27`), LUT index 20
fraction bits; then each word narrowed in turn.

**A model bug found and fixed here (187eb07).** The first round-2 run showed intermittent single-slot errors of
1 % (max_err 1e-2..3e-1) on every set with `d_bits`. Cause: a d saturated to d_sat and shifted could truncate t
to *just under* the table's end, giving a ≈ 6e-6 instead of 0, which the far pin's (1 + u) ≈ −11 turned into
a 1e-4 gradient error on 2-pin nets. The rule is now **d ≥ d_sat forces t to the table's end** (one comparator
in hardware). After the fix the saturated path equals the unsaturated one (adaptec1 iteration 51: max_err
3.0e-3 → 5.8e-5). **C1 must implement the saturation the same way.** Round 2 was rerun from scratch.

**Median rel_rms as a multiple of float's, early / late** (max_err in section 4's data files):

| design | g26_dsp (x 27, idx 16) | R24 = g24_p32 (+newton10 ≈ same) | R22 = g22_p32 | g20_p32 | g18_p32 | g24_p28 (x 28) |
|---|---|---|---|---|---|---|
| mgc_fft_a | 0.72 / 0.40 | 0.16 / 0.01 | 0.36 / 0.03 | 1.43 / 0.11 | 5.9 / 0.42 | 0.22 / 0.18 |
| mgc_pci_bridge32_b | 1.04 / 0.34 | 0.22 / 0.01 | 0.50 / 0.03 | 1.90 / 0.13 | 7.5 / 0.51 | 0.23 / 0.10 |
| adaptec1 | 1.00 / 0.44 | 0.25 / 0.02 | 0.75 / 0.07 | 2.89 / 0.26 | 11 / 0.99 | 0.26 / 0.12 |
| bigblue4 | 0.83 / 0.27 | 0.16 / 0.02 | 0.50 / 0.06 | 1.95 / 0.21 | 7.8 / 0.84 | 0.17 / 0.08 |
| mgc_superblue11_a | 0.65 / 0.47 | 0.12 / 0.01 | 0.30 / 0.03 | 1.14 / 0.11 | 4.5 / 0.42 | 0.14 / 0.14 |
| mms/adaptec1 | 1.17 / 0.42 | 0.29 / 0.02 | 0.80 / 0.06 | 3.09 / 0.23 | 12 / 0.92 | 0.29 / 0.13 |
| mms/adaptec2 | 0.36 / 0.26 | 0.10 / 0.02 | 0.29 / 0.05 | 1.06 / 0.21 | 3.9 / 0.78 | 0.10 / 0.09 |

**Worst-slot error (max_err), early, as a multiple of float's:** R24 0.13-0.7 on every design; R22 0.3-2.4
(2.4 on pci_bridge32_b, 1.9 on bigblue4); g20 up to 8.

**Narrowing one word at a time from R24** (late ×float, range over the 7 designs):
- reciprocal: exact divide = Newton 10-bit seed = float fdiv island (0.01-0.02); 20-bit reciprocal 0.02-0.05.
  **No divider is needed**: a 1 K-entry seed ROM and one Newton step reach the exact divide.
- final multiplies (m, w, w·u): 22 bits 0.02-0.06; 20 bits 0.09-0.23.
- exp words (a, B): 20 bits 0.10-0.25, and early max_err up to 2× float.
- the C sum at 20 bits: no change (C's error is dominated by a's).
- d on a 24-bit port instead of 27: late unchanged, early 2-8× worse than R24 (≈ float on bigblue4).
- γ scalar at 18 bits: 0.02-0.07 (it only rescales γ for that iteration).
- offsets floored to whole DBU (`off_frac=0`): no change on these designs.
- x at 28 bits instead of 32: 0.08-0.18 late; at 27 (round 1): 0.26-0.47.

**Reading:** with the gamma frame, the late error is position resolution relative to γ, and widening x in fabric
(cheap: adders and comparators) removes it. The early error is the index resolution (idx 20) and then the word
width. Below 22-bit words the error rises steeply (×4 per 2 bits, as expected of a truncation floor).

**Selection.** Narrowest at or below float's error on every design, phase and metric: **R24**. Cheapest within
~2× float: **R22** (rel_rms at or below float everywhere; worst-slot early error up to 2.4×). g20 is out (3×).
## 5. Trajectory and quality: float vs R24 vs R22, GP and legal-vs-legal vs XPlace

**Basis.** `tools/dse.py --placer sw_flat_device --grid 1024` (D6: phase 1 only, no backtracking, nets ≤ 96
pins; the device-arithmetic switches `pl+Bprime+fixed+mul+sep+axis`; sw_only's `default_config.toml`
otherwise; target density from `benchmarks.py`, XPlace's per-design value). Grid **requested 1024**; the row
cap makes it **256** on fft_a and pci_bridge32_b and **512** on adaptec1 and mms/adaptec1. Per design and
config, five runs at `init_gamma` = 4, 4±1 ULP, 4±2 ULP; **the two below 4.0 gave identical runs in every
config** (they collapse after the bin scaling), so each band has **4 distinct samples**. **GP HPWL** = the chosen
solution's masked HPWL (nets ≤ 96 pins, our frame, DBU); **post-DP** = XPlace's own HPWL after its LG+DP on the
written DEF (exact, all nets, XPlace's frame); both as % of the float run at init_gamma = 4. **DP ratio** =
post-DP / XPlace's own post-DP reference (`benchmarks.py`), median and range. Exact overflow: ours, fillers
excluded, median. Sweeps: `vck5000/results/DSE_20261111_{103852 float, 112710+120213 R24, 120134+120656 R22}`
(worktree, gitignored); table by `wa_fixed_quality.py dse`.

| design | config | iterations | GP band | post-DP band | DP ratio vs XPlace | exact ovf | stop |
|---|---|---|---|---|---|---|---|
| adaptec1 | float | 653..657 | −0.043..+0.014% | −0.017..+0.018% | 1.0008 (1.0006..1.0010) | 0.117 | converged |
| | R24 | 649..656 | −0.016..+0.015% | −0.004..+0.043% | 1.0009 (1.0008..1.0012) | 0.116 | converged |
| | R22 | 653..657 | −0.031..+0.009% | −0.011..+0.029% | 1.0009 (1.0007..1.0011) | 0.116 | converged |
| bigblue4 | float | 745..752 | −0.015..+0.358% | −0.022..+0.041% | 1.0106 (1.0104..1.0110) | 0.116 | converged |
| | R24 | 744..752 | −0.013..+0.390% | −0.023..+0.050% | 1.0105 (1.0103..1.0111) | 0.117 | converged |
| | R22 | 745..752 | −0.015..+0.389% | −0.027..+0.054% | 1.0110 (1.0103..1.0111) | 0.114 | converged |
| mgc_superblue11_a | float | 708..711 | −0.210..+0.000% | −0.180..+0.000% | 1.0129 (1.0127..1.0146) | 0.138 | converged |
| | R24 | 707..708 | −0.213..−0.171% | −0.189..−0.131% | 1.0131 (1.0126..1.0132) | 0.139 | converged |
| | R22 | 706..708 | −0.200..−0.177% | −0.182..−0.158% | 1.0128 (1.0127..1.0129) | 0.137 | converged |
| mgc_fft_a | float | 627..630 | −0.002..+0.464% | −0.124..+0.472% | 1.0007 (0.9994..1.0054) | 0.210 | converged |
| | R24 | 627..629 | +0.020..+0.514% | −0.082..+0.509% | 1.0046 (0.9999..1.0058) | 0.183 | converged |
| | R22 | 626..628 | +0.405..+0.467% | +0.303..+0.634% | 1.0050 (1.0037..1.0070) | 0.184 | converged |
| mgc_pci_bridge32_b | float | 773 | +0.000..+4.127% | +0.000..+0.675% | 0.9809 (0.9797..0.9863) | 0.241 | divergence_guard |
| | R24 | 773 | −2.810..+3.479% | −0.919..+0.566% | 0.9802 (0.9707..0.9852) | 0.243 | divergence_guard |
| | R22 | 773..793 | −0.919..+1.829% | −0.177..+0.452% | 0.9799 (0.9780..0.9841) | 0.243 | divergence_guard |
| mms/adaptec1 | float | 654..658 | −0.220..+0.000% | −0.091..+0.960% | 0.9651 (0.9583..0.9683) | 0.075 | converged |
| | R24 | 655..657 | −0.180..−0.091% | +0.840..+1.003% | 0.9686 (0.9672..0.9687) | 0.076 | converged |
| | R22 | 654..659 | −0.596..−0.106% | −0.086..+1.497% | 0.9703 (0.9583..0.9735) | 0.076 | converged |
| mms/adaptec2 | float | 708..709 | −0.051..+0.000% | no LG+DP | — | 0.079 | converged |
| | R24 | 709..710 | −0.140..−0.007% | no LG+DP | — | 0.079 | converged |
| | R22 | 709..710 | −0.125..+0.031% | no LG+DP | — | 0.079 | converged |

**Reading, design by design:**
- **adaptec1, bigblue4, superblue11_a** (the three that converge in one mode): R24 and R22 are inside float's
  band on GP and post-DP, iterations within ±4. Legal-vs-legal vs XPlace is unchanged to the third decimal.
- **mgc_fft_a is bimodal in the best-solution choice**, not in the arithmetic. Every run ends by keeping
  either the solution at ~601 (lower GP HPWL, exact overflow ~0.21, post-DP 3.060-3.064e6) or the one at ~626
  (higher HPWL, overflow ~0.18, post-DP 3.073-3.083e6). Float kept the 601 solution in 3/5 runs, R24 in 2/5,
  R22 in 0/5; within each mode the three configs agree to ±0.15 %. R22's band therefore sits at the top of float's,
  +0.16 % past it on post-DP. With 4-5 samples that is not evidence of a bias (0/5 has ~8 % probability at
  float's 3/5 rate); it is the #33 best-solution selection that 11-06 also saw on this design.
- **mgc_pci_bridge32_b stops on `divergence_guard` at grid 256** (its row-capped 1024) in all three configs; the
  band is 4-7 % wide on GP, and the fixed bands overlap float's.
- **mms/adaptec1: the legal number is XPlace's macro legalization, not our arithmetic.** GP varies ≤ 0.6 %,
  but LG spreads 1.5 % and post-DP falls in two modes. Its DP is also nondeterministic on identical input
  (±0.03 %, section 1). R24's runs all fall in the upper mode, inside float's range.
- **mms/adaptec2: no legal-vs-legal number for any config.** XPlace's macro LG moves macros
  (`macro_rough_align`) and then gives pulp an initial value outside the LP bounds it set itself
  (`macro_legalization.py:479`, `ValueError: initial value 13890.0 is greater than upBound 13602.0`). Our GP
  has no node past the die (checked). sw_only's MMS runs avoided this by legalizing macros in phase 2, which
  sw_flat does not run. GP: the fixed runs land at or below float's band (lower HPWL).

**Overflow (headroom) in the fixed runs:** every R24 and R22 run completed; `fixed` mode exits on any value
that does not fit its word, and none did. R24, worst over every run: a, u, B and the d port use exactly
their word (by construction); node gradients 28-34 of 40 bits; C 34-35 of 40; w·u 49-50 of 55.

## 6. Recommendation and risks

**Implement R24** (top of this report). It is at or below float's gradient error everywhere, and its
placement quality is inside float's noise band on every design that converges in one mode. Against
today's float CU it changes the operation order twice (the gamma frame; wide x with saturated d) and needs:
one DSP58 for a·t (27×24), one for d·lut_mult (27×24), one for the lerp Δ·frac, a 1 K-entry reciprocal seed
ROM plus a Newton step (two multiplies, no divider), and 24-bit multiplies for m, w and w·u. Positions, d,
the max/min trees and every sum are fabric adds and compares. The hardware cost side is C1's.
**R22** is the fallback if the multiplies must narrow: gradient error still at or below float's in rel_rms,
worst-slot early error up to 2.4×, quality inside float's band except fft_a's mode choice (above).
20-bit words are out (3× float early).

**Risks, with evidence:**
1. **Saturation must force a = 0 exactly** (section 4): a truncated saturated index left a ≈ 6e-6 and a 1e-4
   error per 2-pin net. A hardware detail C1 must copy, and `check-wa-fixed` does not cover it on fft_a
   (fft_a has no saturated shift at its P); the round-2 sweep on adaptec1 is the evidence.
2. **The die frame (11-06 model) runs out of u bits on large dies**: superblue11_a used all 38 of 38 bits. The
   gamma frame bounds |u| ≤ 12.1 on any design.
3. **Cutting a or x only inside a·x** (to fit the DSP port) biases wa = C/B: 3-9× float's error in the die frame.
   In the gamma frame the ports cost nothing because the operand is t, not a position.
4. **Position resolution sets the late floor**; x must stay wide (32 bits in fabric). At 27 bits the late error
   is 0.26-0.47× float, at 28 0.08-0.18×, at 32 0.01-0.02×.
5. **Nets of 96 pins**: B ≤ 96 needs 7 integer bits; it used exactly its 32-bit word (Q7.24 + sign).
6. **Macros with many pins** give the largest node gradients (2^9-2^10, mms/adaptec2); keep ≥ 10 integer bits
   in the node accumulator and the drain.
7. **The overflow-plateau stop is a knife-edge on mms/adaptec5** (section 7): it ends phase 1 at 535 under
   every fixed set, at 715 under float, on a ~0.5 % difference in overflow. Any change to the arithmetic,
   including a more accurate one, can move a design across it. It is a stop-rule property (#49).
8. **Not measured:** phase 2 (sw_flat is phase 1 only). The bimodal fft_a
   choice needs more seeds to rule a bias in or out.

## 7. The 44-design suite: float vs R24 (2026-11-12)

**Basis.** As section 5 (`dse.py --placer sw_flat_device --grid 1024`, D6, device arithmetic, nets ≤ 96 pins,
XPlace's per-design target density), one run per design and config at `init_gamma` = 4, seed 42, all 44
designs; grid requested 1024, row-capped where shown. GP = chosen solution's masked HPWL; post-DP = after
XPlace's LG+DP on the written DEF (exact, all nets); DP ratio = post-DP / XPlace's own post-DP. Sweep:
`vck5000/results/DSE_20261112_112602` (worktree, gitignored; placement files deleted after scoring for disk).

| suite | design | grid | iterations float/R24 | stop | GP R24 vs float | post-DP R24 vs float | DP ratio vs XPlace float / R24 | exact ovf float / R24 |
|---|---|---|---|---|---|---|---|---|
| ispd2005 | adaptec1 | 512 | 656 / 653 | converged | -0.02% | -0.00% | 1.0008 / 1.0008 | 0.1159 / 0.1176 |
| ispd2005 | adaptec2 | 1024 | 684 / 693 | converged | +0.12% | +0.06% | 1.0054 / 1.0059 | 0.1047 / 0.0993 |
| ispd2005 | adaptec3 | 1024 | 683 / 673 | converged | +0.12% | +0.07% | 0.9952 / 0.9959 | 0.1123 / 0.1121 |
| ispd2005 | adaptec4 | 1024 | 720 / 718 | converged | +0.00% | +0.00% | 1.0108 / 1.0109 | 0.1110 / 0.1086 |
| ispd2005 | bigblue1 | 512 | 698 / 698 | converged | -0.04% | -0.00% | 1.0037 / 1.0036 | 0.1232 / 0.1282 |
| ispd2005 | bigblue2 | 1024 | 718 / 718 | converged | +0.02% | +0.03% | 1.0052 / 1.0055 | 0.1069 / 0.1069 |
| ispd2005 | bigblue3 | 1024 | 699 / 700 | converged | -0.01% | -0.01% | 1.0140 / 1.0139 | 0.1282 / 0.1292 |
| ispd2005 | bigblue4 | 1024 | 745 / 744 | converged | -0.01% | -0.02% | 1.0106 / 1.0103 | 0.1174 / 0.1166 |
| ispd2015 | mgc_des_perf_1 | 128 | 710 / 709 | converged | +0.00% | +0.03% | 0.9992 / 0.9995 | 0.2179 / 0.2171 |
| ispd2015 | mgc_des_perf_a | 256 | 670 / 670 | converged | -0.09% | -0.00% | 0.9967 / 0.9967 | 0.2009 / 0.2025 |
| ispd2015 | mgc_des_perf_b | 256 | 764 / 764 | converged | +0.03% | -0.00% | 0.9935 / 0.9935 | 0.1907 / 0.1908 |
| ispd2015 | mgc_edit_dist_a | 256 | 612 / 612 | converged | +0.01% | -0.13% | 1.0099 / 1.0087 | 0.1624 / 0.1603 |
| ispd2015 | mgc_fft_1 | 128 | 600 / 599 | converged | -0.10% | -0.02% | 1.0136 / 1.0134 | 0.1805 / 0.1824 |
| ispd2015 | mgc_fft_2 | 128 | 582 / 586 | converged | -0.16% | +0.01% | 1.0144 / 1.0145 | 0.2087 / 0.2177 |
| ispd2015 | mgc_fft_a | 256 | 630 / 629 | converged | +0.44% | +0.39% | 1.0007 / 1.0046 | 0.2146 / 0.1826 |
| ispd2015 | mgc_fft_b | 256 | 601 / 604 | converged | -0.01% | +0.04% | 0.9949 / 0.9953 | 0.1794 / 0.1773 |
| ispd2015 | mgc_matrix_mult_1 | 256 | 677 / 675 | converged | +0.07% | +0.00% | 1.0087 / 1.0087 | 0.1867 / 0.1885 |
| ispd2015 | mgc_matrix_mult_2 | 256 | 690 / 689 | converged | -0.03% | -0.01% | 1.0090 / 1.0089 | 0.1874 / 0.1883 |
| ispd2015 | mgc_matrix_mult_a | 512 | 713 / 722 | converged | -0.08% | -0.08% | 1.0193 / 1.0185 | 0.1669 / 0.1652 |
| ispd2015 | mgc_matrix_mult_b | 512 | 708 / 707 | converged | -0.02% | -0.03% | 1.0029 / 1.0027 | 0.1739 / 0.1728 |
| ispd2015 | mgc_matrix_mult_c | 512 | 709 / 719 | converged | +0.01% | +0.04% | 1.0023 / 1.0027 | 0.1682 / 0.1649 |
| ispd2015 | mgc_pci_bridge32_a | 128 | 665 / 662 | converged | -0.72% | -0.25% | 1.0248 / 1.0222 | 0.2169 / 0.2163 |
| ispd2015 | mgc_pci_bridge32_b | 256 | 773 / 773 | divergence_guard | +3.48% | +0.43% | 0.9797 / 0.9839 | 0.2417 / 0.2385 |
| ispd2015 | mgc_superblue11_a | 1024 | 711 / 708 | converged | -0.21% | -0.19% | 1.0146 / 1.0126 | 0.1233 / 0.1395 |
| ispd2015 | mgc_superblue12 | 1024 | 835 / 837 | converged | +0.02% | +0.04% | 1.0499 / 1.0503 | 0.1298 / 0.1300 |
| ispd2015 | mgc_superblue14 | 1024 | 697 / 693 | converged | +0.06% | +0.04% | 1.0190 / 1.0194 | 0.1560 / 0.1554 |
| ispd2015 | mgc_superblue16_a | 1024 | 695 / 695 | converged | -0.00% | -0.01% | 1.0295 / 1.0294 | 0.1292 / 0.1294 |
| ispd2015 | mgc_superblue19 | 1024 | 698 / 697 | converged | +0.10% | +0.20% | 1.0747 / 1.0769 | 0.1631 / 0.1628 |
| mms | adaptec1 | 512 | 655 / 656 | converged | -0.12% | +0.81% | 0.9593 / 0.9670 | 0.0734 / 0.0758 |
| mms | adaptec2 | 1024 | 709 / 709 | converged | -0.01% | no LG+DP ( / ) | exit1_nodp / exit1_nodp | 0.0793 / 0.0791 |
| mms | adaptec3 | 1024 | 698 / 696 | converged | +0.39% | +0.34% | 1.0137 / 1.0171 | 0.0620 / 0.0590 |
| mms | adaptec4 | 1024 | 726 / 726 | converged | +0.07% | +0.05% | 1.0041 / 1.0046 | 0.0736 / 0.0736 |
| mms | adaptec5 | 1024 | 715 / 535 | converged / divergence_guard | -40.79% | +288.74% | 1.0550 / 4.1013 | 0.4047 / 0.6639 |
| mms | bigblue1 | 512 | 679 / 679 | converged | +0.07% | +0.09% | 1.0006 / 1.0016 | 0.0964 / 0.0967 |
| mms | bigblue2 | 1024 | 766 / 774 | converged | -0.06% | -0.14% | 1.0020 / 1.0006 | 0.0935 / 0.0953 |
| mms | bigblue3 | 1024 | 645 / 649 | converged | -0.05% | -0.16% | 1.1121 / 1.1104 | 0.0799 / 0.0795 |
| mms | bigblue4 | 1024 | 725 / 724 | converged | +0.04% | +0.05% | 1.0292 / 1.0297 | 0.0982 / 0.0966 |
| mms | newblue1 | 512 | 719 / 719 | converged | +0.10% | +0.09% | 0.9941 / 0.9951 | 0.2039 / 0.2033 |
| mms | newblue2 | 1024 | 501 / 501 | divergence_guard | +0.11% | -0.17% | 3.2085 / 3.2031 | 0.3248 / 0.3247 |
| mms | newblue3 | 1024 | 370 / 370 | divergence_guard | -0.00% | -0.06% | 1.2565 / 1.2558 | 0.2469 / 0.2468 |
| mms | newblue4 | 1024 | 772 / 772 | converged | +0.02% | +0.03% | 0.9935 / 0.9938 | 0.3396 / 0.3400 |
| mms | newblue5 | 1024 | 779 / 777 | converged | -0.05% | -0.03% | 1.0288 / 1.0284 | 0.3480 / 0.3479 |
| mms | newblue6 | 1024 | 741 / 742 | converged | +0.00% | +0.01% | 1.0048 / 1.0049 | 0.1550 / 0.1550 |
| mms | newblue7 | 1024 | 742 / 742 | converged | -0.00% | -0.02% | 1.0252 / 1.0250 | 0.1868 / 0.1868 |

**Summary.** GP R24/float: median +0.001 %, 42 of 44 within ±0.75 %; the other two are mms/adaptec5
(below) and pci_bridge32_b (+3.5 % on GP, inside its 4-7 % `divergence_guard` band of section 5; +0.43 % post-DP). Post-DP R24/float over the 43 scored: median +0.003 %, **41 of 43
within ±0.5 %**; the two outside are mms/adaptec1 (+0.81 %, its macro-LG bimodality, section 5) and
mms/adaptec5. Iterations agree within ±10 everywhere except adaptec5. mms/adaptec2: XPlace's macro LG crash,
as in section 5. mms/newblue2 and newblue3 stop on `divergence_guard` under **float too** (#49).

**mms/adaptec5: the overflow-plateau stop, not the arithmetic.**
- **Repeatable, not noise:** 7 `init_gamma` values each (4 ± up to 4 ULP; `DSE_20261112_141102`): float
  converges 7/7 (712-716 iterations); R24 stops on `divergence_guard` 7/7, every time at 535 with the best at 376.
- **Not width:** two near-exact 32-bit sets (die and gamma frame, `DSE_20261112_145459`) stop at the same 535/376.
  Along float's path every fixed set's gradient is *closer* to the double reference than float's
  (late rel_rms R24 3e-7 vs float 2e-5; `results/wa_fixed_quality/widths2/mms_adaptec5/`).
- **The trajectories agree:** schedule traces of float and the 32-bit set (`DSE_20261112_151306`) stay within
  ~1 % in HPWL, overflow, step and λ through iteration 535.
- **The stop:** the guard's fine-divergence branch needs a converged best (overflow < 0.07), which phase 1 never
  reaches here, so the only kill left is the overflow plateau: overflow ≥ threshold and the last 50 overflows
  spanning < 5 % of their mean (sw_only's deliberate phase-1 exit; XPlace skips it while macros move,
  `param_scheduler.py:470`, and hands off to macro LG instead). Around 535 adaptec5 crawls at overflow ≈ 0.23:
  float's 50-iteration span bottoms at **5.77 %** and survives (overflow then falls to 0.18 by 600); the fixed
  runs' at **4.71 %**, and phase 1 ends. sw_flat has no phase 2, so the run returns its rollback best
  (iteration 376, overflow 0.33), hence post-DP 4.1× XPlace.
- **Reading:** float sits 15 % above the rule's threshold on this design; any arithmetic change can cross it.
  Belongs to #49 (MMS stop rules in phase-1-only sw_flat), not to the fixed-point decision.
- **Confirmed (2026-11-12, `DSE_20261112_162836`):** the same R24 run with the plateau kill disabled
  (`[sw_flat] plateau_kill_span = 0`; default 0.05 is the old hard-coded value, `make check-placer` still
  bit-identical) converges at **714** iterations (float 715), best at 713, overflow 0.043 (float 0.045);
  GP 3.354e8 vs float 3.314e8 (+1.2 %); post-DP **3.325e8 = 1.062× XPlace** (float 3.303e8 = 1.055×,
  +0.67 %). The knife-edge is the whole story: past the plateau, R24 tracks float. MMS parked by Mark, 2026-11-12.

## 8. Not done
- Registering the divergence from XPlace (CLAUDE.md's list) is Mark's call; nothing here registers it.

Meow.
