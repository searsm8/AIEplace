# REPORT #45: would fixed point in `hpwl_gradient_CU` free DSPs?

*2026-11-06, branch `pl_algo`. Question from Mark ("switch to floating point", confirmed as **fixed** point:
the datapath is already float). Nothing in the CU was changed.*

**Answer.** Almost all of the CU's DSPs are float arithmetic: **825 of its 826 DSPs are float add/sub/mul**,
one DSP per op, measured from the C-synth bind table. Moving `wa_sums`, the gather, the HPWL subs, the
merge/scatter and the macro fold to fixed point frees **about 570 DSP**. Moving only `wa_sums` and the gather frees
**about 380 DSP**. Either is a large part of the **~450 DSP gap** that force gather leaves
([[PLAN_45_aie_offload_20261102.md]]), and it costs tens of K LUT, not hundreds. The multiplies stay
on DSPs: a fixed multiply of these widths is still 1-2 DSP. What it costs is bit-exactness against
today's golden. The way out is the one #48 used: put the same fixed point into sw_flat, so the CU stays
bit-exact against the new golden. That makes it a deliberate divergence from XPlace's float maths, which
needs your authorization and an accuracy check against the float run (below).

## 1. Inventory: every arithmetic op per beat (16 lanes)

Source: `pl/synth/hpwl_gradient_CU/synth_400H_prj/sol1/syn/report/csynth.rpt` (build H flow: HLS at 400 MHz,
826 DSP. That matches the 826 routed of builds I and J. The maths has not changed since H: two-port records
and the counters added no arithmetic). Aggregated per module from the *Bind Op* table. Every float op is
`impl=primitivedsp`, i.e. **one DSPFP32 per op**.

| stage | op (per lane unless noted) | type | count | DSP |
|---|---|---|---|---|
| **hpwl_CU** (A) | pin pos = node pos + offset | fadd | 16 | 16 |
| | bbox max/min trees (Dhar) | float compare, fabric | — | 0 |
| | net HPWL = max − min (8 small nets + 1 large) | fsub | 9 | 9 |
| | HPWL to int64 (`hpwl_to_fixed`) + adder tree | **int64, already fixed** | — | 0 |
| **wa_sums** (B) | d± = max − x, x − min | fsub | 32 | 32 |
| | exp LUT index d·inv_lut_step | fmul | 32 | 32 |
| | frac = idx_f − idx | fsub | 32 | 32 |
| | 1 − frac | fsub | 32 | 32 |
| | lerp lo·(1−f) + hi·f | 2 fmul + 1 fadd | 64 + 32 | 96 |
| | exp table itself | **BRAM LUT, no arithmetic** | — | 0 |
| | C terms a±·x | fmul | 32 | 32 |
| | four Dhar sum trees (B+, C+, B−, C−) | fadd | 164 | 164 |
| | four large-net window trees | fadd | 28 | 28 |
| | *subtotal* | | | **448** |
| **wa_gradient** (C) | B² (per net, 8 nets × 2) | fmul | 16 | 16 |
| | 1/B² | **fdiv in fabric** | 16 | 0 |
| | combiner (eq. 4): 9 fmul, 3 fsub, 2 fadd per lane | float | 144 + 48 + 32 | 224 |
| | merge scan (Hillis-Steele, 15+14+12+8) | fadd | 49 | 49 |
| | scatter-add into grad_URAM (32 banks) | fadd | 32 | 32 |
| | *subtotal* | | | **321** |
| refresh_macro_pins | pos + offset | fadd | 16 | 16 |
| fold_macro_pins | accumulate | fadd | 15 | 15 |
| hpwl_gradient_CU top | (not an op row; integer) | — | — | 1 |
| **total** | | | | **826** |

**Float share: 825 / 826 DSP (99.9 %)**: fadd 384, fsub 153, fmul 288. Already off the DSPs: the HPWL total
(int64), the bbox trees (fabric compares), 1/B² (fabric fdiv) and the exp table (BRAM). Script:
`.claude/2_ARTIFACTS/hpwl_fixed_point_20261106/bindop.py` (Bind Op table aggregator; trivial, rerunnable on any csynth.rpt).

## 2. What each float op would need in fixed point, and what that costs

**Ranges.** The largest die in the 44-design suite in our frame is **~35,100 site units**
(mgc_superblue11_a, 3,512,000 DBU / 100; bigblue4 is ~32,400), so positions need 16 integer bits.
Float's own resolution there is 2⁻⁸ site, so **pos = `ap_fixed<25,17>` (Q16.8 + sign)** loses nothing on
the big designs. On small dies it is coarser than float. γ is `coef · base_gamma`, coef ∈ [~0.09, 10]
(`schedule.cpp:115`), base_gamma = 4·(die_w+die_h)/512 → bigblue4 γ ∈ ~[45, 5,060] sites. The exp argument
is clipped at 12γ by the table. So:

| quantity | range | format | bits |
|---|---|---|---|
| pin position, d±, bbox | 0..35 K sites | Q16.8 signed | 25 |
| a± (exp), frac, 1−frac | [0, 1] | UQ0.24 | 24 |
| B± = Σa (≤ 96 pins, max term 1) | [1, 96] | UQ7.24 | 31 |
| C± = Σa·x | ≤ 96 · 35 K ≈ 3.4 M | Q22.24 signed | 47-48 |
| per-pin gradient, node gradient | per pin ≲ 1 (WA derivative), node ≤ its pin count | Q13.24 | ~38 |

**Per-op cost, measured** (C-synth, 16 lanes of one op, xcvc1902, 2.5 ns; Vivado OOC refused: no local
license. Probe and totals: `.claude/2_ARTIFACTS/hpwl_fixed_point_20261106/`):

| op | DSP | LUT / lane | note |
|---|---|---|---|
| float add, DSP (today) | 1 | ~32 | |
| float add, **fabric** | 0 | **~407** | same IEEE op, bit-identical intent, no DSP |
| float mul, fabric | 0 | ~682 | |
| fixed 25-bit add/sub | 0 | ~26 | 1 cycle |
| fixed 48-bit add | 0 | ~48 | 1 cycle |
| fixed 25×24 mul | **1** | ~0 | fits one DSP58 (27×24) |
| fixed 25×31 mul (x·B) | **2** | ~0 | |
| fixed lerp lo + Δ·frac | 1 | ~50 | 1 mul instead of 2 + add + sub |
| **float → fixed48** | 0 | **~740** | boundary cost |
| **fixed48 → float** | 0 | **~1,000** | boundary cost |

HLS LUT estimates for the converters are usually pessimistic. Even so, **the format boundaries decide the
plan**: a fixed add costs ~40 LUT, a conversion ~1,000. Boundaries have to sit where few values cross.

**Per stage:**

| stage | fixed version | DSP now → after | saved | LUT added (est.) |
|---|---|---|---|---|
| A: gather, HPWL | convert pos at the gather (16 float→fixed), then all adds fixed; `hpwl_to_fixed` becomes a shift | 25 → 0 | 25 | ~12 K converters + ~1 K |
| refresh / fold | same, in fixed | 31 → 0 | 31 | ~1 K |
| B: wa_sums | d± and trees fixed; frac and 1−frac are bit slices (free); lerp from a (lo, hi−lo) table = 1 mul; idx and a·x stay 1 DSP each | 448 → 96 | **352** | ~10 K |
| C: merge scan + scatter + grad_URAM | fixed accumulate; drain converts 16/beat to float (or update_CU takes fixed) | 81 → 0 | 81 | ~4 K + ~16 K drain |
| C: combiner (eq. 4) | fixed: adds/subs go, 9 muls stay at 1-2 DSP each; needs a fixed 1/B² (B ∈ [1, 96], a small ROM + 1 mul) | 240 → ~160-240 | 0-80 | not estimated |

- **"Fixed B only"** (A + B, combiner left float): saves **~377 DSP**. But stage C then needs float x, B±, C±
  and a± back: ~16 + 32 + 32 = 80 fixed→float converters, ~80 K LUT at the estimate. That boundary is in
  the wrong place.
- **"Fixed through the scatter"** (A + refresh/fold + B + scan/scatter, plus the combiner's adds): saves
  **~490-570 DSP**, about 260-340 left (the multiplies). The only conversions are at entry (positions) and
  exit (drain), ~30 K LUT, plus ~20 K for the adds. **This is the version worth doing.** Its combiner is the
  one piece not sized here.
- **Float in fabric** (keep the format, `impl=fabric` on the 537 add/sub): saves 537 DSP and is the only
  option that keeps today's golden. The cost is ~537 × 407 ≈ **220 K LUT**. bin_density_CU (294 K, Vivado) plus the
  partial top (344 K) already use ~640 K of ~900 K, before force gather. Not viable wholesale; usable for
  a few dozen ops if a small top-up is ever needed.
- **A float-only quick win:** store the exp table as (lo, hi−lo) and interpolate lo + Δ·frac. That drops
  one fmul and one fsub per lookup, **64 DSP**, still float. The rounding changes, so the golden changes too, but only
  inside our LUT exp, which is already our own approximation rather than XPlace's maths.

## 3. Cost side: bit-exactness and faithfulness

- **Today:** the CU is bit-exact against sw_flat (`record_stream.cpp compute_stream_partials`) and the
  g++ CU, because sw_flat calls the **same** `dhar_tree`/window trees in the same order.
- **The float sums are order-sensitive.** The Dhar trees, the large-net windows, the merge scan and the
  grad_URAM scatter-add across beats all round at each step. Bit-exactness holds only because the golden
  replays the device order. **Fixed-point sums are exact and associative**: any order gives the same bits.
  That would let the golden drop its order-mirroring, and it makes the grad_URAM accumulation immune
  to stream reordering or chunk splits.
- **Bit-exactness can be kept, as #48 did.** Implement the same fixed formats in sw_flat; the CU must then
  match that model bit for bit, and tier-1, sw_emu and card checks keep their exact contract.
- **What changes is faithfulness.** sw_flat's gradient would no longer be XPlace's float32 maths. That is a
  new entry in CLAUDE.md's *Deliberate divergences*, and needs **your authorization**. The check that would
  replace "bit-exact against float":
  1. **Gradient:** per-iteration rel_rms of fixed vs float sw_flat gradient, both axes, on adaptec1,
     bigblue4, mgc_fft_a, mgc_superblue11_a and mms/adaptec1. Small dies matter most, because Q16.8 is
     coarser than float there. Assert a bound in code.
  2. **Trajectory:** full GP runs (`make dse`) on those five, fixed vs float. Final GP HPWL and
     iteration count within run-to-run noise, overflow-matched. Then the legal-vs-legal number vs XPlace on
     the suite before landing.
- **A numeric point in fixed point's favour, not yet measured:** the combiner computes
  (1 + x/γ)·B − C/γ with **absolute** x. On bigblue4, x/γ reaches ~32 K/45 ≈ 700, so the two terms cancel
  and float keeps only ~14 of its 24 bits. With C held exactly in fixed, x·B − C = Σ a_j (x − x_j) is exact.
  Check this in step 1 rather than assume it.

## 4. Context: does it close the gap?

Chip 1,968 DSP; 3 CUs placed 1,915; **53 free**. Force gather needs ~500 (hand count), so the gap is
**~450** after the field math moves to the AIE ([[PLAN_45_aie_offload_20261102.md]]).

| option | DSP freed | covers the ~450 gap |
|---|---|---|
| fixed through the scatter (this report) | ~490-570 | **all of it** |
| fixed wa_sums + gather only | ~377 | ~85 % (but ~80 K LUT of converters) |
| exp lerp as lo + Δ·frac, float | 64 | ~15 % |
| plan B + C (gather at 4 lanes, update math at II=4) | ~390 | ~85 % |
| plan A (WA math to the AIE) | up to ~600 | all, blocked on AIE on the card |

**Recommendation.** Fixed point through the scatter is the cheapest way found so far to close the whole gap.
It needs no AIE (still unproven on the card), costs no throughput (II=1 holds, and fixed adds are 1 cycle),
and adds ~50 K LUT. Its price is an authorized divergence plus a sw_flat model and the two-step accuracy
check above, the same path #48 took for bin_density_CU. Suggested order if you approve:
(1) the sw_flat fixed model and the gradient/trajectory check, which settles accuracy before any HLS;
(2) the combiner's fixed design (the unsized piece); (3) the CU. The 64-DSP lerp change is independent and
cheap, if a small top-up is all that's needed first.

Not done here: Vivado per-op numbers (no local license; build server not reached); the combiner sizing;
any accuracy measurement. Meow.
