# REPORT #45: what a fixed-point WA gradient costs and saves in hardware (2026-11-10/11)

*Hardware half of the fixed-point cost/benefit study (Mark, 2026-11-10: explore in depth, not yet approved).
Accuracy is the sibling session's (C2) half. Branch `claude/wa-fixed-hw-1384cd` (from `pl_algo` 66a4d16).
Prototype: `pl/synth/hpwl_fixed/`. Model: `host/sw_flat/placer/wa_fixed.cpp`: the 11-06 model for sections 1-7,
the quality study's R24/R22 (merged from `claude/wa-fixed-quality-8d5c35`) for section 8. Earlier study:
[[REPORT_45_hpwl_fixed_point_20261106.md]]. Every number is marked measured (tool, run dir) or estimated.*

## Answer (updated 2026-11-11 for R24, the quality study's recommended model; section 8)
- **R24 beat loop: 288 DSP, 102.8 K LUT** (Vivado OOC, measured), against float 794 / 136.0 K and fx24 400 / 169.4 K.
  **112 DSP below fx24, confirming the ~100 estimate** of section 7, even after paying 32 DSP for the Newton
  reciprocal. Over the CU: **~537 of 826 DSP freed** (estimated as in section 5), the ~450 gap covered with ~90 to spare.
- **The dividers' removal returns 63.5 K LUT** in stage C (104 K → 41 K), more than the dividers' own 55 K, because the
  gamma frame also narrows the combiner. R24 uses **33 K fewer LUT than float** (−24 %), float's carry count, 96 K
  fewer FF than fx24. Cost: +57.5 BRAM tiles for 16 seed-table copies.
- **Bit-exact: 18/18** (fx, R24, R22 on 6 designs). R24/R22 equal the merged `wa_fixed.cpp`'s own integers.
- **Routed alone at 250 MHz: R24 meets timing (WNS +0.015 ns), 0 routing errors, no congestion window above level 5**
  (placer and router), Rent 0.51 (normal). The worst path is stage A's record decode to the offset-table address,
  82 % wire: control, not arithmetic. Float under the same script also meets 250 MHz (WNS +0.001, 0 errors), but
  its router needs 2 h 34 min against R24's ~30 min for the whole run, with 3 placer and 6 router level-5 windows.
  Routed, R24 uses 16.3 K fewer LUT and 120.6 K fewer FF than float (section 8b).
- **R22: 256 DSP, 99.1 K LUT**: 32 DSP and 3.7 K LUT below R24 (w·u fits one slice at 22 bits). Not worth a quality
  risk on its own; the quality study prefers R24.
- **Recommendation (hardware side): R24.** It is cheaper than fx24 in DSP, LUT, FF and carry, and has a shallower pipeline
  (69 vs 105 cycles). Its runtime `>> P` is gone, and that was fx24's worst path.

## Answer for the 11-06 model (fx variants, 2026-11-10; kept for the record)
- **At the model's 24 bits the beat loop drops from 794 to 400 DSP** (Vivado OOC, measured). Over the whole CU
  that frees **~425 of 826 DSP** (refresh and fold become integer adds; reasoning in section 5). That covers
  ~95 % of the ~450-DSP gap ([[PLAN_45_aie_offload_20261102.md]]). Less than the 490-570 of the 11-06 estimate,
  because the combiner's multiplies are wide (section 3).
- **26 bits costs 144-176 DSP more than 24, and almost all of it is in the combiner, not the a·x multiply.**
  The combiner's 25-bit operands become 27-bit, and a 27-bit unsigned operand needs a second DSP58. The a·x
  scheme the brief asked about moves only 32 DSP; fx26t/fx26s free ~280 over the CU.
- **The price is LUT and carry, not throughput.** +33 K LUT for the 24-bit beat loop (169 K vs 136 K, +25 %).
  Of that, 55 K LUT is the 16 exact integer dividers alone (vs 23 K for the float CU's 16 `fdiv`). Carry
  primitives go up 2.2× (7,189 vs 3,300 LOOKAHEAD8). II=1 everywhere; the pipeline is 105 cycles deep, not 155.
- **No clock gain.** Post-synthesis at 3.33 ns the float loop meets (WNS +0.037); fx24 misses by 0.079 ns on
  54 endpoints (a variable `>> P` feeding a 52-bit tree add in one cycle). At 250 MHz both have > 0.5 ns margin.
- **Bit-exact against the model on 6/6 designs**, bigblue4 (3 chunks) and superblue11_a (P=3) included, by a
  tolerance-free harness that runs the unchanged `wa_fixed.cpp`.
- **Recommendation (hardware side): 24 bits, the model as it is (fx24).** If the accuracy work needs 26 bits,
  keep 26 bits in the sums but narrow the combiner's operands to fit one DSP58 each (a model change, section 7);
  for a·x use the exact split (fx26s), which costs no more DSP than truncation. Replace HLS's divider with a
  hand-written reciprocal before building the CU (section 6).

## 1. What was built
- **Float baseline** `float_top.cpp`: the CU's own `hpwl_CU` / `wa_sums` / `wa_gradient` (#included unchanged), in
  a stream-fed shell (no DDR ports, no refresh/fold), the CU's FIFO depths. Gather through scatter-add.
- **Fixed top** `wa_fixed_hw.hpp` / `wa_fixed_top.hpp` / `fixed_top.cpp`: the same three stages, the model's
  arithmetic in `ap_int`, `WaCfg<V, A_MUL, SPLIT>`:

| variant | value bits V | a·x multiply |
|---|---|---|
| fx24 | 24 | as the model (a 25 bits unsigned × x 27 signed) |
| fx26t | 26 | a truncated to 23 bits and 1.0 saturated, at a·x only (B, w keep 26) |
| fx26 | 26 | full width, HLS maps it |
| fx26s | 26 | exact split: a (26 bits, 1.0 by mux) × x's top 24 bits on one DSP, x's low 3 bits in fabric |
| fx32 | 32 | full width (trend) |

- **Reciprocal: exact integer divider** r = 2^2V / B in fabric, one per net and sign (16 per beat). Chosen
  because it equals the model's `one2 / B` by construction (a table + Newton step needs a correction step and
  2-3 multiplies to be exact) and uses no DSP; the float CU already spends 16 fabric `fdiv` at the same place.
- Exact tricks in every variant (bit-identical): the two host scalars are 24-bit mantissas in [2^23, 2^24), so
  value·mant = (value << 23) + value·mant_lo with a 23-bit operand; `u` kept at V+8 bits (below).
- Slot capacity 128 K in both float and fixed synthesis tops (one URAM per bank); arithmetic is what is compared.

## 2. Bit-exact against the model (measured, `make -C pl/synth/hpwl_fixed check`)
`wa_fixed_check` compiles `wa_fixed.cpp` unchanged through `model_capture.cpp` (hooks its final `ldexp(q, -24)` to
capture each slot's exact int64). Tolerance-free, exits non-zero on any difference. 30 float iterations, both axes:
- `wa_fixed_ref.hpp` (the model, width-parametrised, int128) equals the model's integers on **every** slot-axis.
- Every variant's HLS C equals its reference per gradient slot (after an exact host macro fold); fx24 equals the
  model directly; HPWL equals `stream_hpwl_fixed_point`; **0 values** outside the device's ap_int widths.
- **PASS 6/6:** mgc_fft_a (P=5), mgc_pci_bridge32_b (5), adaptec1 (11), mms/adaptec1 (11, movable macros),
  mgc_superblue11_a (P=3, widest values, 925,632 slots), bigblue4 (3 chunks, 2,442,304 slots).

**Two facts the check found:**
- **Host trap (device input, not a model bug):** the packer's FIXED_PIN slot images are fl(node + offset); the
  model floors node and offset separately. Fed the float image, the device differs on a few slots (fft_a: 12,
  HPWL 2 units). The host must build those constant slots as floor(node·2^P) + floor(offset·2^P).
- **u needs only V+8 bits:** where w ≠ 0, |u| < 13 on all six designs (asserted); where w = 0 the model's g is 0
  whatever u is. The model computes u in 128 bits; the device does not need to.

## 3. C-synthesis (Vitis HLS 2022.2, xcvc1902, measured; local `pl/synth/hpwl_fixed/prj/<variant>_<period>/`, table by `csynth_table.py`)

| run | DSP | FF | LUT (est.) | BRAM18 | URAM | est. clock (ns) | depth A / B / C | II |
|---|---|---|---|---|---|---|---|---|
| flt @3.33 | **794** | 297,908 | 189,689 | 218 | 64 | **3.482 (misses)** | 30 / 74 / 51 | 1/1/1 |
| flt @4.0 | 794 | 289,257 | 189,189 | 218 | 64 | 3.971 | 28 / 70 / 50 | 1/1/1 |
| fx24 @3.33 | **400** | 189,012 | 218,698 | 218 | 64 | **2.400** | 18 / 20 / 67 | 1/1/1 |
| fx24 @4.0 | 336 | 126,627 | 245,535 | 218 | 64 | 2.917 | 15 / 19 / 41 | 1/1/1 |
| fx26t @3.33 | 544 | 214,880 | 237,448 | 218 | 64 | 2.397 | 18 / 22 / 73 | 1/1/1 |
| fx26t @4.0 | 448 | 143,348 | 243,809 | 218 | 64 | 2.915 | 15 / 21 / 45 | 1/1/1 |
| fx26 @3.33 | 640 | 216,754 | 237,800 | 218 | 64 | 2.397 | 18 / 22 / 73 | 1/1/1 |
| fx26 @4.0 | 544 | 143,838 | 243,905 | 218 | 64 | 2.915 | 15 / 19 / 45 | 1/1/1 |
| fx26s @3.33 | 576 | 218,942 | 238,216 | 218 | 64 | 2.397 | 18 / 24 / 73 | 1/1/1 |
| fx26s @4.0 | 480 | 144,967 | 244,577 | 218 | 64 | 2.915 | 15 / 21 / 45 | 1/1/1 |
| fx32 @3.33 | 640 | 237,920 | 362,956 | 282 | 64 | 2.430 | 18 / 20 / 87 | 1/1/1 |
| fx32 @4.0 | 576 | 224,951 | 369,107 | 282 | 64 | 2.918 | 15 / 18 / 85 | 1/1/1 |

- **The float baseline reproduces the CU's own breakdown exactly:** 794 = 16 (gather) + 9 (HPWL) + 448 (wa_sums)
  + 321 (wa_gradient) of [[REPORT_45_hpwl_fixed_point_20261106.md]] §1. Like with like.
- At 4.0 ns HLS uses shallower DSP pipelines and folds some multiplies differently (fx24: 336). Vivado decides
  the real count (section 4).
- csynth LUT runs ~1.75-2x Vivado's; FF and DSP are close. Quote section 4.

**fx24 DSP by operation** (`dsp_by_op.py`, from the cores' operand widths; per lane and sign unless noted):

| operation | core | DSP each | count | DSP |
|---|---|---|---|---|
| exp index t = d·mult, lerp delta·frac | 27u×23u + 20u×16u | 2 | 32 | 64 |
| C term a·x | 27s×25u | 2 | 32 | 64 |
| u = (x·2^(V−P) − wa)·inv_gamma | 52s×23u | 3 | 32 | 96 |
| w = a·r | 25u×25u | 2 | 32 | 64 |
| w·u | 25u×32s | 2 | 32 | 64 |
| wa = C·r, per net | 58s×25u | 3 | 16 | 48 |
| **total** | | | | **400** |

All adds, compares, the four sum trees, the merge and the scatter-add are fabric (0 DSP).

**Why 26 bits costs more DSP than 24 (C-synth, @3.33, DSP per lane-sign unless noted):**

| operation | fx24 | fx26 | fx26t | fx26s | fx32 |
|---|---|---|---|---|---|
| t + lerp | 2 | 2 | 2 | 2 | 2 |
| a·x | 2 (27s×25u) | 4 (27s×27u) | **1** (27s×23u) | 2 (HLS did not fuse the split) | 4 |
| u | 3 (52s×23u) | 3 (54s×23u) | 3 | 3 | 3 |
| w = a·r | 2 (25u×25u) | **4** (27u×27u) | 4 | 4 | 4 |
| w·u | 2 (25u×32s) | **4** (27u×34s) | 4 | 4 | 4 |
| wa = C·r, per net (×16) | 3 (58s×25u) | **6** (60s×27u) | 6 | 6 | 6 |
| total | 400 | 640 | 544 | 576 | 640 |

The DSP58 multiplies 27 signed by 24 signed bits. At V=24 the combiner's operands are 25 bits and need 2 slices;
at V=26 they are 27 bits unsigned (28 signed) and need 4, and the per-net C·r needs 6. **The a·x scheme the brief
asked about (truncate or split) only moves 32-64 DSP; the combiner moves 176.** fx26s's exact split should be 1
slice by construction; HLS still built 2 here (Vivado's mapping in section 4).

## 4. Vivado out-of-context synthesis (measured)
Vivado 2022.2 synthesis of each HLS IP (HLS at 3.33 ns, `export_design -flow syn`), build server, run dir
`build:/pub/scratch/msears/wa_fixed_6c8331e/pl/synth/hpwl_fixed/` (source = commit 6c8331e, fx26s rerun at
7321216). Reports by `post_syn.tcl` on the IP checkpoint (`project.runs/bd_0_hls_inst_0_synth_1`, with ap_clk
constrained at 3.33 ns), copied to `.claude/2_ARTIFACTS/wa_fixed_hw_20261111/ooc_ip2/`; table by `vivado_table.py`.
"CP" is HLS's own post-synthesis read (`impl/report/verilog/*_export.rpt`).

| variant | DSP58 / DSPFP32 | LUT | FF | LOOKAHEAD8 | LUTCY1+2 | WNS @3.33 (failing) | CP (ns) |
|---|---|---|---|---|---|---|---|
| flt | **794** (DSPFP32) | 135,965 | 186,751 | 3,300 | 43,432 | **+0.037** (0) | 3.293 |
| fx24 | **400** | 169,390 | 159,735 | 7,189 | 99,564 | −0.079 (54) | 3.409 |
| fx26t | 544 | 186,872 | 180,974 | 8,044 | 115,808 | −0.169 (89) | 3.499 |
| fx26 | 576 | 185,725 | 182,280 | 8,038 | 115,788 | −0.067 (42) | 3.397 |
| fx26s (first build) | 576 → 544 after fix (4b) | 186,121 | 181,997 | 8,014 | 115,472 | −0.067 (32) | 3.397 |
| fx32 | 576 | 236,817 | 231,789 | 13,004 | 191,440 | −0.056 (32) | — |

Block RAM tiles: float 146.5, fixed 125-132.5. URAM 64 in all (the reduced 128 K slot capacity).
fx26s note: as first built, HLS put the 26×3 low partial product on a second DSP as a multiply-add, so the
split cost 2 slices, like fx26. Bound to fabric in 7321216 (still bit-exact); its Vivado rerun is in section 4b.

**Per stage** (Vivado hierarchical report, LUT / DSP):

| stage | flt | fx24 | fx26 | fx32 |
|---|---|---|---|---|
| A: gather, bbox, HPWL | 32,300 / 25 | 18,060 / 0 | 18,067 / 0 | 18,483 / 0 |
| B: exp, sums | 40,741 / 448 | 38,722 / 128 | 41,590 / 128 | 45,997 / 128 |
| C: combiner, merge, scatter | 58,061 / 321 | **104,118** / 272 | 117,218 / 448 | 162,722 / 448 |
| of which the 16 dividers | 23,424 (`fdiv`) | **55,379** (udiv 49/32, latency 50) | 63,268 | — |

**DSP58 use per operation** (fx24, from `dsp_cells.tsv` and the cores; no slice uses the pre-adder):
- t = d·mult: **1 slice**, the post-adder (C port) adds d << 23. That is the mantissa trick of section 1 working.
- lerp delta·frac (20×16): 1 slice.
- a·x (27s×25u), w = a·r (25u×25u), w·u (25u×32s): 2 slices each, the second fed by the PCIN cascade.
- u (52s×23u) and wa = C·r (58s×25u): 3 slices each, cascaded.

**Worst paths at 3.33 ns:** float: a URAM enable's fan-out (control). fx24 and fx26t: stage B, the C-term
`>> P` (runtime shift) feeding a 52-55-bit Dhar-tree add in one cycle, 18 logic levels, 7 LOOKAHEAD8. fx26/26s/32:
the same URAM enable class as float. HLS's 2.40 ns estimate was optimistic by 1 ns for the fixed adds and shifts;
float ops sit in full-latency DSPs, which is why float closes here.

## 4b. fx26s with the low partial product in fabric (measured, rerun at 7321216, same run dir)
| variant | DSP58 | LUT | FF | WNS @3.33 (failing) | CP (ns) | stage B LUT / DSP |
|---|---|---|---|---|---|---|
| fx26s (fixed) | **544** | 191,563 | 184,576 | −0.087 (47) | 3.417 | 46,954 / 96 |
| fx26t (for comparison) | 544 | 186,872 | 180,974 | −0.169 (89) | 3.499 | 42,152 / 96 |

The exact split now costs what truncation costs in DSP (1 slice per a·x), plus 4.7 K LUT for the 32 fabric
26×3 partial products and their adds. It changes no bit of the model, so it is the 26-bit choice for a·x.

## 5. The whole CU (estimated from the measured beat loop)
`hpwl_gradient_CU` = 826 DSP (routed, build H): beat loop 794 (matches the float top exactly) + refresh_macro_pins
16 fadd + fold_macro_pins 15 fadd + 1 integer. In fixed point, refresh (pos + offset) and fold (an exact sum)
become integer adds in fabric, as the beat loop's adds did. So:

| variant | beat loop (measured) | CU (estimated) | DSP freed of 826 | share of the ~450 gap |
|---|---|---|---|---|
| fx24 | 400 | ~401 | **~425** | ~95 % |
| fx26t | 544 | ~545 | ~281 | ~62 % |
| fx26s | 544 (4b) | ~545 | ~281 | ~62 % |
| fx26 | 576 | ~577 | ~249 | ~55 % |
| fx32 | 576 | ~577 | ~249 | ~55 % |

Not in the beat-loop top, and therefore estimated: the format boundaries. Positions enter `pos_URAM` in Q.P,
so whoever writes them (`iteration_update_CU`'s send) converts 16 float→fixed per beat (0 DSP, ~6-12 K LUT
from the 11-06 probe's csynth figures halved for Vivado); gradients leave in Q.V, 16 fixed→float per drained
beat (~8-16 K LUT), unless the update CU takes fixed. So **the CU's LUT cost is ~+45-60 K for fx24** (+33 K
measured + converters estimated), against ~425 DSP freed.

## 6. Effects beyond DSP
- **Pipeline depth.** At 3.33 ns, stages A/B/C are 18/20/67 cycles (fx24) vs 30/74/51 (float): 105 vs 155 in
  total. Stage C is deeper because of the 50-cycle divider; A and B are much shallower (integer adds take a cycle
  or less, float adds 2-3). Deeper C only adds fill latency per chunk (~tens of cycles, negligible next to
  millions of beats).
- **grad_URAM read-modify-write.** The forwarding distance stays HAZARD_DISTANCE = 4 and II=1 in every variant:
  the scatter-add is an integer add, one cycle, where the float CU had to bind its fadd at latency 1 to fit
  (build H). The integer add leaves slack inside the distance rather than using it up. The same holds for the macro
  fold (float add at latency 3, MACRO_FOLD_DISTANCE 8): an integer add would let that distance shrink. Not built.
- **Clock.** No gain measured (section 4). Integer adds do not need DSP latency, but the 52-58-bit carries plus the
  runtime shifts are long in fabric. One more pipeline stage between the `>> P` and the tree (HLS at a tighter
  target, as build H did for float) should close 3.33 ns; not tried.
- **LUT and wiring.** +33 K LUT (+25 %), 2.2× the carry chains, mostly in stage C, half of it the dividers. On a
  chip where the partial top routes at WNS −0.015 ns with 35 % LUT, this is the real cost, and a routed build is
  the only test of it.
- **What exactness allows** (not built, estimated): (1) the golden no longer has to replay the device's sum order,
  so the Dhar trees and the merge scan may be restructured freely; (2) a large net's sums can be a running
  register over its beats (an integer accumulator is fine at II=1; float needed the 8-beat window to avoid a
  carried fadd), dropping 4 windows × 8 × 58 bits of registers and 28 window adds; (3) the scatter-add result is
  independent of beat order, so chunking or reordering the stream cannot change a bit.

## 7. Risks and proposals
1. **Dividers.** 55 K LUT and 50 cycles for 16 of them. HLS builds a generic 49-by-32-bit divider for 2^48/B;
   the dividend is a constant power of two and the quotient has only V+1 bits, so a hand-written restoring
   reciprocal needs V+1 stages, not 49: estimated ~half the LUT and depth. A table + one Newton step + an exact ±1
   correction would cost ~3-5 DSP each (~50-80 DSP) to save most of the LUT. Choose after a routed build.
2. **The model's combiner is DSP-heavy.** u multiplies a ~52-bit difference (absolute positions, scaled to Q.V)
   and wa = C·r a 58-bit sum. A net-local, γ-normalised form (task #15's reframing: work in the LUT index t, where
   x − wa = (Σa·t)/B − t, all < 2^24 when a ≠ 0) would make a·x, u and wa narrow, and drop the runtime `>> P`
   from the critical path. Estimated 7-8 slices per lane-sign instead of 11, ~100 DSP below fx24. A model change:
   C2's call, with an accuracy run.
3. **26 bits.** If 26 bits is needed, the cost is the combiner's 25 → 27-bit operands. Keeping 26 bits in a, B, C
   (where the accuracy is decided) and rounding w, r and u to fit 27×24 would hold the combiner at fx24's 272 DSP
   (estimated). Also a model change.
4. **Host input trap** (section 2): fixed-pin slots must be built in fixed by the host.
5. **HLS mapping is not the DSP count.** csynth said 640 for fx26 and fx32, Vivado 576; the fx26s split needed a
   BIND_OP to stay on one slice. Quote Vivado.
6. **Not built:** the conversions at the CU's edges; refresh/fold in fixed; a routed build; co-sim.

## 8. The quality study's model: R24 and R22 (added 2026-11-11)
The sibling study ([[REPORT_45_wa_fixed_quality_20261110.md]], branch `claude/wa-fixed-quality-8d5c35`, merged
here as d62f026) recommends **R24**, which differs from the fx24 measured above in three ways: the **gamma frame**
(C, the mean m and u in LUT steps from each side's extreme pin, so no product involves a position or 1/γ — the
net-local form proposed in section 7, item 2), **x at 32 bits** in fabric with d saturated into the 27-bit port
(d ≥ d_sat forces t to the table's end, so a = 0 exactly), and a **2^10-entry seed table plus one Newton step**
instead of a divider. R22 is the same at 22-bit words.

**Built** (`wa_gamma_hw.hpp`, `wa_gamma_top.hpp`, `gamma_top.cpp`; commit 970c6f5). Stage A and the merge/scatter
are fx's, templated on position bits. Each multiply is one DSP58 plus, where an operand is a few bits too wide, a
small partial product in fabric, every one equal to the model's full product:
- t = d_port·lut_mult: 26u × 23u + the mantissa MSB in the post-adder (as fx).
- C term a·(t>>5): a = 2^W only at the extreme pin (a shift); otherwise W bits on the 27-bit port.
- Reciprocal: B normalized (leading one), cell = its next 10 bits, y0 from the table. m·y0 = y0 + (cell·y0 (stored)
  + b_frac·y0) / 2^LEAD, so only b_frac (W−4 bits) × y0 is multiplied; the Newton product is y0·ε with
  ε = m·y0 − 1 in Q.(W+4), |ε| < 2^(W−7) (checked for every cell at both ends of its range, so for every B). y0's low
  5 bits multiply in fabric. **2 DSP, no divider.**
- w = a·rm: a's top two bits select a shifted rm, the other W−1 bits go on the 24-bit port: 1 DSP.
- u = (m − t)·0.05: 0.05 is a fixed constant (asserted against the model's `scaled(0.05, 24)`), its 2^23 bit a
  shift, diff's low 26 bits × the rest on 1 DSP, the high bits in fabric.

**Bit-exact (measured, `make -C pl/synth/hpwl_fixed check` plus the large two): 18/18 PASS.** `check.sh` now runs each
design three times, fx (die frame) and R24 and R22 (`wa_widths` = `wa_fixed_quality.py` RECOMMENDED and CHEAP).
R24 and R22 equal the merged `wa_fixed.cpp`'s **own** integers per slot (captured unchanged, model_capture.cpp),
HPWL equal, **0** values outside the device's narrowed words. Designs: fft_a (P=15 at 32 bits, d_shift 3),
pci_bridge32_b, adaptec1 (P=16, d_shift 4), mms/adaptec1, superblue11_a (P=8, d_shift 3, 925,632 slots), bigblue4
(3 chunks, P=15, d_shift 5). d_shift > 0 on every design, so the saturating shift path is exercised.

**What changed for fx24.** The merged model's die-frame *default* is not the 11-06 model any more: its reciprocal is
normalized (rm = ⌊2^(48+k)/B⌋, shifted by 24+k, where the 11-06 model used ⌊2^48/B⌋ and 24), so 51,773 of 61,312
fft_a slot-axes differ from it. The fx variants are therefore checked against `wa_fixed_ref.hpp`, the frozen copy of
the 11-06 model that equalled it on 6/6 designs at 44765b5; all fx variants still pass that 6/6. Their hardware
numbers above are for the 11-06 model, as before.

**C-synthesis** (Vitis HLS 2022.2, xcvc1902, measured, local `prj/r24_*`, `prj/r22_*`):

| run | DSP | FF | LUT (est.) | BRAM18 | URAM | est. clock (ns) | depth A / B / C | II |
|---|---|---|---|---|---|---|---|---|
| fx24 @3.33 | 400 | 189,012 | 218,698 | 218 | 64 | 2.400 | 18 / 20 / 67 | 1/1/1 |
| **r24 @3.33** | **288** | 79,226 | 162,989 | 282 | 64 | 2.380 | 17 / 22 / **30** | 1/1/1 |
| r24 @4.0 | 288 | 73,330 | 161,573 | 282 | 64 | 2.915 | 14 / 20 / 25 | 1/1/1 |
| **r22 @3.33** | **256** | 73,657 | 157,339 | 282 | 64 | 2.413 | 17 / 22 / 30 | 1/1/1 |
| r22 @4.0 | 256 | 65,725 | 155,847 | 282 | 64 | 2.915 | 14 / 19 / 26 | 1/1/1 |

BRAM18 +64 over fx: the 16 seed-table copies (1 K × 66 bits each).

**DSP by operation** (`dsp_by_op.py`, C-synth @3.33; per lane and side unless noted):

| operation | fx24 | R24 | R22 |
|---|---|---|---|
| t = d·mult | 1 (27u×23u) | 1 (26u×23u, post-add) | 1 |
| lerp delta·frac | 1 (20u×16u) | 1 (20u×20u) | 1 (20u×18u) |
| C term | 2 (a·x, 27s×25u) | **1** (a·t, 23u×24u) | 1 |
| u | **3** (52s×23u, by 1/γ) | **1** (26u×23u, by 0.05) | 1 |
| w = a·r | 2 (25u×25u) | **1** (23u×24u + mux) | 1 |
| w·u | 2 (25u×32s) | 2 (29s×24u) | **1** (27s×22u) |
| per net and side (×16): C·r | 3 (58s×25u) | 2 (40u×24u) | 2 |
| per net and side (×16): 1/B | 0 (divider in fabric) | 2 (Newton) | 2 |
| **total** | **400** | **288** | **256** |

**Against the estimate.** Section 7 estimated the net-local form at ~100 DSP below fx24 (7-8 slices per lane-side
instead of 11). R24 is **112 below** in C-synthesis (7 slices per lane-side + 4 per net-side, vs 11 + 3), *including* 32 for
the Newton reciprocal that replaces a 0-DSP divider: the frame alone saves 144. Vivado confirms it (below).

**Vivado OOC synthesis at 3.33 ns** (measured; build server `/pub/scratch/msears/wa_fixed_970c6f5/pl/synth/hpwl_fixed/`,
source 970c6f5, `post_syn.tcl` on `bd_0_hls_inst_0_synth_1`; reports in `.claude/2_ARTIFACTS/wa_fixed_hw_20261111/ooc_r24/`).
fx24 was rerun from the refactored source (stage A templated, merge/scatter shared) and reproduces its first build
exactly (169,390 LUT, 159,735 FF, 400 DSP, WNS −0.079), so the refactor changed nothing.

| variant | DSP58 / DSPFP32 | LUT | FF | LOOKAHEAD8 | LUTCY1+2 | BRAM tiles | WNS @3.33 (failing) |
|---|---|---|---|---|---|---|---|
| float | **794** | 135,965 | 186,751 | 3,300 | 43,432 | 146.5 | +0.037 (0) |
| fx24 | 400 | 169,390 | 159,735 | 7,189 | 99,564 | 125 | −0.079 (54) |
| **R24** | **288** | **102,849** | **63,154** | **3,239** | 47,976 | 182.5 | −0.027 (32) |
| R22 | 256 | 99,117 | 60,962 | 3,089 | 45,856 | 164.5 + 33 RAMB18 | −0.028 (32) |

| stage (LUT / DSP) | float | fx24 | R24 | R22 |
|---|---|---|---|---|
| A: gather, bbox, HPWL | 32,300 / 25 | 18,060 / 0 | 19,985 / 0 (32-bit x) | 19,387 / 0 |
| B: index, exp, sums | 40,741 / 448 | 38,722 / 128 | 33,280 / 96 | 32,373 / 96 |
| C: reciprocal, combiner, merge, scatter | 58,061 / 321 | 104,118 / 272 | **40,658 / 192** | 37,131 / 160 |

- **DSP: R24 is 112 below fx24 (288 vs 400), confirming the ~100 estimate**, and 506 below float in the beat loop.
  Over the CU (section 5's reasoning: refresh and fold become integer adds): R24 ~289, **~537 of 826 freed**; R22
  ~257, ~569 freed. The ~450 gap is covered with ~90 DSP to spare (R24).
- **LUT: the missing dividers return more than their own 55 K.** Stage C drops 63.5 K (104 K → 41 K): the 16 dividers
  (55.4 K) plus narrower combiner words (no 52-58-bit position-scaled operands). Whole beat loop: −66.5 K vs fx24 and
  **−33 K vs float** (−24 %). Carry chains fall back to float's level (3,239 vs 3,300 LOOKAHEAD8; fx24 had 7,189).
  FF −96 K vs fx24 (no 50-deep divider pipelines), −124 K vs float.
- **BRAM: +57.5 tiles** over fx24 for the 16 seed-table copies (1 K × 66 bits). They could be halved by sharing a
  dual-port table between a net's two sides, or the cell·y0 column (38 bits) dropped for one more fabric multiply.
- **Timing: R24's worst path is control, not arithmetic.** −0.027 ns on a stage-A URAM enable (6 levels), the same class
  as float's worst path; the C-term `>> P` path that limited fx24 is gone (the gamma frame has no runtime shift by P).
  Pipeline 17/22/30 = 69 cycles (fx24 105, float 155).

## 8b. R24 and float routed alone at 250 MHz (measured)
`run_route.sh`/`route.tcl`: HLS at 4.0 ns, `export_design -flow syn`, then on the IP checkpoint `opt_design`,
`place_design`, `phys_opt_design`, `route_design` at 4.0 ns, out of context on the VC1902, nothing else on the chip.
Build server, same run dir, `routed/<variant>/`; reports (no .dcp) in `.claude/2_ARTIFACTS/wa_fixed_hw_20261111/routed/`.

| variant | DSP | LUT | FF | BRAM tiles | WNS @4.0 | routing errors | congestion (placer / router) | Rent |
|---|---|---|---|---|---|---|---|---|
| R24 | 288 | 95,197 | 57,224 | 182.5 | **+0.015** (0 failing) | 0 of 159,747 nets | none above level 5 / none above level 5 | 0.51 (normal) |
| float | 794 | 111,447 | 177,835 | 146.5 | **+0.001** (0 failing) | 0 of 275,262 nets | **3 level-5 windows** (S/E/W, long) / **6 level-5 windows** (global, long, short) | 0.40 (low) |

- **Float routes and meets 250 MHz too, by 1 ps, at about 5× R24's router time.** Relaunched 2026-11-12 under
  `krenew` (the first run died with the Kerberos ticket at 9 overlapping nodes): `route_design` took 2 h 34 min
  (place 25 min), R24's whole run about 30 min. Rip-up and reroute went through WNS −0.271 → −0.019 and closed
  only in the final timing phase. Congestion is still level 5 at worst, but float has 3 placer and 6 router windows,
  all in the float datapath around CLE X10-41, Y234-287, where R24 has none. Its worst path is the same class as
  float's OOC worst path: a `hpwl_CU` compare register to a position-URAM address (5 LUT levels, 80 % wire).
- **Like for like:** R24 uses 506 fewer DSP, 16.3 K fewer LUT (−15 %), 120.6 K fewer FF (−68 %), and 36 more BRAM
  tiles (seed tables) than float. Both close 250 MHz alone with no routing errors. R24 has more slack (+15 ps vs
  +1 ps) and needs far less router effort. Rent is lower for float (0.40 vs 0.51) because its 178 K FF dilute the
  netlist.

- R24 meets 250 MHz, but by 15 ps, not the > 0.5 ns the 3.33 ns synthesis suggested. HLS at 4.0 ns builds shallower
  pipelines (stage C 25 cycles, not 30). The worst path is control: the record input's register slice to the
  offset-table BRAM address in stage A (7 levels, 82 % wire, 3.33 ns of data path). It is the gather's fan-out, the
  same kind of path that limits float, and a register stage on the decoded offset index removes it (not tried).
- **Alone on the chip this says little about the full CU's congestion.** The ~35 %-LUT partial top that routes at
  WNS −0.015 is where LUT and wiring matter. What it does say: the fixed beat loop is not intrinsically congested,
  and it uses fewer LUT than float, so it relieves that top rather than loading it.

## 9. Reproduce
- `make -C pl/synth/hpwl_fixed check`: bit-exact on 4 designs, each run as fx, R24 and R22 (`MODES="R24"` for a subset).
  `bash check.sh ispd2015/mgc_superblue11_a ispd2005/bigblue4` covers the large two.
- `bash synth.sh` (C-synthesis, every variant at 3.33 and 4.0 ns; `python3 csynth_table.py`, `python3 dsp_by_op.py prj/<run>/sol1/syn/report`).
- On the build server, in a `git archive` copy of `pl/`: `VARIANTS="fx24 r24 r22" nohup bash run_ooc.sh` (C-synth, OOC
  synthesis, `post_syn.tcl` on `bd_0_hls_inst_0_synth_1`), then `python3 vivado_table.py ooc`. For the routed build,
  `nohup bash run_route.sh` (`VARIANTS`, default `r24 flt`). `rerun_vivado.sh` reruns only the Vivado steps on
  existing checkpoints. Meow.
