# REPORT #45: fixed-point WA gradient — accuracy and placement quality (software half)

*2026-11-10/11, branch `claude/wa-fixed-quality-8d5c35` (on `pl_algo` 66a4d16). Follows
[[REPORT_45_hpwl_fixed_point_20261106.md]]. Mark's decision 2026-11-10: explore fixed point for the WA
gradient and produce a cost/benefit analysis; NOT yet a registered divergence from XPlace.*

**STATUS: in progress.** Sections 1-3 are measured; the recommendation (top) is provisional until the
round-2 width sweep and the quality runs (section 5) land.

## Model configuration for C1 (provisional)

```
[sw_flat] wa_arith = "fixed"
wa_widths = "name=g24,frame=gamma,exp_frac=24,sum_frac=24,mul_frac=24,recip_bits=24,ax_a_bits=27,ax_x_bits=24"
```
(all other widths at their `WaWidths` defaults: pos_bits 27, idx_frac 16, recip = divide, gamma_bits 24.)
Operation order: `host/sw_flat/placer/wa_fixed.cpp` header comment, "frame=gamma" block. **This changes the
order of operations from the 2026-11-06 model** (which is `frame=die`, still the default): C, the weighted
mean and u are computed from each side's extreme pin in LUT steps, so no product involves a position or 1/γ.

## 1. What was built (commits 528a13e, ad4e0c1, 1484d2c)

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
- **Flag-off gates:** `check-placer` PASS (4 designs, above), `check-record-stream` PASS 6/6.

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

## 4. Round 2 (running)
## 5. Trajectory and quality (pending)
## 6. Recommendation (pending)

Meow.
